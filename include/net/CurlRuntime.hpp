#pragma once

#include <string>

// Opaque curl typedef so this header does not pull in <curl/curl.h>. It matches
// libcurl's own default (no CURL_STRICTER), so including both is harmless.
typedef void CURL;

namespace pinx::net {

// An easy handle with its options cleared, for one request. It comes from a pool and
// goes back to it: threads are created for each catalog, download and installation,
// and a handle of their own, never freed, would keep up to 512 KB for each one.
//
// Handles are never passed to curl_easy_cleanup, which has been observed to segfault
// on tainted ones: the pool only grows to the number of requests at the same time.
//
// Every handle has SO_LINGER { l_onoff=1, l_linger=0 }, so that the end of the app
// cannot hang on dead peers when socketExit closes what curl left open.
class CurlHandle {
    public:
        CurlHandle();
        ~CurlHandle();
        CurlHandle(const CurlHandle &) = delete;
        CurlHandle &operator=(const CurlHandle &) = delete;

        CURL *Get() const { return curl_; }  // nullptr when curl did not start

    private:
        CURL *curl_ = nullptr;
};

std::string CurlFailure();  // why there is no handle, in English

// Gives back what curl holds of the console. After the last request and before socketExit():
// the version that opens next runs in the same process, where what was left open still counts.
void StopCurl();

}
