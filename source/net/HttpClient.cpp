#include <net/HttpClient.hpp>
#include <net/CurlRuntime.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <sstream>
#include <utility>
#include <vector>
#include <sys/stat.h>

#include <curl/curl.h>

#include <install/Pipeline.hpp>

namespace pinx::net {
namespace {

struct StringSink { std::string body; std::size_t limit; };

size_t WriteToString(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto &out = *static_cast<StringSink *>(userdata);
    const auto bytes = size * nmemb;
    if(out.limit && bytes > out.limit - out.body.size()) return 0;
    out.body.append(ptr, bytes);
    return bytes;
}

struct CancelControl {
    std::function<bool()> cb;
    std::function<void(std::uint64_t, std::uint64_t)> progress;
};

int XferCancel(void *userdata, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t) {
    const auto &c = *static_cast<CancelControl *>(userdata);
    if(c.progress) c.progress(static_cast<std::uint64_t>(std::max<curl_off_t>(now, 0)), static_cast<std::uint64_t>(std::max<curl_off_t>(total, 0)));
    return c.cb && c.cb() ? 1 : 0;
}

// What tells one edition of an answer from another.
size_t EditionHeaders(char *buffer, size_t size, size_t nitems, void *userdata) {
    auto &res = *static_cast<HttpResponse *>(userdata);
    const std::string line(buffer, size * nitems);
    if(line.rfind("HTTP/", 0) == 0) { res.etag.clear(); res.last_modified.clear(); }  // of a redirect
    const auto colon = line.find(':');
    if(colon == std::string::npos) return size * nitems;
    std::string name = line.substr(0, colon);
    for(char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string *out = name == "etag" ? &res.etag : name == "last-modified" ? &res.last_modified : nullptr;
    if(out == nullptr) return size * nitems;
    const auto a = line.find_first_not_of(" \t", colon + 1), b = line.find_last_not_of(" \t\r\n");
    *out = a == std::string::npos || b < a ? "" : line.substr(a, b - a + 1);
    return size * nitems;
}

Problem ProblemOf(CURLcode rc, long status) {
    if(rc == CURLE_ABORTED_BY_CALLBACK) return Problem::Canceled;
    if(rc == CURLE_COULDNT_RESOLVE_HOST) return Problem::NoHost;
    if(rc == CURLE_OUT_OF_MEMORY) return Problem::Memory;
    if(rc != CURLE_OK) return Problem::Network;
    if(status == 401 || status == 403) return Problem::Login;
    if(status == 404 || status == 410) return Problem::Missing;
    return Problem::Server;
}

std::atomic<bool> g_large_reads{false};

// Looks at the head of the answer to a request for a part of the file.
struct RangeHeaderControl {
    bool          require_partial = false;
    bool          optional = false;  // the whole file will do as well
    std::uint64_t start    = 0;      // first byte asked for
    bool          rejected = false;  // another one was sent, or the whole file
    bool          page     = false;  // what was sent is a web page: a login of the network, a limit
    long          code     = 0;
    std::uint64_t whole    = 0;      // size of the file, when the answer tells it
};

size_t RangeHeaderCallback(char *buffer, size_t size, size_t nitems, void *userdata) {
    const size_t total = size * nitems;
    auto &c = *static_cast<RangeHeaderControl *>(userdata);
    if(!c.require_partial && !c.optional) return total;

    std::string line(buffer, total);
    if(line.rfind("HTTP/", 0) == 0) {
        const std::size_t space = line.find(' ');
        c.code = space == std::string::npos ? 0 : std::strtol(line.c_str() + space + 1, nullptr, 10);
        c.page = false;
        return total;
    }
    const bool other = c.code >= 200 && c.code < 300 && c.code != 206;
    if(other && !c.optional && line.find_first_not_of("\r\n") == std::string::npos) {  // the end of the head
        c.rejected = true;
        return 0;
    }
    for(char &ch : line) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if(line.rfind("content-type:", 0) == 0) c.page = line.find("text/html") != std::string::npos;
    if(line.rfind("content-range:", 0) != 0) return total;
    if(c.code == 416) {
        const std::size_t slash = line.find('/');
        if(slash != std::string::npos) c.whole = std::strtoull(line.c_str() + slash + 1, nullptr, 10);
    } else if(c.code == 206) {
        if(const std::size_t slash = line.find('/'); slash != std::string::npos) c.whole = std::strtoull(line.c_str() + slash + 1, nullptr, 10);
        const std::size_t digit = line.find_first_of("0123456789");
        if(digit != std::string::npos && std::strtoull(line.c_str() + digit, nullptr, 10) != c.start) {
            c.rejected = true;
            return 0;
        }
    }
    return total;
}

bool IsTlsError(CURLcode rc) {
    return rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CACERT_BADFILE;
}

std::mutex         g_logins_mtx;
std::vector<Login> g_logins;

// "scheme://host:port", as curl itself understands the address.
std::string OriginOf(const std::string &url) {
    std::string out;
    CURLU *u = curl_url();
    if(u == nullptr) return out;
    if(curl_url_set(u, CURLUPART_URL, url.c_str(), 0) == CURLUE_OK) {
        for(const CURLUPart part : {CURLUPART_SCHEME, CURLUPART_HOST, CURLUPART_PORT}) {
            char *text = nullptr;
            if(curl_url_get(u, part, &text, CURLU_DEFAULT_PORT) != CURLUE_OK) { out.clear(); break; }
            out += text;
            out += '|';
            curl_free(text);
        }
    }
    curl_url_cleanup(u);
    for(char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

void ApplyLogin(CURL *curl, const std::string &url) {
    curl_easy_setopt(curl, CURLOPT_USERNAME, nullptr);
    curl_easy_setopt(curl, CURLOPT_PASSWORD, nullptr);
    Login login;
    {
        std::lock_guard<std::mutex> lk(g_logins_mtx);
        if(g_logins.empty()) return;
        const std::string origin = OriginOf(url);
        if(origin.empty()) return;
        // Two stores on one server: the one whose address is the start of this.
        std::size_t best = 0;
        for(const auto &l : g_logins) {
            const std::size_t score = url.rfind(l.url, 0) == 0 ? l.url.size() + 1 : 1;
            if(score > best && OriginOf(l.url) == origin) { best = score; login = l; }
        }
        if(best == 0) return;
    }
    curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
    // Apart, so that a ":" in the user name is not taken for the separator.
    curl_easy_setopt(curl, CURLOPT_USERNAME, login.username.c_str());
    curl_easy_setopt(curl, CURLOPT_PASSWORD, login.password.c_str());
}

struct Sink {
    CURL               *curl;
    curl_write_callback fn;
    void               *data;
    bool                errors;  // the body of an error is wanted too: it may say why
};

// The page of a redirect or of an error is not part of the file: in one that is being
// continued, it would end up in the middle.
size_t WriteBody(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *sink = reinterpret_cast<Sink *>(userdata);
    long code = 0;
    curl_easy_getinfo(sink->curl, CURLINFO_RESPONSE_CODE, &code);
    const bool wanted = code == 200 || code == 206 || (sink->errors && (code < 300 || code >= 400));
    return wanted ? sink->fn(ptr, size, nmemb, sink->data) : size * nmemb;
}

// The same server, or its way from http to https.
bool SameServer(const std::string &first, const std::string &now) {
    if(first == now) return true;
    const auto host = [](const std::string &o) { const auto a = o.find('|'); return o.substr(a + 1, o.find('|', a + 1) - a - 1); };
    return first.rfind("http|", 0) == 0 && now == "https|" + host(first) + "|443|";
}

// What a store asks for may be a key to it: another server only gets what says
// nothing about the user.
struct curl_slist *HeadersFor(const std::vector<std::string> &all, bool same_server) {
    struct curl_slist *out = nullptr;
    for(const auto &h : all) {
        std::string name = h.substr(0, h.find(':'));
        for(char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if(same_server || name == "accept" || name == "user-agent" || name == "referer" || name == "if-none-match" || name == "if-modified-since") out = curl_slist_append(out, h.c_str());
    }
    return out;
}

// Over HTTPS the emulator does not report what it has already deciphered: a
// read that leaves some behind waits forever, so each one takes all it can.
// Over plain HTTP large reads return nothing there; 16 KB is curl's own size.
long ReadSize(const std::string &url) {
    return (g_large_reads.load() || url.rfind("https:", 0) == 0 ? 512L : 16L) * 1024L;
}

// Of every request for a file.
void FileOptions(CURL *curl, const HttpOptions &opts) {
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewBrew/" APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, opts.connect_timeout_ms);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    if(opts.verify_tls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/certs/cacert.pem");
    }
    else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }
}

// Follows redirects here, because curl 7.69 sends the password again to another
// port or protocol of the same host. The login is chosen anew for each address.
CURLcode Perform(CURL *curl, std::string url, const HttpOptions &opts, curl_write_callback fn, void *data, bool errors = false) {
    Sink sink{curl, fn, data, errors};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    const std::string origin = opts.extra_headers.empty() ? "" : OriginOf(url);
    for(int hop = 0; hop <= 8; ++hop) {
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        struct curl_slist *headers = HeadersFor(opts.extra_headers, hop == 0 || origin.empty() || SameServer(origin, OriginOf(url)));
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        ApplyLogin(curl, url);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, ReadSize(url));
        const CURLcode rc = curl_easy_perform(curl);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, nullptr);
        curl_slist_free_all(headers);
        char *next = nullptr;
        if(rc != CURLE_OK || curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &next) != CURLE_OK || next == nullptr) return rc;
        url = next;
    }
    return CURLE_TOO_MANY_REDIRECTS;
}

}

void SetLargeReads(bool on) { g_large_reads.store(on); }

void SetLogins(std::vector<Login> logins) {
    std::lock_guard<std::mutex> lk(g_logins_mtx);
    g_logins = std::move(logins);
}

bool MayPass(Problem why, long status_code) {
    if(why == Problem::Network || why == Problem::NoHost) return true;
    return why == Problem::Server && (status_code >= 500 || status_code == 429 || status_code == 408);
}

HttpResponse Get(const std::string &url, const HttpOptions &opts) {
    HttpResponse res;

    const CurlHandle handle;
    CURL *curl = handle.Get();
    if(curl == nullptr) {
        res.error = "curl init failed";
        return res;
    }

    StringSink sink{{}, opts.body_limit};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewBrew/" APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, opts.timeout_ms);
    if(opts.stall_timeout_s > 0) {
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, opts.stall_timeout_s);
    }
    // An index shrinks to a fraction of its size; "" is every format curl knows.
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, opts.connect_timeout_ms);

    if(opts.verify_tls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/certs/cacert.pem");
    }
    else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }


    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, EditionHeaders);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &res);

    CancelControl cancel_ctrl{opts.cancel, opts.progress};
    if(cancel_ctrl.cb || cancel_ctrl.progress) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, XferCancel);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cancel_ctrl);
    }

    const CURLcode rc = Perform(curl, url, opts, WriteToString, &sink, true);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status_code);
    char *effective_url = nullptr;
    if(curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective_url) == CURLE_OK && effective_url != nullptr) {
        res.effective_url = effective_url;
    }

    res.no_host = rc == CURLE_COULDNT_RESOLVE_HOST;
    res.bad_tls = IsTlsError(rc);

    if((rc == CURLE_OK) && (res.status_code >= 200) && (res.status_code < 400)) {
        res.success = true;
        res.body = std::move(sink.body);
    }
    else {
        std::ostringstream err;
        if(rc == CURLE_ABORTED_BY_CALLBACK) {
            err << "canceled";
        }
        else if(rc != CURLE_OK) {
            err << "transfer failed (" << curl_easy_strerror(rc) << ")";
        }
        else {
            err << "HTTP " << res.status_code;
        }
        res.error = err.str();
        res.body = std::move(sink.body);
    }

    return res;
}

namespace {

size_t WriteToFile(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *fp = reinterpret_cast<std::FILE *>(userdata);
    return std::fwrite(ptr, size, nmemb, fp);
}

struct DownloadControl {
    std::function<void(const DownloadProgress &)> on_progress;
    std::function<bool()>                         on_cancel;
    std::uint64_t                                 base;
};

int DownloadXfer(void *userdata, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto *c = reinterpret_cast<DownloadControl *>(userdata);
    if(c->on_progress) {
        DownloadProgress p;
        p.downloaded = c->base + (dlnow > 0 ? static_cast<std::uint64_t>(dlnow) : 0);
        p.total      = (dltotal > 0) ? c->base + static_cast<std::uint64_t>(dltotal) : 0;
        c->on_progress(p);
    }
    return (c->on_cancel && c->on_cancel()) ? 1 : 0;
}

}

// |restart|: what is in the file cannot be continued from this server.
static DownloadResult DownloadOnce(const std::string &url, const std::string &dest_path, const HttpOptions &opts,
                                   const std::function<void(const DownloadProgress &)> &on_progress,
                                   const std::function<bool()> &on_cancel, bool &restart) {
    DownloadResult res;
    restart = false;

    const CurlHandle handle;
    CURL *curl = handle.Get();
    if(curl == nullptr) {
        res.error = "curl init failed";
        res.problem = Problem::Memory;
        return res;
    }

    std::uint64_t resume_from = 0;
    {
        struct stat st;
        if(::stat(dest_path.c_str(), &st) == 0 && st.st_size > 0) {
            resume_from = static_cast<std::uint64_t>(st.st_size);
        }
    }

    std::FILE *fp = std::fopen(dest_path.c_str(), resume_from ? "ab" : "wb");
    if(fp == nullptr) {
        res.error = "cannot open destination file";
        res.problem = Problem::Storage;
        return res;
    }
    // curl delivers a few KB at a time; the card is much faster with large writes.
    std::setvbuf(fp, nullptr, _IOFBF, 1024 * 1024);

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    FileOptions(curl, opts);

    // Not CURLOPT_RESUME_FROM: with it, the page of a redirect counts as a server that
    // cannot continue. RangeHeaderCallback checks where the answer starts.
    if(resume_from > 0) curl_easy_setopt(curl, CURLOPT_RANGE, (std::to_string(resume_from) + "-").c_str());

    RangeHeaderControl header_ctrl;
    header_ctrl.require_partial = resume_from > 0;
    header_ctrl.start           = resume_from;
    if(header_ctrl.require_partial) {
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, RangeHeaderCallback);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header_ctrl);
    }

    DownloadControl ctrl{on_progress, on_cancel, resume_from};
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, DownloadXfer);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctrl);

    const CURLcode rc = Perform(curl, url, opts, WriteToFile, fp);
    res.bad_tls = IsTlsError(rc);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status_code);
    const bool closed = std::fclose(fp) == 0;


    {
        struct stat st;
        if(::stat(dest_path.c_str(), &st) == 0) {
            res.bytes = static_cast<std::uint64_t>(st.st_size);
        }
    }

    if(header_ctrl.rejected || (resume_from > 0 && rc == CURLE_OK && res.status_code == 416)) {
        // Nothing after what is here: it was all there already.
        if(res.status_code == 416 && header_ctrl.whole == resume_from) res.success = true;
        else {
            res.error = "the server cannot continue this download";
            res.problem = Problem::Server;
            restart = !header_ctrl.page;  // the file itself may still be continued later
        }
    }
    else if(rc == CURLE_OK && !closed) {
        res.error = "could not write to the SD card";
        res.problem = Problem::Storage;
    }
    else if(rc == CURLE_OK && (res.status_code == 200 || res.status_code == 206)) {
        res.success = true;
    }
    else {
        std::ostringstream err;
        if(rc == CURLE_ABORTED_BY_CALLBACK) {
            err << "canceled";
        }
        else if(rc != CURLE_OK) {
            err << "transfer failed (" << curl_easy_strerror(rc) << ")";
        }
        else {
            err << "HTTP " << res.status_code;
        }
        res.error = err.str();
        // curl says it could not write; every other cause is of the connection.
        res.problem = rc == CURLE_WRITE_ERROR ? Problem::Storage : ProblemOf(rc, res.status_code);
    }

    return res;
}

DownloadResult Download(const std::string &url,
                        const std::string &dest_path,
                        const HttpOptions &opts,
                        std::function<void(const DownloadProgress &)> on_progress,
                        std::function<bool()> on_cancel) {
    bool restart = false;
    DownloadResult res = DownloadOnce(url, dest_path, opts, on_progress, on_cancel, restart);
    // From the beginning, once: otherwise every new try would fail in the same way.
    if(restart && std::remove(dest_path.c_str()) == 0) res = DownloadOnce(url, dest_path, opts, on_progress, on_cancel, restart);
    return res;
}

namespace {

constexpr std::uint64_t kPartsFrom = 8ull * 1024 * 1024;  // less is over before several connections start

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// What was found out about each server. That it does not take several is also kept on the
// card: some punish for a long time who tries, and each opening of the app would try again.
struct Server {
    int    most  = 0;      // it takes no more than this; 0: not known
    double until = 0;      // for how long, in the time of the clock
    bool   gains = false;  // several were faster than one
    double one   = 0;      // bytes per second of a single one
};
std::mutex                    g_servers_mtx;
std::map<std::string, Server> g_servers;
std::atomic<bool>             g_several{false};

constexpr char kServers[] = "sdmc:/switch/NewBrew/servers.txt", kNetworkLog[] = "sdmc:/switch/NewBrew/network.log";

double Clock() { return static_cast<double>(std::time(nullptr)); }

// With |g_servers_mtx|.
void ReadServers() {
    static bool read = false;
    if(std::exchange(read, true)) return;
    std::ifstream in(kServers);
    std::string origin;
    Server s;
    while(in >> origin >> s.most >> s.until) if(s.most > 0 && s.until > Clock()) g_servers[origin] = s;
}

void KeepServer(const std::string &origin, int most, double seconds) {
    Server &s = g_servers[origin];
    s.gains = false;
    s.most  = most;
    s.until = Clock() + seconds;
    std::ofstream out(kServers, std::ios::trunc);
    for(const auto &[name, server] : g_servers)
        if(server.most > 0 && !name.empty()) out << name << ' ' << server.most << ' ' << static_cast<long long>(server.until) << '\n';
}

// How large files are coming, of this opening of the app: on the console there is no other
// way to know why one is slow. Only the server is named, never the file.
void Note(const std::string &origin, const char *format, ...) {
    char text[200];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    static std::mutex mtx;
    static int lines = 0;
    static const double start = Now();
    std::lock_guard<std::mutex> lk(mtx);
    if(lines == 400) return;
    if(std::FILE *f = std::fopen(kNetworkLog, lines++ == 0 ? "wb" : "ab")) {
        const auto from = origin.find('|');
        const std::string host = from == std::string::npos ? "?" : origin.substr(from + 1, origin.find('|', from + 1) - from - 1);
        std::fprintf(f, "%7.1f %s %s\n", Now() - start, host.c_str(), text);
        std::fclose(f);
    }
}

// Follows a file that comes on a single connection.
class Pace {
    public:
        explicit Pace(std::string origin) : origin_(std::move(origin)), used_(Now()), from_(used_) {}
        void Came() {
            const double gap = Now() - used_;
            if(gap > 1) waited_ += gap;
            if(gap > 3) Note(origin_, "one: nothing for %.1f s", gap);
        }
        // |bytes| were handed over; what that took is not the network.
        void Used(std::size_t bytes) {
            used_ = Now();
            bytes_ += bytes;
            if(used_ - from_ >= 30) Tell();
        }
        void End(int rc, long code) {
            Tell();
            Note(origin_, "one: end, curl %d, HTTP %ld", rc, code);
        }

    private:
        std::string origin_;
        double      used_, from_, waited_ = 0;
        std::size_t bytes_ = 0;
        void Tell() {
            Note(origin_, "one: %.2f MB/s in %.0f s, %.0f of them waiting", static_cast<double>(bytes_) / 1048576 / std::max(0.1, used_ - from_), used_ - from_, waited_);
            from_ = used_;
            waited_ = 0;
            bytes_ = 0;
        }
};

struct StreamControl {
    std::function<bool(const void *, std::size_t)>    write_fn;
    std::function<void(std::uint64_t, std::uint64_t)> on_progress;
    std::function<bool()>                             on_cancel;
    std::uint64_t                                     received = 0;
    bool                                              write_failed = false;
    Pace                                             *pace = nullptr;
};

size_t StreamWriteCallback(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *c = reinterpret_cast<StreamControl *>(userdata);
    const std::size_t total = size * nmemb;
    if(c->write_failed) return 0;
    if(c->pace) c->pace->Came();
    if(!c->write_fn(ptr, total)) {
        c->write_failed = true;
        return 0;
    }
    if(c->pace) c->pace->Used(total);
    c->received += total;
    return total;
}

int StreamXfer(void *userdata, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto *c = reinterpret_cast<StreamControl *>(userdata);
    if(c->on_progress) {
        c->on_progress(c->received,
                       dltotal > 0 ? static_cast<std::uint64_t>(dltotal) : 0);
    }
    return (c->on_cancel && c->on_cancel()) ? 1 : 0;
}

}

// |whole|, when given, gets the size of the file as soon as it is known to come in parts;
// a server that only has it whole is still accepted, from the start.
static StreamResult StreamOne(const std::string &url, std::uint64_t offset, std::uint64_t size,
                              std::function<bool(const void *, std::size_t)> write_fn, const HttpOptions &opts,
                              std::function<void(std::uint64_t, std::uint64_t)> on_progress, std::uint64_t *whole = nullptr) {
    StreamResult res;

    const CurlHandle handle;
    CURL *curl = handle.Get();
    if(!curl) { res.error = "curl init failed"; res.problem = Problem::Memory; return res; }

    if(size > 0) {
        char range_buf[64];
        std::snprintf(range_buf, sizeof(range_buf), "%llu-%llu",
                      static_cast<unsigned long long>(offset),
                      static_cast<unsigned long long>(offset + size - 1));
        curl_easy_setopt(curl, CURLOPT_RANGE, range_buf);
    } else if(offset > 0) {
        char range_buf[32];
        std::snprintf(range_buf, sizeof(range_buf), "%llu-",
                      static_cast<unsigned long long>(offset));
        curl_easy_setopt(curl, CURLOPT_RANGE, range_buf);
    } else if(whole) curl_easy_setopt(curl, CURLOPT_RANGE, "0-");

    RangeHeaderControl header_ctrl;
    header_ctrl.require_partial = size > 0 || offset > 0;
    header_ctrl.optional        = !header_ctrl.require_partial && whole;
    header_ctrl.start           = offset;
    if(whole) write_fn = [&header_ctrl, whole, fn = std::move(write_fn)](const void *d, std::size_t n) {
        if(header_ctrl.code == 206) *whole = header_ctrl.whole;
        return fn(d, n);
    };
    StreamControl ctrl{ std::move(write_fn), std::move(on_progress), opts.cancel };
    std::optional<Pace> pace;
    if(size == 0 || size >= kPartsFrom) ctrl.pace = &pace.emplace(OriginOf(url));

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    FileOptions(curl, opts);
    if(header_ctrl.require_partial || header_ctrl.optional) {
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, RangeHeaderCallback);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header_ctrl);
    }

    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, StreamXfer);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctrl);

    const CURLcode rc = Perform(curl, url, opts, StreamWriteCallback, &ctrl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status_code);
    if(pace) pace->End(static_cast<int>(rc), res.status_code);

    res.bytes = ctrl.received;
    res.whole = header_ctrl.whole;

    if(ctrl.write_failed) {
        res.error = "write callback aborted";
        return res;
    }
    if(header_ctrl.rejected) {
        res.error = "server does not support HTTP range requests";
        res.problem = Problem::Server;
        return res;
    }
    if(rc == CURLE_ABORTED_BY_CALLBACK) {
        res.error = "canceled";
        res.problem = Problem::Canceled;
        return res;
    }
    if(rc != CURLE_OK) {
        res.error = curl_easy_strerror(rc);
        res.problem = ProblemOf(rc, 0);
        return res;
    }
    if((header_ctrl.require_partial && res.status_code == 206) ||
       (!header_ctrl.require_partial && (res.status_code == 200 || res.status_code == 206))) {
        res.success = true;
    } else {
        std::ostringstream err;
        err << "HTTP " << res.status_code;
        res.error = err.str();
        res.problem = ProblemOf(CURLE_OK, res.status_code);
    }
    return res;
}

StreamResult HttpStreamRange(const std::string &url, std::uint64_t offset, std::uint64_t size,
                             std::function<bool(const void *, std::size_t)> write_fn, const HttpOptions &opts,
                             std::function<void(std::uint64_t, std::uint64_t)> on_progress) {
    return StreamOne(url, offset, size, std::move(write_fn), opts, std::move(on_progress));
}

// ---- Several connections --------------------------------------------------------

namespace {

// One connection is timed first, and then all of them, once they have picked up speed. They
// only stay if they bring this much more: a slow card or network gains nothing with them.
constexpr double kTimeOne = 2.5, kSkipOne = 0.5, kTimeAll = 3, kSkipAll = 1, kWorthIt = 1.15;
constexpr double kForget  = 86400;  // after this, it is worth trying again
// Some servers take them all and then hold a few back, so what looked faster comes in fits
// and starts. Each stretch of the download is looked at: waiting for longer than |kGap|
// counts, and with |kWaited| of it, or less than one connection brought, one goes on alone.
constexpr double kStretch = 10, kGap = 1, kWaited = 3, kHeldBack = 30 * 86400.0;
constexpr int    kAlone   = 5;    // attempts, while the server still counts those that left

std::atomic<int>         g_connections{1};
std::atomic<std::size_t> g_piece{4 * 1024 * 1024};

int ConnectionsFor(const std::string &origin) {
    std::lock_guard<std::mutex> lk(g_servers_mtx);
    ReadServers();
    const auto it = g_servers.find(origin);
    const int all = g_several.load() ? g_connections.load() : 1;
    if(it == g_servers.end() || it->second.most == 0 || Clock() > it->second.until) return all;
    return std::min(it->second.most, all);
}

// The speed of a single connection to a server where several were faster; 0: not known.
double Gains(const std::string &origin) {
    std::lock_guard<std::mutex> lk(g_servers_mtx);
    const auto it = g_servers.find(origin);
    return it != g_servers.end() && it->second.gains ? it->second.one : 0;
}

struct Piece {
    std::uint64_t at = 0;
    std::size_t   size = 0, given = 0;    // |given|: already handed over
    std::unique_ptr<char[]> data;
    std::atomic<std::size_t> have{0};     // arrived; only its thread adds to it
    RangeHeaderControl head;
    std::string   url;                    // empty: the one everybody uses
    int           hops = 0;
    bool          asked = false;          // a thread is on it
    bool          again = false;          // was already asked at the first address

    bool Whole() const { return have.load() == size; }
};

// Each connection has its thread: on a single one, those with nothing to read held back the
// others (measured in the emulator, a quarter of the speed of one connection alone).
class PartsTransfer {
    public:
        // |one|: bytes per second of a single connection, to compare. |settled|: several were
        // already faster than that.
        PartsTransfer(const std::string &url, std::uint64_t offset, std::uint64_t size, const HttpOptions &opts, double one, bool settled)
            : url_(url), opts_(opts), origin_(OriginOf(url)), from_(offset), end_(offset + size), one_(one), judged_(settled), next_(offset),
              limit_(ConnectionsFor(origin_)) {}
        ~PartsTransfer() { Leave(); }
        PartsTransfer(const PartsTransfer &) = delete;
        PartsTransfer &operator=(const PartsTransfer &) = delete;

        StreamResult Run(const std::function<bool(const void *, std::size_t)> &write_fn,
                         const std::function<void(std::uint64_t, std::uint64_t)> &on_progress) {
            for(int i = 0, most = limit_; i < most; ++i) {
                auto t = std::make_unique<install::CoreThread>();
                if(!t->Start([this, i] { Work(i == 0); }, 1 + i % 2)) break;
                threads_.push_back(std::move(t));
            }
            if(threads_.empty()) { Fail(Problem::Memory, "no thread for the download"); return res_; }

            std::unique_lock<std::mutex> lk(mtx_);
            bool rest = false;
            while(!over_) {
                if(opts_.cancel && opts_.cancel()) { Fail(Problem::Canceled, "canceled"); break; }
                bool gave = false;
                double found = 0;  // when there was something to hand over
                while(!pieces_.empty()) {
                    Piece &p = *pieces_.front();
                    if(const std::size_t n = p.have.load() - p.given; n > 0) {
                        if(!gave) found = Now();
                        lk.unlock();  // it may take long, and the others go on
                        const bool ok = write_fn(p.data.get() + p.given, n);
                        lk.lock();
                        if(!ok) { Fail(Problem::None, "write callback aborted"); break; }
                        p.given += n;
                        res_.bytes += n;
                        gave = true;
                    }
                    if(p.asked || p.given < p.size) break;
                    spare_.push_back(std::move(p.data));
                    pieces_.pop_front();
                    work_.notify_all();  // there is room for another
                }
                if(over_) break;
                std::uint64_t arrived = res_.bytes;
                for(const auto &p : pieces_) arrived += p->have.load() - p->given;
                if(on_progress) on_progress(arrived, end_ - from_);
                if(open_ && !judged_) Judge(arrived);
                else if(open_ && limit_ > 1) Watch(arrived, found);
                if(pieces_.empty() && open_) {
                    if(next_ >= end_) { res_.success = true; break; }
                    // On one connection, a single request is better than many.
                    if(limit_ == 1) { rest = true; break; }
                }
                if(!gave) news_.wait_for(lk, std::chrono::milliseconds(50));
            }
            lk.unlock();
            Leave();
            return rest ? Rest(write_fn, on_progress) : res_;
        }

    private:
        const std::string  url_;
        const HttpOptions &opts_;
        const std::string  origin_;
        const std::uint64_t from_, end_;

        const double  one_;
        bool          judged_;      // see Judge()
        double        since_ = 0;   // all of them are on their way
        double        mark_at_ = 0;
        std::uint64_t mark_ = 0;
        double        gave_at_ = 0, waited_ = 0;  // see Watch()

        std::mutex mtx_;  // of all that follows
        std::condition_variable news_, work_;  // for who hands over; for the connections
        std::uint64_t      next_;          // still to be asked for
        int                limit_;
        std::string        direct_;        // where the redirects of |url_| end
        bool               open_ = false;  // the first one is bringing data
        std::atomic<bool>  over_{false};
        std::atomic<bool>  held_{false};   // the server holds some back: one goes on alone
        int                alone_ = 0;     // times that one was refused
        double             not_before_ = 0;
        StreamResult       res_;
        std::deque<std::unique_ptr<Piece>>   pieces_;  // in order; the first is being handed over
        std::vector<std::unique_ptr<char[]>> spare_;
        std::vector<std::unique_ptr<install::CoreThread>> threads_;

        // The first reason is the one that counts.
        bool Fail(Problem why, const std::string &text) {
            if(!over_) {
                res_.success = false;
                res_.problem = why;
                res_.error   = text;
            }
            over_ = true;
            return false;
        }

        // Whether all of them bring more than one did. If not, that one goes on alone.
        void Judge(std::uint64_t arrived) {
            const double now = Now();
            if(since_ == 0) since_ = now;
            if(now - since_ < kSkipAll) return;
            if(mark_at_ == 0) { mark_at_ = now; mark_ = arrived; }
            if(now - since_ < kTimeAll) return;
            const bool worth = static_cast<double>(arrived - mark_) / (now - mark_at_) > one_ * kWorthIt;
            const std::uint64_t mark = mark_;
            judged_ = true;
            mark_at_ = 0;
            Note(origin_, "%d at once: %.2f MB/s, one alone %.2f: %s", limit_, static_cast<double>(arrived - mark) / 1048576 / (now - since_ - kSkipAll), one_ / 1048576, worth ? "they stay" : "one goes on");
            std::lock_guard<std::mutex> lk(g_servers_mtx);
            if(worth) { Server &s = g_servers[origin_]; s.gains = true; s.one = one_; return; }
            limit_ = 1;
            KeepServer(origin_, 1, kForget);
        }

        // The comparison is of a moment: whether it still holds, to the end of the file.
        void Watch(std::uint64_t arrived, double found) {
            const double now = Now();
            if(gave_at_ == 0) gave_at_ = now;
            if(mark_at_ == 0) { mark_at_ = now; mark_ = arrived; waited_ = 0; }
            const double gap = (found > 0 ? found : now) - gave_at_, waited = waited_ + (gap > kGap ? gap : 0);
            if(found > 0) { gave_at_ = now; waited_ = waited; }
            const bool full = now - mark_at_ >= kStretch;
            const bool off = !g_several.load();  // turned off meanwhile
            if(!off && waited < kWaited && !(full && static_cast<double>(arrived - mark_) / (now - mark_at_) < one_)) {
                if(full && gap <= kGap) mark_at_ = 0;  // not in the middle of a wait
                return;
            }
            // The end of a file has less and less to bring.
            if(!off && next_ >= end_ && waited < kWaited) return;
            Note(origin_, "%d at once: %.2f MB/s in %.0f s, %.1f waiting: one goes on", limit_, static_cast<double>(arrived - mark_) / 1048576 / std::max(0.1, now - mark_at_), now - mark_at_, waited);
            // All of them stop, those held back too. What came stays.
            limit_ = 1;
            held_  = true;
            not_before_ = now + 0.5;
            work_.notify_all();
            if(off) return;
            std::lock_guard<std::mutex> lk(g_servers_mtx);
            KeepServer(origin_, 1, kHeldBack);
        }

        void Leave() {
            {
                std::lock_guard<std::mutex> lk(mtx_);
                over_ = true;
            }
            work_.notify_all();
            for(auto &t : threads_) t->Join();
            threads_.clear();
        }

        int Active() const {
            return static_cast<int>(std::count_if(pieces_.begin(), pieces_.end(), [](const auto &p) { return p->asked; }));
        }

        // What a connection does next; nullptr: nothing for now. The first goes alone until it
        // brings something: it finds where the redirects end.
        Piece *Next() {
            const int most = open_ ? limit_ : 1, active = Active();
            if(active >= most || (not_before_ > 0 && Now() < not_before_)) return nullptr;
            for(auto &p : pieces_) if(!p->asked && !p->Whole()) return p.get();
            if(open_ ? limit_ < 2 || next_ >= end_ : !pieces_.empty()) return nullptr;
            if(pieces_.size() >= 2 * static_cast<std::size_t>(most)) return nullptr;
            const std::uint64_t piece = g_piece.load();
            auto p = std::make_unique<Piece>();
            p->at   = next_;
            p->size = static_cast<std::size_t>(std::min(piece, end_ - next_));
            if(!spare_.empty()) { p->data = std::move(spare_.back()); spare_.pop_back(); }
            else p->data.reset(new(std::nothrow) char[piece]);
            if(!p->data) {
                if(pieces_.empty()) Fail(Problem::Memory, "not enough memory");
                limit_ = std::max(1, active);
                return nullptr;
            }
            next_ += p->size;
            pieces_.push_back(std::move(p));
            return pieces_.back().get();
        }

        void Work(bool first) {
            CURLM *multi = curl_multi_init();  // keeps the connection from one piece to the next
            std::unique_lock<std::mutex> lk(mtx_);
            if(multi == nullptr) Fail(Problem::Memory, "curl init failed");
            // Alone, the others leave: even idle, they count for the server.
            while(!over_ && (first || limit_ > 1)) {
                // An exception here would end the app.
                try {
                    Piece *p = Next();
                    if(p == nullptr) {
                        if(over_) break;
                        if(not_before_ > 0) work_.wait_for(lk, std::chrono::milliseconds(100));
                        else work_.wait(lk);
                        continue;
                    }
                    p->asked = true;
                    if(p->url.empty()) { p->url = direct_.empty() ? url_ : direct_; p->hops = 0; }
                    const std::size_t before = p->have.load();
                    const bool alone = held_;
                    lk.unlock();
                    long code = 0;
                    std::string next;
                    const CURLcode rc = Ask(multi, *p, code, next, alone);
                    lk.lock();
                    p->asked = false;
                    if(!over_ && held_ && !alone) p->url.clear();  // told to stop
                    else if(!over_) Ended(*p, rc, code, next, p->have.load() > before);
                } catch(const std::exception &e) {
                    if(!lk.owns_lock()) lk.lock();
                    Fail(Problem::Memory, e.what());
                }
                news_.notify_one();
                work_.notify_all();
            }
            news_.notify_one();
            work_.notify_all();
            lk.unlock();
            if(multi != nullptr) curl_multi_cleanup(multi);
        }

        struct Taking { PartsTransfer *all; Piece *p; bool known = false; };

        static size_t Take(char *ptr, size_t size, size_t nmemb, void *userdata) {
            auto &t = *static_cast<Taking *>(userdata);
            Piece &p = *t.p;
            const std::size_t bytes = size * nmemb;
            if(p.head.code != 206) return bytes;  // the page of a redirect or of an error
            if(!t.known) {
                if(!t.all->Learn(p)) return 0;
                t.known = true;
            }
            const std::size_t have = p.have.load(), fit = std::min(bytes, p.size - have);
            std::memcpy(p.data.get() + have, ptr, fit);
            p.have.store(have + fit);
            t.all->news_.notify_one();
            return fit;  // a server that sends more than asked is stopped
        }

        // One request, without the lock. |alone|: after the others were told to stop.
        CURLcode Ask(CURLM *multi, Piece &p, long &code, std::string &next, bool alone) {
            const CurlHandle handle;
            CURL *curl = handle.Get();
            if(curl == nullptr) return CURLE_OUT_OF_MEMORY;
            p.head = {};
            p.head.require_partial = true;
            p.head.start           = p.at + p.have.load();
            Taking taking{this, &p};
            FileOptions(curl, opts_);
            curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 0L);  // the next piece goes on the same connection
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);  // see Perform()
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
            curl_easy_setopt(curl, CURLOPT_URL, p.url.c_str());
            curl_easy_setopt(curl, CURLOPT_RANGE, (std::to_string(p.head.start) + "-" + std::to_string(p.at + p.size - 1)).c_str());
            struct curl_slist *headers = HeadersFor(opts_.extra_headers, SameServer(origin_, OriginOf(p.url)));
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            ApplyLogin(curl, p.url);
            curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, ReadSize(p.url));
            curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, RangeHeaderCallback);
            curl_easy_setopt(curl, CURLOPT_HEADERDATA, &p.head);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, Take);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &taking);

            CURLcode rc = CURLE_ABORTED_BY_CALLBACK;
            if(curl_multi_add_handle(multi, curl) != CURLM_OK) rc = CURLE_OUT_OF_MEMORY;
            else {
                for(bool done = false; !done && !over_ && held_ == alone;) {
                    int running = 0, left = 0;
                    if(curl_multi_perform(multi, &running) != CURLM_OK) { rc = CURLE_OUT_OF_MEMORY; break; }
                    while(const CURLMsg *m = curl_multi_info_read(multi, &left))
                        if(m->msg == CURLMSG_DONE) { rc = m->data.result; done = true; }
                    if(!done) curl_multi_poll(multi, nullptr, 0, 100, nullptr);
                }
                char *to = nullptr;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
                if(rc == CURLE_OK && curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &to) == CURLE_OK && to != nullptr) next = to;
                curl_multi_remove_handle(multi, curl);
            }
            curl_slist_free_all(headers);
            return rc;
        }

        // What the head of an answer tells about the file. From its thread, at the first data.
        bool Learn(Piece &p) {
            std::lock_guard<std::mutex> lk(mtx_);
            if(res_.whole == 0) res_.whole = p.head.whole;
            if(res_.whole != p.head.whole) return Fail(Problem::Server, "the file changed in the server");
            if(p.hops > 0) direct_ = p.url;
            open_ = true;
            work_.notify_all();
            return true;
        }

        void Ended(Piece &p, CURLcode rc, long code, const std::string &next, bool came) {
            res_.status_code = code;
            if(p.Whole()) return;
            if(!next.empty()) {
                if(++p.hops > 8) Fail(Problem::Network, curl_easy_strerror(CURLE_TOO_MANY_REDIRECTS));
                p.url = next;
                return;
            }
            const std::string asked = std::exchange(p.url, "");
            // It dropped halfway: what came stays, and the rest is asked for.
            if(came) { p.again = false; alone_ = 0; return; }
            // An address given by a redirect may not last as long as the download. All who
            // were using it are told so, and only the first finds it still in place.
            if(!p.again && asked != url_) {
                p.again = true;
                if(asked == direct_) direct_.clear();
                return;
            }
            // Too many for this server, or for this network. The others go on.
            if(open_ && limit_ > 1) {
                limit_ = std::max(1, std::min(limit_ - 1, Active()));
                Note(origin_, "refused, curl %d, HTTP %ld: %d at once", static_cast<int>(rc), code, limit_);
                if(rc == CURLE_OK) Fewer(limit_);
                return;
            }
            if(held_ && !p.head.rejected && ++alone_ < kAlone) { not_before_ = Now() + alone_; return; }
            if(p.head.rejected) Fail(Problem::Server, "server does not support HTTP range requests");
            else if(rc != CURLE_OK) Fail(ProblemOf(rc, 0), curl_easy_strerror(rc));
            else if(code == 206) Fail(Problem::Network, "the connection ended too early");
            else Fail(ProblemOf(rc, code), "HTTP " + std::to_string(code));
        }

        void Fewer(int most) const {
            std::lock_guard<std::mutex> lk(g_servers_mtx);
            KeepServer(origin_, most, kHeldBack);
        }

        StreamResult Rest(const std::function<bool(const void *, std::size_t)> &write_fn,
                          const std::function<void(std::uint64_t, std::uint64_t)> &on_progress) {
            const std::uint64_t had = res_.bytes, whole = res_.whole;
            StreamResult r = HttpStreamRange(url_, next_, end_ - next_, write_fn, opts_, [&](std::uint64_t got, std::uint64_t) {
                if(on_progress) on_progress(had + got, end_ - from_);
            });
            r.bytes += had;
            if(whole > 0) r.whole = whole;
            return r;
        }
};

}

void SetConnections(int most, std::size_t piece) {
    g_connections.store(std::max(1, most));
    g_piece.store(piece);
}

void SetSeveralConnections(bool on) { g_several.store(on); }

StreamResult HttpStreamParts(const std::string &url, std::uint64_t offset, std::uint64_t size,
                             std::function<bool(const void *, std::size_t)> write_fn, const HttpOptions &opts,
                             std::function<void(std::uint64_t, std::uint64_t)> on_progress) {
    const std::string origin = OriginOf(url);
    if((size > 0 && size < kPartsFrom) || ConnectionsFor(origin) < 2)
        return HttpStreamRange(url, offset, size, std::move(write_fn), opts, std::move(on_progress));

    // One connection, as if it were the only one: what is short or cannot come in parts ends
    // here. Then it stops, and the others go on from there.
    double one = Gains(origin);
    const bool settled = one > 0;
    std::uint64_t got = 0, end = offset + size;
    if(!settled || size == 0) {
        double start = 0, mark_at = 0;
        std::uint64_t whole = 0, mark = 0;
        bool enough = false;
        const StreamResult r = StreamOne(url, offset, size, [&](const void *d, std::size_t n) {
            if(!write_fn(d, n)) return false;
            got += n;
            if(size == 0) end = whole;
            const double now = Now();
            if(start == 0) start = now;
            if(now - start >= kSkipOne && mark_at == 0) { mark_at = now; mark = got; }
            enough = whole > 0 && end >= offset + got + kPartsFrom && (settled || now - start >= kTimeOne);
            if(enough && !settled && now > mark_at) one = static_cast<double>(got - mark) / (now - mark_at);
            return !enough;
        }, opts, on_progress, &whole);
        if(!enough) return r;
    }
    StreamResult r = PartsTransfer(url, offset + got, end - offset - got, opts, one, settled).Run(write_fn,
        [&](std::uint64_t arrived, std::uint64_t) { if(on_progress) on_progress(got + arrived, end - offset); });
    r.bytes += got;
    return r;
}

}
