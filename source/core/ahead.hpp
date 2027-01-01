// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — a package read off a server while it is being used: the next
// stretch arrives while the one in hand is unpacked, so neither waits for the
// other

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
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

    Ahead(std::string url, std::vector<std::string> headers, std::vector<Span> files,
        std::function<void(int seconds)> onWait = {});
    ~Ahead();

    bool read(uint64_t at, std::vector<unsigned char>& out, size_t length);

    /// Why the last read failed
    std::string problem() const;
    /// Seconds spent with nothing to do but wait for the server
    double waited() const { return this->idle; }

  private:
    struct Block
    {
        uint64_t at = 0;
        std::string bytes;
    };

    uint64_t endOf(uint64_t at) const;
    bool start(uint64_t at);
    void halt();
    void run();
    bool take(const char* bytes, size_t size);

    std::string url;
    std::vector<std::string> headers;
    std::vector<Span> files;
    std::function<void(int seconds)> onWait;
    uint64_t total = 0;

    // Shared with the fetching thread, under `lock`
    mutable std::mutex lock;
    std::condition_variable moved;
    std::deque<Block> blocks;
    uint64_t arrived = 0; ///< everything before this is here
    uint64_t end     = 0; ///< where the transfer in hand stops
    uint64_t wanted  = 0; ///< how far the reader is
    bool stop        = false;
    bool failed      = false;
    std::string why;

    std::thread worker;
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
