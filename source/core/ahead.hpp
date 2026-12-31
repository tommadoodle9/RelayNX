// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — a package read off a server while it is being used: the next
// stretch arrives while the one in hand is unpacked, so neither waits for the
// other

#pragma once

#include <atomic>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace relay::http
{

class Ahead
{
  public:
    /// One file inside the package: nothing past its end is fetched early
    struct Span
    {
        uint64_t at   = 0;
        uint64_t size = 0;
    };

    Ahead(std::string url, std::vector<std::string> headers, std::vector<Span> files);
    ~Ahead();

    bool read(uint64_t at, std::vector<unsigned char>& out, size_t length);

    /// Why the last read failed
    const std::string& problem() const { return this->why; }
    /// Seconds spent with nothing to do but wait for the server
    double waited() const { return this->idle; }

  private:
    struct Chunk
    {
        uint64_t at = 0;
        bool ok     = false;
        std::string bytes;
        std::string error;
    };

    Chunk fetch(uint64_t at) const;
    uint64_t endOf(uint64_t at) const;
    bool advance(uint64_t at);

    std::string url;
    std::vector<std::string> headers;
    std::vector<Span> files;
    uint64_t total = 0;
    Chunk now;
    std::future<Chunk> next;
    std::atomic<bool> stop { false };
    std::string why;
    double idle = 0.0;
};

/// Runs the calling thread on a core of its own while it lasts. The console
/// starts every thread on the interface's core, where they take turns.
class OnCore
{
  public:
    explicit OnCore(int core);
    ~OnCore();

  private:
    int core      = -1;
    uint64_t mask = 0;
};

} // namespace relay::http
