#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <app/Problem.hpp>

namespace pinx::net {

using app::Problem;

struct HttpResponse {
    bool        success     = false;
    long        status_code = 0;
    std::string body;
    std::string error;   // human-readable failure reason when !success
    std::string effective_url;  // final address after redirects
    bool        no_host = false;  // the name was not found: no internet or a wrong address
    bool        bad_tls = false;  // no secure connection, or not to who it should be
    std::string etag, last_modified;  // to ask later whether it changed; the answer may be a 304
};

// How much is taken from a plain HTTP connection at a time. The emulator returns nothing
// when asked for much; the console is faster with it.
void SetLargeReads(bool on);

// How many connections a large file may use at once, and how much each brings at a time.
// Asked for once, before the threads; until then, one.
void SetConnections(int most, std::size_t piece);
// The choice of the user, at any time: off, each file comes on a single one.
void SetSeveralConnections(bool on);

// User and password of a store.
struct Login {
    std::string url, username, password;
};

// The logins every request looks up. Each is only
// sent to the scheme, host and port of its address, also after a redirect.
void SetLogins(std::vector<Login> logins);

struct HttpOptions {
    // TLS verification is off by default: the console clock is often wrong
    // and there is no system CA store. Enable to use romfs:/certs/cacert.pem.
    bool verify_tls = false;

    long timeout_ms         = 30000;
    long connect_timeout_ms = 15000;
    long stall_timeout_s    = 0;       // Get(): gives up after this long without data; 0 = off
    std::size_t body_limit  = 0;       // Get(): maximum unpacked bytes; 0 = no limit

    std::vector<std::string> extra_headers;  // e.g. "Accept: application/json"
    std::optional<std::vector<Login>> logins;  // in the place of the ones of SetLogins()

    std::function<bool()> cancel;  // return true to abort the transfer
    std::function<void(std::uint64_t got, std::uint64_t total)> progress;  // Get(): as sent; total 0 = not known
};

// Whether another try may solve it: a network that dropped, a server that is busy.
bool MayPass(Problem why, long status_code);

// Blocking HTTP(S) GET that accumulates the response body in memory.
// Follows redirects. The body of an error is kept: the store may say why in it.
HttpResponse Get(const std::string &url, const HttpOptions &opts = {});

struct DownloadProgress {
    std::uint64_t downloaded = 0;
    std::uint64_t total      = 0;  // 0 when the server does not report a length
};

struct DownloadResult {
    bool          success     = false;
    long          status_code = 0;
    std::uint64_t bytes       = 0;
    std::string   error;
    Problem       problem     = Problem::None;
    bool          bad_tls     = false;
};

// Streams an HTTP(S) GET to |dest_path|. If the file already exists with bytes,
// the transfer resumes from its end via a Range request (append mode), or starts
// over when the server cannot do that. Reports
// progress and honors cancellation (return true from |on_cancel| to abort).
// Meant to run on a worker thread — it blocks for the whole transfer.
DownloadResult Download(const std::string &url,
                        const std::string &dest_path,
                        const HttpOptions &opts,
                        std::function<void(const DownloadProgress &)> on_progress = {},
                        std::function<bool()> on_cancel = {});

struct StreamResult {
    bool          success      = false;
    long          status_code  = 0;
    std::uint64_t bytes        = 0;
    std::string   error;
    Problem       problem      = Problem::None;
    std::uint64_t whole        = 0;  // size of the file, when a part of it was asked for
};

// Issues a Range GET for bytes [offset, offset+size) and calls |write_fn| with
// each received chunk. If size==0 fetches the full resource (no Range header).
// Returns false from write_fn to abort early. Blocks for the whole transfer.
StreamResult HttpStreamRange(
    const std::string &url,
    std::uint64_t offset,
    std::uint64_t size,
    std::function<bool(const void *, std::size_t)> write_fn,
    const HttpOptions &opts = {},
    std::function<void(std::uint64_t, std::uint64_t)> on_progress = {});

// The same, on several connections when that is faster: one is timed first, and then all of
// them. |write_fn| still gets everything in order and on this thread, so whoever stops
// halfway goes on from what it got. A server that refuses some of them is left with fewer,
// down to one, for some weeks.
// size==0: to the end, also from a server that only sends the whole file, if from its start.
// |on_progress| counts what arrived, which may be ahead of what was handed over.
StreamResult HttpStreamParts(
    const std::string &url,
    std::uint64_t offset,
    std::uint64_t size,
    std::function<bool(const void *, std::size_t)> write_fn,
    const HttpOptions &opts = {},
    std::function<void(std::uint64_t, std::uint64_t)> on_progress = {});

}
