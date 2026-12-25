#include <net/CurlRuntime.hpp>

#include <mutex>
#include <vector>

#include <sys/socket.h>

#include <curl/curl.h>

namespace pinx::net {
namespace {

std::mutex          g_pool_mtx;
std::vector<CURL *> g_pool;  // not in use

bool Started() {
    static const bool ok = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    return ok;
}

extern "C" int BaseSockopts(void *, curl_socket_t fd, curlsocktype) {
    struct linger lin;
    lin.l_onoff  = 1;
    lin.l_linger = 0;
    setsockopt(static_cast<int>(fd), SOL_SOCKET, SO_LINGER, &lin, sizeof(lin));
    return CURL_SOCKOPT_OK;
}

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
