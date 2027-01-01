// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — HTTP(S) for the sources: libcurl, on the console as on a desk

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace relay::http
{

struct Response
{
    long status = 0;
    std::string body;
    std::string error;
    /// The Content-Type the server sent, e.g. "text/html"
    std::string contentType;
    /// The cookies a sign-in set, as "name=value" each
    std::vector<std::string> setCookies;
    /// The address the answer came from, after any redirect: a login link that
    /// sends you to a listing makes this the page's real place, which is what
    /// its relative links are relative to
    std::string url;

    bool ok() const { return this->error.empty() && this->status >= 200 && this->status < 400; }
};

/// One request, done on the calling thread: call it from a worker, not from a
/// frame (the app is drawn on one thread).
Response get(const std::string& url, long timeoutSeconds = 25);
/// A request with extra headers, for a server that wants a token in them.
Response get(const std::string& url, const std::vector<std::string>& headers, long timeoutSeconds);
/// The same, under a name of the caller's choosing: a backend that only
/// answers the installer it was written for is asked as that installer.
Response get(const std::string& url, const std::vector<std::string>& headers, long timeoutSeconds,
    const std::string& userAgent);

struct Download
{
    std::string error;
    long status        = 0;
    uint64_t bytes     = 0;
    bool cancelled     = false;
    double handshake   = 0; ///< seconds spent connecting and negotiating TLS
    /// A file arrived whole: a redirect we would not follow and an empty 200
    /// both leave nothing on the card, and both used to read as success
    bool ok() const
    {
        return this->error.empty() && this->status >= 200 && this->status < 300 && this->bytes > 0;
    }
};

/// Everything the progress of a download needs to say what it is doing.
struct Progress
{
    uint64_t done  = 0;
    uint64_t total = 0; ///< 0 when the server does not say
    double rate    = 0; ///< bytes a second
};

/// Fetches `url` into the file at `path` (made when it is missing), saying
/// how far it is now and then. Cancelled when `cancel` turns true.
Download download(const std::string& url, const std::string& path,
    const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel = nullptr,
    const std::vector<std::string>& headers = {}, int hops = 0, uint64_t resume = 0);

/// A stretch of a file, both ends included
struct Slice
{
    uint64_t from = 0;
    uint64_t to   = 0;
};

/// Takes a stretch of bytes as it arrives, in order. False stops the transfer.
using ByteConsumer = std::function<bool(uint64_t at, const unsigned char* bytes, size_t size)>;

/// Fetches `slice` of `url` over several connections at once, handing the
/// bytes to `consume` strictly in order: the connections run ahead by a
/// bounded window and no further, so a decompressor or a card write that
/// cannot keep up simply slows the download instead of eating memory.
Download downloadStream(const std::string& url, const Slice& slice, const ByteConsumer& consume,
    const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel = nullptr,
    const std::vector<std::string>& headers = {}, int connections = 4,
    uint64_t each = 4ull * 1024 * 1024, int window = 0);

/// The same file over several connections at once, each taking a slice and
/// writing it where it belongs. One stream is loss-limited, and four streams
/// of one path each lose a little instead of the whole transfer. `expected` is
/// the size the catalogue gave; the slices are cut to the size the server
/// reports, and when the server will not do ranges at all the answer is false
/// with nothing written, so the caller can fall back to one connection.
Download downloadInPieces(const std::string& url, const std::string& path, uint64_t expected,
    const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel = nullptr,
    const std::vector<std::string>& headers = {}, int connections = 4, uint64_t resume = 0);

/// The bytes of `url` without a request of its own, for a picture held in a
/// string (a title's icon that a catalog carried inline).
bool decodeDataUrl(const std::string& url, std::string& bytes);

/// "b.nsp" against "https://host/dir/" makes "https://host/dir/b.nsp"; an
/// absolute link is kept as it is.
std::string resolve(const std::string& base, const std::string& link);

/// The host of a URL ("192.168.0.8:8080"), "" when it has none.
std::string host(const std::string& url);

/// A byte range of a remote file, without downloading the rest: a package's
/// index lives at the start, and its contents are megabytes further on.
bool fetchRange(const std::string& url, uint64_t offset, uint64_t length,
    const std::vector<std::string>& headers, std::string& out, std::string* error = nullptr,
    long* status = nullptr, int hops = 0);

/// The same range handed over as it arrives, for as long as `take` answers
/// true. It may hold the transfer up by not answering. False with `error` when
/// the range did not arrive whole; what did arrive was handed over.
bool streamRange(const std::string& url, uint64_t offset, uint64_t length, const std::vector<std::string>& headers,
    const std::function<bool(const char* bytes, size_t size)>& take, std::string& error);

/// A form POST (application/x-www-form-urlencoded) on the shared cookie jar:
/// a site that signs you in with a plain form needs nothing more.
Response postForm(const std::string& url, const std::string& body, const std::vector<std::string>& headers = {},
    long timeoutSeconds = 30);

/// The cookies the jar holds for `host`, as "name=value; name=value" — what a
/// sign-in leaves behind, to be kept for the next start.
std::string cookiesFor(const std::string& host);

/// The version of libcurl in use, for the about tab.
std::string version();

/// What the console says about its own connection, in a line: "connected",
/// "connecting", or "no internet connection" — the first thing to check when
/// a name will not resolve.
std::string connectivity();

/// What the console is connected to, in a line: the network name and how
/// strong the signal is. A download that crawls on 2.4 GHz looks exactly like
/// a slow server until this says which network it is on.
std::string link();

/// True when the console is on a cable rather than the radio: a wire carries
/// ten times what 2.4 GHz does, and the downloader sizes itself to the pipe.
bool wired();

/// True for the errors that mean "the name did not resolve, or the console
/// has no connection", where trying once more after a moment often works.
bool resolveFailed(const std::string& error);

} // namespace relay::http
