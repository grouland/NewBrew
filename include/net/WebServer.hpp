#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace pinx::net {

struct WebRequest {
    std::string method, path, body;
    std::map<std::string, std::string> headers, query;  // the names of the headers in lower case
    std::uint64_t size = 0;                             // of the body, which may not be here

    std::string Header(const std::string &name) const { const auto it = headers.find(name); return it == headers.end() ? "" : it->second; }
    std::string Query(const std::string &name) const { const auto it = query.find(name); return it == query.end() ? "" : it->second; }
    std::string Cookie(const std::string &name) const;
};

struct WebResponse {
    int         status = 200;
    std::string body, type = "application/json; charset=utf-8";
    std::vector<std::string> headers = {};
    bool        keep = false;  // the browser may use it again without asking
};

// A small HTTP server for the local network, on a thread of its own: many connections, but
// one answer at a time. It knows nothing of what it serves.
class WebServer {
    public:
        // A large body goes to who asked for it as it comes. |end| always comes once: false
        // when it was cut short.
        struct Sink {
            std::function<bool(const char *, std::size_t)> write;
            std::function<WebResponse(bool whole)>         end;
            bool refused = false;  // it is only read to be answered, and not for long
        };
        // All called from the thread of the server.
        struct Site {
            std::function<WebResponse(const WebRequest &)> answer;
            // Before the body: a sink to receive it, or nothing for a small one.
            std::function<std::unique_ptr<Sink>(const WebRequest &)> receive;
        };

        ~WebServer() { Stop(); }
        void Start(Site site);  // on the first free port from kPort
        void Stop();            // cancels and joins; call before the sockets close
        bool Running() const { return thread_.joinable(); }

        static constexpr int kPort = 8080, kPorts = 5;
        int           Port() const { return port_.load(); }        // 0: it is not listening
        std::uint32_t Address() const { return address_.load(); }  // of the console, as inet_ntoa takes it; 0: no network

    private:
        struct Client;
        Site                       site_;
        std::thread                thread_;
        std::atomic<bool>          stop_{false};
        std::atomic<int>           port_{0};
        std::atomic<std::uint32_t> address_{0};

        void Run();
        int  Listen();
        bool Serve(Client &c);  // false: nothing happened
        void Parse(Client &c);
        void Reply(Client &c, const WebResponse &r);
};

}
