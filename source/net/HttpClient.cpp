#include <net/HttpClient.hpp>
#include <net/CurlRuntime.hpp>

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
};

int XferCancel(void *userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto *c = reinterpret_cast<CancelControl *>(userdata);
    if((c == nullptr) || !c->cb) {
        return 0;
    }
    return c->cb() ? 1 : 0;
}

struct RangeHeaderControl {
    bool require_partial = false;
    bool rejected        = false;
};

size_t RangeHeaderCallback(char *buffer, size_t size, size_t nitems, void *userdata) {
    const size_t total = size * nitems;
    auto *ctrl = reinterpret_cast<RangeHeaderControl *>(userdata);
    if(ctrl == nullptr || !ctrl->require_partial) {
        return total;
    }

    const std::string line(buffer, total);
    if(line.rfind("HTTP/", 0) != 0) {
        return total;
    }

    const std::size_t code_pos = line.find(' ');
    if(code_pos == std::string::npos || code_pos + 1 >= line.size()) {
        return total;
    }

    char *end = nullptr;
    const long code = std::strtol(line.c_str() + code_pos + 1, &end, 10);
    if(code >= 200 && code < 300 && code != 206) {
        ctrl->rejected = true;
        return 0;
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

// |first|: the address asked for, not one a redirect led to.
void ApplyLogin(CURL *curl, const std::string &url, const HttpOptions &opts, bool first) {
    curl_easy_setopt(curl, CURLOPT_USERNAME, nullptr);
    curl_easy_setopt(curl, CURLOPT_PASSWORD, nullptr);
    Login login;
    if(first) login = {"", opts.username, opts.password};
    if(login.username.empty() && login.password.empty()) {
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
};

// The body of a redirect is not part of the file.
size_t WriteBody(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *sink = reinterpret_cast<Sink *>(userdata);
    long code = 0;
    curl_easy_getinfo(sink->curl, CURLINFO_RESPONSE_CODE, &code);
    return code >= 300 && code < 400 ? size * nmemb : sink->fn(ptr, size, nmemb, sink->data);
}

// Follows redirects here, because curl 7.69 sends the password again to another
// port or protocol of the same host. The login is chosen anew for each address.
CURLcode Perform(CURL *curl, std::string url, const HttpOptions &opts, curl_write_callback fn, void *data) {
    Sink sink{curl, fn, data};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    for(int hop = 0; hop <= 8; ++hop) {
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        ApplyLogin(curl, url, opts, hop == 0);
        // Over HTTPS the emulator does not report what it has already deciphered: a
        // read that leaves some behind waits forever, so each one takes all it can.
        // Over plain HTTP large reads return nothing there; 16 KB is curl's own size.
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, (url.rfind("https:", 0) == 0 ? 512L : 16L) * 1024L);
        const CURLcode rc = curl_easy_perform(curl);
        char *next = nullptr;
        if(rc != CURLE_OK || curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &next) != CURLE_OK || next == nullptr) return rc;
        url = next;
    }
    return CURLE_TOO_MANY_REDIRECTS;
}

}

void SetLogins(std::vector<Login> logins) {
    std::lock_guard<std::mutex> lk(g_logins_mtx);
    g_logins = std::move(logins);
}

HttpResponse Get(const std::string &url, const HttpOptions &opts) {
    HttpResponse res;

    CURL *curl = AcquireThreadCurlHandle();
    if(curl == nullptr) {
        res.error = "curl init failed";
        return res;
    }

    StringSink sink{{}, opts.body_limit};
    struct curl_slist *headers = nullptr;
    for(const auto &h : opts.extra_headers) {
        headers = curl_slist_append(headers, h.c_str());
    }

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

    if(headers != nullptr) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }


    CancelControl cancel_ctrl{opts.cancel};
    if(cancel_ctrl.cb) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, XferCancel);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cancel_ctrl);
    }

    const CURLcode rc = Perform(curl, url, opts, WriteToString, &sink);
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

    if(headers != nullptr) {
        curl_slist_free_all(headers);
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

DownloadResult Download(const std::string &url,
                        const std::string &dest_path,
                        const HttpOptions &opts,
                        std::function<void(const DownloadProgress &)> on_progress,
                        std::function<bool()> on_cancel) {
    DownloadResult res;

    CURL *curl = AcquireThreadCurlHandle();
    if(curl == nullptr) {
        res.error = "curl init failed";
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
        return res;
    }

    struct curl_slist *headers = nullptr;
    for(const auto &h : opts.extra_headers) {
        headers = curl_slist_append(headers, h.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewBrew/" APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, opts.connect_timeout_ms);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);

    if(resume_from > 0) {
        curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(resume_from));
    }

    RangeHeaderControl header_ctrl{resume_from > 0, false};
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

    if(headers != nullptr) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }

    DownloadControl ctrl{std::move(on_progress), std::move(on_cancel), resume_from};
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, DownloadXfer);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctrl);

    const CURLcode rc = Perform(curl, url, opts, WriteToFile, fp);
    res.bad_tls = IsTlsError(rc);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status_code);
    std::fclose(fp);

    if(headers != nullptr) {
        curl_slist_free_all(headers);
    }

    {
        struct stat st;
        if(::stat(dest_path.c_str(), &st) == 0) {
            res.bytes = static_cast<std::uint64_t>(st.st_size);
        }
    }

    if(header_ctrl.rejected) {
        res.error = "server does not support resume/range requests";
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
    }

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

    CURL *curl = AcquireThreadCurlHandle();
    if(!curl) { res.error = "curl init failed"; return res; }

    struct curl_slist *headers = nullptr;
    for(const auto &h : opts.extra_headers) {
        headers = curl_slist_append(headers, h.c_str());
    }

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
    RangeHeaderControl header_ctrl{size > 0 || offset > 0, false};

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

    if(headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, StreamXfer);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctrl);

    const CURLcode rc = Perform(curl, url, opts, StreamWriteCallback, &ctrl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status_code);
    if(headers) curl_slist_free_all(headers);
    curl_easy_setopt(curl, CURLOPT_RANGE, nullptr);

    res.bytes = ctrl.received;

    if(ctrl.write_failed) {
        res.error = "write callback aborted";
        return res;
    }
    if(header_ctrl.rejected) {
        res.error = "server does not support HTTP range requests";
        return res;
    }
    if(rc == CURLE_ABORTED_BY_CALLBACK) {
        res.error = "canceled";
        return res;
    }
    if(rc != CURLE_OK) {
        res.error = curl_easy_strerror(rc);
        return res;
    }
    if((header_ctrl.require_partial && res.status_code == 206) ||
       (!header_ctrl.require_partial && (res.status_code == 200 || res.status_code == 206))) {
        res.success = true;
    } else {
        std::ostringstream err;
        err << "HTTP " << res.status_code;
        res.error = err.str();
    }
    return res;
}

}
