#include <net/CurlRuntime.hpp>

#include <cstdio>
#include <mutex>
#include <vector>

#include <sys/socket.h>

#include <curl/curl.h>
#include <switch.h>

namespace pinx::net {
namespace {

std::mutex          g_pool_mtx;
std::vector<CURL *> g_pool;  // not in use

std::mutex  g_start_mtx;
bool        g_started = false;
std::string g_failure;

// curl keeps sessions of the ssl and csrng services of the console, which are few.
Result AskServices() {
    Result rc = sslInitialize(3);
    if(R_FAILED(rc)) return rc;
    rc = csrngInitialize();
    if(R_SUCCEEDED(rc)) csrngExit();
    sslExit();
    return rc;
}

// A failure is not kept: the next request tries again.
bool Started() {
    std::lock_guard<std::mutex> lk(g_start_mtx);
    if(g_started) return true;
    if(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) return g_started = true;
    curl_global_cleanup();  // it counts the failed one too, and would say yes to the next
    const Result rc = AskServices();
    char text[48];
    std::snprintf(text, sizeof(text), "curl init failed (%04d-%04d)", static_cast<int>(2000 + R_MODULE(rc)), static_cast<int>(R_DESCRIPTION(rc)));
    g_failure = text;
    return false;
}

extern "C" int BaseSockopts(void *, curl_socket_t fd, curlsocktype) {
    struct linger lin;
    lin.l_onoff  = 1;
    lin.l_linger = 0;
    setsockopt(static_cast<int>(fd), SOL_SOCKET, SO_LINGER, &lin, sizeof(lin));
    return CURL_SOCKOPT_OK;
}

}

std::string CurlFailure() {
    std::lock_guard<std::mutex> lk(g_start_mtx);
    return g_failure.empty() ? "curl init failed" : g_failure;
}

void StopCurl() {
    std::lock_guard<std::mutex> lk(g_start_mtx);
    if(g_started) curl_global_cleanup();
    g_started = false;
}

CurlHandle::CurlHandle() {
    if(!Started()) return;
    {
        std::lock_guard<std::mutex> lk(g_pool_mtx);
        if(!g_pool.empty()) { curl_ = g_pool.back(); g_pool.pop_back(); }
    }
    if(curl_ != nullptr) curl_easy_reset(curl_);
    else curl_ = curl_easy_init();
    if(curl_ == nullptr) return;
    curl_easy_setopt(curl_, CURLOPT_SOCKOPTFUNCTION, BaseSockopts);
    curl_easy_setopt(curl_, CURLOPT_SOCKOPTDATA, nullptr);
}

CurlHandle::~CurlHandle() {
    if(curl_ == nullptr) return;
    // Nothing of this request may be pointed to from here on.
    curl_easy_reset(curl_);
    std::lock_guard<std::mutex> lk(g_pool_mtx);
    g_pool.push_back(curl_);
}

}
