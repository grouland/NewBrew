#include <net/WebServer.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <switch.h>

namespace pinx::net {
namespace {

constexpr std::size_t kMaxHead = 16 * 1024, kMaxBody = 64 * 1024, kClients = 16;
// In an emulator a larger read comes back empty, as if the other side had left.
constexpr std::size_t kRead = 16 * 1024, kSend = 32 * 1024;
constexpr std::size_t kEach = 10;  // connections of one device still without an answer; a browser opens up to 6
constexpr double      kQuiet = 20, kAddressEvery = 3;  // seconds
constexpr double      kAsking = 10, kAnswering = 60;    // for the whole request, and for all of it

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool Later() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

// Only from the local network, even if the router sends here what comes from outside.
bool Near(std::uint32_t ip) {
    const std::uint32_t a = ntohl(ip);
    return a >> 24 == 10 || a >> 24 == 127 || a >> 20 == 0xAC1 || a >> 16 == 0xC0A8 || a >> 16 == 0xA9FE;
}

std::string Lower(std::string s) {
    for(char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string Trim(const std::string &s) {
    const auto a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string Decode(const std::string &s) {
    const auto hex = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(static_cast<unsigned char>(c)) - 'a' + 10; };
    std::string out;
    for(std::size_t i = 0; i < s.size(); ++i) {
        if(s[i] == '+') out += ' ';
        else if(s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        }
        else out += s[i];
    }
    return out;
}

const char *Reason(int status) {
    switch(status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 503: return "Service Unavailable";
        default:  return "Error";
    }
}

}

std::string WebRequest::Cookie(const std::string &name) const {
    const std::string all = Header("cookie");
    for(std::size_t i = 0; i < all.size();) {
        const std::size_t end = std::min(all.find(';', i), all.size());
        const std::string one = Trim(all.substr(i, end - i));
        if(one.rfind(name + "=", 0) == 0) return one.substr(name.size() + 1);
        i = end + 1;
    }
    return "";
}

struct WebServer::Client {
    int                   fd = -1;
    std::uint32_t         from = 0;
    double                born = 0, last = 0;
    std::string           in, out;
    std::size_t           sent = 0;
    bool                  parsed = false, failed = false, told = false;  // told: all was sent
    WebRequest            request;
    std::unique_ptr<Sink> sink;
    std::uint64_t         left = 0;  // of the body, for the sink

    Client(int f, std::uint32_t ip, double now) : fd(f), from(ip), born(now), last(now) {}
    ~Client() {
        if(sink) sink->end(false);
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    bool Replying() const { return !out.empty(); }
    // Whoever says nothing, or very little at a time, does not keep the place of the others.
    bool Late(double now) const {
        if(now - last > kQuiet) return true;
        return !(sink && !sink->refused) && now - born > (parsed ? kAnswering : kAsking);
    }
};

void WebServer::Start(Site site) {
    if(Running()) return;
    site_ = std::move(site);
    stop_.store(false);
    thread_ = std::thread(&WebServer::Run, this);
}

void WebServer::Stop() {
    stop_.store(true);
    if(thread_.joinable()) thread_.join();
}

int WebServer::Listen() {
    int first = kPort;
#ifdef PNX_TEST_INPUT
    if(std::FILE *f = std::fopen("sdmc:/switch/NewBrew/teste_porta.txt", "r")) {
        if(std::fscanf(f, "%d", &first) != 1) first = kPort;
        std::fclose(f);
    }
#endif
    for(int port = first; port < first + kPorts; ++port) {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if(fd < 0) return -1;
        const int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in at{};
        at.sin_family      = AF_INET;
        at.sin_port        = htons(static_cast<std::uint16_t>(port));
        at.sin_addr.s_addr = htonl(INADDR_ANY);
        if(bind(fd, reinterpret_cast<sockaddr *>(&at), sizeof(at)) == 0 && listen(fd, kClients) == 0) {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            port_.store(port);
            return fd;
        }
        close(fd);
    }
    return -1;
}

// Nothing here waits inside the system: that would hold one of the few sessions the
// console has for the network, which downloads need.
void WebServer::Run() {
    int listener = -1;
    double before = Now(), asked = -kAddressEvery, busy = 0;
    std::vector<std::unique_ptr<Client>> clients;
    while(!stop_.load()) {
        const double now = Now();
        // The console slept, or was on the HOME menu: what was open may be dead without saying so.
        const bool slept = now - before > 5;
        before = now;
        if(listener >= 0 && slept) { close(listener); listener = -1; port_.store(0); clients.clear(); }
        if(now - asked >= kAddressEvery) {
            asked = now;
            const auto ip = static_cast<std::uint32_t>(gethostid());
            const bool none = ip == 0 || ip == 0xFFFFFFFF || (ntohl(ip) >> 24) == 127;
            if(const std::uint32_t old = address_.exchange(none ? 0 : ip); old != (none ? 0 : ip) && listener >= 0) { close(listener); listener = -1; port_.store(0); }
            if(listener < 0) listener = Listen();
        }

        bool moved = false;
        while(listener >= 0 && clients.size() < kClients) {
            sockaddr_in who{};
            socklen_t size = sizeof(who);
            const int fd = accept(listener, reinterpret_cast<sockaddr *>(&who), &size);
            if(fd < 0) {
                if(!Later() && errno != ECONNABORTED) { close(listener); listener = -1; port_.store(0); }
                break;
            }
            const std::uint32_t ip = who.sin_addr.s_addr;
            if(!Near(ip) || static_cast<std::size_t>(std::count_if(clients.begin(), clients.end(), [&](const auto &c) { return c->from == ip && !c->told; })) >= kEach) { close(fd); continue; }
            const int yes = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            clients.push_back(std::make_unique<Client>(fd, ip, now));
            moved = true;
        }
        // A large body keeps its turn for a while; the others wait less than anyone notices.
        for(const auto &c : clients) for(const double from = Now(); Serve(*c);) {
            c->last = Now();
            moved   = true;
            if(!c->sink || c->last - from > 0.1) break;
        }
        std::erase_if(clients, [&](const auto &c) { return c->failed || c->Late(Now()); });
        before = Now();  // what it took to answer is not sleep
        if(moved) busy = Now();
        else svcSleepThread(Now() - busy < 1 ? 2'000'000 : 20'000'000);
    }
    clients.clear();
    if(listener >= 0) close(listener);
    port_.store(0);
}

bool WebServer::Serve(Client &c) {
    // Closing at once could throw away what is still on its way: the other side does it.
    if(c.told) {
        char rest[512];
        const auto n = recv(c.fd, rest, sizeof(rest), 0);
        c.failed = n == 0 || (n < 0 && !Later()) || Now() - c.last > 2;
        return false;
    }
    if(c.Replying()) {
        const auto n = send(c.fd, c.out.data() + c.sent, std::min(c.out.size() - c.sent, kSend), 0);
        if(n < 0) { c.failed = !Later(); return false; }
        c.sent += static_cast<std::size_t>(n);
        // One answer for each connection.
        if(c.sent == c.out.size()) { c.told = true; shutdown(c.fd, SHUT_WR); }
        return true;
    }

    char buffer[kRead];
    const auto n = recv(c.fd, buffer, sizeof(buffer), 0);
    if(n == 0) { c.failed = true; return false; }
    if(n < 0) { c.failed = !Later(); return false; }
    const char *data = buffer;
    std::size_t size = static_cast<std::size_t>(n);
    if(!c.sink) {
        c.in.append(data, size);
        if(!c.parsed) Parse(c);
        if(c.Replying() || !c.parsed) return true;
        if(!c.sink) {
            if(c.in.size() < c.request.size) return true;
            c.request.body = c.in.substr(0, static_cast<std::size_t>(c.request.size));
            Reply(c, site_.answer(c.request));
            return true;
        }
        data = c.in.data();  // what came together with the headers
        size = c.in.size();
    }
    size = static_cast<std::size_t>(std::min<std::uint64_t>(size, c.left));
    const bool kept = size == 0 || c.sink->write(data, size);
    c.left -= size;
    c.in.clear();
    if(kept && c.left > 0) return true;
    const auto sink = std::move(c.sink);
    c.born = Now();  // a long file took its time: the answer has its own
    Reply(c, sink->end(kept));
    return true;
}

void WebServer::Parse(Client &c) {
    const auto end = c.in.find("\r\n\r\n");
    if(end == std::string::npos) {
        if(c.in.size() > kMaxHead) Reply(c, {413, ""});
        return;
    }
    WebRequest &r = c.request;
    std::size_t at = c.in.find("\r\n");
    const std::string first = c.in.substr(0, at);
    const auto a = first.find(' '), b = first.rfind(' ');
    if(a == std::string::npos || b == a || first[a + 1] != '/') { Reply(c, {400, ""}); return; }
    r.method = first.substr(0, a);
    r.path   = first.substr(a + 1, b - a - 1);
    while(at < end) {
        const std::size_t from = at + 2;
        at = std::min(c.in.find("\r\n", from), end);
        const std::string line = c.in.substr(from, at - from);
        if(const auto colon = line.find(':'); colon != std::string::npos) r.headers[Lower(line.substr(0, colon))] = Trim(line.substr(colon + 1));
    }
    if(const auto q = r.path.find('?'); q != std::string::npos) {
        for(std::size_t i = q + 1; i < r.path.size();) {
            const std::size_t stop = std::min(r.path.find('&', i), r.path.size()), eq = std::min(r.path.find('=', i), stop);
            r.query[Decode(r.path.substr(i, eq - i))] = eq < stop ? Decode(r.path.substr(eq + 1, stop - eq - 1)) : "";
            i = stop + 1;
        }
        r.path.resize(q);
    }
    if(!r.Header("transfer-encoding").empty()) { Reply(c, {400, ""}); return; }
    r.size = std::strtoull(r.Header("content-length").c_str(), nullptr, 10);
    c.in.erase(0, end + 4);
    c.parsed = true;

    if(r.size > 0) c.sink = site_.receive(r);
    c.left = r.size;
    if(!c.sink && r.size > kMaxBody) { Reply(c, {413, ""}); return; }
    if(Lower(r.Header("expect")) == "100-continue") {
        static constexpr char kGoOn[] = "HTTP/1.1 100 Continue\r\n\r\n";
        send(c.fd, kGoOn, sizeof(kGoOn) - 1, 0);
    }
}

void WebServer::Reply(Client &c, const WebResponse &r) {
    char head[320];
    std::snprintf(head, sizeof(head), "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nConnection: close\r\nCache-Control: %s\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n",
                  r.status, Reason(r.status), r.body.size(), r.keep ? "private, max-age=86400" : "no-store");
    c.out = head;
    if(!r.body.empty()) c.out += "Content-Type: " + r.type + "\r\n";
    for(const auto &h : r.headers) c.out += h + "\r\n";
    c.out += "\r\n";
    if(c.request.method != "HEAD") c.out += r.body;
}

}
