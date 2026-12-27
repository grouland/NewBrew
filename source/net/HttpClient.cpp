#include <net/HttpClient.hpp>
#include <net/CurlRuntime.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <sys/stat.h>

#include <curl/curl.h>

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
    std::uint64_t start    = 0;      // first byte asked for
    bool          rejected = false;  // another one was sent, or the whole file
    bool          page     = false;  // what was sent is a web page: a login of the network, a limit
    long          code     = 0;
    std::uint64_t whole    = 0;      // size of the file, when the answer tells it
};

size_t RangeHeaderCallback(char *buffer, size_t size, size_t nitems, void *userdata) {
    const size_t total = size * nitems;
    auto &c = *static_cast<RangeHeaderControl *>(userdata);
    if(!c.require_partial) return total;

    std::string line(buffer, total);
    if(line.rfind("HTTP/", 0) == 0) {
        const std::size_t space = line.find(' ');
        c.code = space == std::string::npos ? 0 : std::strtol(line.c_str() + space + 1, nullptr, 10);
        c.page = false;
        return total;
    }
    const bool other = c.code >= 200 && c.code < 300 && c.code != 206;
    if(other && line.find_first_not_of("\r\n") == std::string::npos) {  // the end of the head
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
        // Over HTTPS the emulator does not report what it has already deciphered: a
        // read that leaves some behind waits forever, so each one takes all it can.
        // Over plain HTTP large reads return nothing there; 16 KB is curl's own size.
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, (g_large_reads.load() || url.rfind("https:", 0) == 0 ? 512L : 16L) * 1024L);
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
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewBrew/" APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, opts.connect_timeout_ms);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);

    // Not CURLOPT_RESUME_FROM: with it, the page of a redirect counts as a server that
    // cannot continue. RangeHeaderCallback checks where the answer starts.
    if(resume_from > 0) curl_easy_setopt(curl, CURLOPT_RANGE, (std::to_string(resume_from) + "-").c_str());

    RangeHeaderControl header_ctrl{resume_from > 0, resume_from};
    if(header_ctrl.require_partial) {
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, RangeHeaderCallback);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header_ctrl);
    }

    if(opts.verify_tls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/certs/cacert.pem");
    }
    else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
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

struct StreamControl {
    std::function<bool(const void *, std::size_t)>    write_fn;
    std::function<void(std::uint64_t, std::uint64_t)> on_progress;
    std::function<bool()>                             on_cancel;
    std::uint64_t                                     received = 0;
    bool                                              write_failed = false;
};

size_t StreamWriteCallback(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *c = reinterpret_cast<StreamControl *>(userdata);
    const std::size_t total = size * nmemb;
    if(c->write_failed) return 0;
    if(!c->write_fn(ptr, total)) {
        c->write_failed = true;
        return 0;
    }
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

StreamResult HttpStreamRange(const std::string &url,
                              std::uint64_t offset,
                              std::uint64_t size,
                              std::function<bool(const void *, std::size_t)> write_fn,
                              const HttpOptions &opts,
                              std::function<void(std::uint64_t, std::uint64_t)> on_progress) {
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
    }

    StreamControl ctrl{ std::move(write_fn), std::move(on_progress), opts.cancel };
    RangeHeaderControl header_ctrl{size > 0 || offset > 0, offset};

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewBrew/" APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    if(header_ctrl.require_partial) {
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, RangeHeaderCallback);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header_ctrl);
    }
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, opts.connect_timeout_ms);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);

    if(opts.verify_tls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/certs/cacert.pem");
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, StreamXfer);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctrl);

    const CURLcode rc = Perform(curl, url, opts, StreamWriteCallback, &ctrl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status_code);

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

}
