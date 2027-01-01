// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — a package read off a server while it is being used

#include "core/ahead.hpp"

#include "core/http.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::http
{

namespace
{

constexpr uint64_t LEAST  = 256ull * 1024;
constexpr uint64_t ROOM   = 48ull * 1024 * 1024; ///< how far the transfer may run ahead
constexpr uint64_t BEHIND = 8ull * 1024 * 1024;  ///< kept for a reader that looks back at a header
constexpr size_t BLOCK    = 1024 * 1024;

} // namespace

Ahead::Ahead(std::string url, std::vector<std::string> headers, std::vector<Span> files,
    std::function<void(int)> onWait)
    : url(std::move(url)), headers(std::move(headers)), files(std::move(files)), onWait(std::move(onWait))
{
    for (const Span& file : this->files)
        this->total = std::max(this->total, file.at + file.size);
}

Ahead::~Ahead()
{
    this->halt();
}

std::string Ahead::problem() const
{
    std::lock_guard<std::mutex> guard(this->lock);
    return this->why;
}

uint64_t Ahead::endOf(uint64_t at) const
{
    for (const Span& file : this->files)
        if (at >= file.at && at < file.at + file.size)
            return file.at + file.size;
    return at;
}

void Ahead::halt()
{
    {
        std::lock_guard<std::mutex> guard(this->lock);
        this->stop = true;
    }
    this->moved.notify_all();
    if (this->worker.joinable())
        this->worker.join();
}

bool Ahead::start(uint64_t at)
{
    this->halt();
    this->blocks.clear();
    this->stop    = false;
    this->failed  = false;
    this->arrived = at;
    this->wanted  = at;
    if (at >= this->total)
    {
        this->why = "the package ended early";
        return false;
    }
    this->end    = std::min(this->total, std::max(this->endOf(at), at + LEAST));
    this->worker = std::thread([this]() { this->run(); });
    return true;
}

bool Ahead::take(const char* bytes, size_t size)
{
    std::unique_lock<std::mutex> guard(this->lock);
    while (size > 0)
    {
        // The transfer waits for the reader by not taking more: the server
        // slows down with it, and the connection stays open
        this->moved.wait(guard, [this]() { return this->stop || this->arrived < this->wanted + ROOM; });
        if (this->stop)
            return false;
        if (this->blocks.empty() || this->blocks.back().bytes.size() >= BLOCK)
        {
            this->blocks.push_back({ this->arrived, {} });
            this->blocks.back().bytes.reserve(BLOCK);
        }
        std::string& last = this->blocks.back().bytes;
        const size_t part = std::min(size, BLOCK - last.size());
        last.append(bytes, part);
        this->arrived += part;
        bytes += part;
        size -= part;
        this->moved.notify_all();
    }
    return true;
}

void Ahead::run()
{
    OnCore apart(2);

    // One transfer to the end of the file, taken up again where it broke.
    // Giving up costs everything unpacked so far, so a server that falters is
    // waited for, and every stretch that arrives starts the patience over
    int attempt = 0;
    while (true)
    {
        uint64_t from = 0, until = 0;
        {
            std::lock_guard<std::mutex> guard(this->lock);
            from  = this->arrived;
            until = this->end;
            if (this->stop || from >= until)
                return;
        }

        std::string error;
        streamRange(this->url, from, until - from, this->headers,
            [this](const char* bytes, size_t size) { return this->take(bytes, size); }, error);

        std::unique_lock<std::mutex> guard(this->lock);
        if (this->stop || this->arrived >= until)
            return;
        attempt   = this->arrived > from ? 1 : attempt + 1;
        this->why = error.empty() ? "the server sent less than it was asked for" : error;
        if (attempt > 6)
        {
            this->failed = true;
            this->moved.notify_all();
            return;
        }
        const int pause = this->why.find("429") != std::string::npos ? 15 * attempt : 1 << (attempt - 1);
        for (int left = pause; left > 0 && !this->stop; left--)
        {
            guard.unlock();
            if (this->onWait)
                this->onWait(left);
            guard.lock();
            this->moved.wait_for(guard, std::chrono::seconds(1), [this]() { return this->stop; });
        }
        guard.unlock();
        if (this->onWait)
            this->onWait(0);
    }
}

bool Ahead::read(uint64_t at, std::vector<unsigned char>& out, size_t length)
{
    out.clear();
    out.reserve(length);
    while (out.size() < length)
    {
        const uint64_t from = at + out.size();
        std::unique_lock<std::mutex> guard(this->lock);
        const uint64_t first = this->blocks.empty() ? this->arrived : this->blocks.front().at;
        if (!this->worker.joinable() || from < first || from >= this->end)
        {
            guard.unlock();
            if (!this->start(from))
                return false;
            continue;
        }

        this->wanted = from;
        this->moved.notify_all();
        if (this->arrived <= from)
        {
            const auto began = std::chrono::steady_clock::now();
            this->moved.wait(guard, [this, from]() { return this->failed || this->arrived > from; });
            this->idle += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            if (this->arrived <= from)
                return false;
        }

        while (this->blocks.size() > 1 && this->blocks[1].at + BEHIND < from)
            this->blocks.pop_front();
        for (const Block& block : this->blocks)
        {
            const uint64_t next = at + out.size();
            if (out.size() == length || next < block.at || next >= block.at + block.bytes.size())
                continue;
            const size_t inside = static_cast<size_t>(next - block.at);
            const size_t part   = std::min(length - out.size(), block.bytes.size() - inside);
            const auto* bytes   = reinterpret_cast<const unsigned char*>(block.bytes.data()) + inside;
            out.insert(out.end(), bytes, bytes + part);
        }
    }
    return true;
}

OnCore::OnCore(int wanted)
{
#ifdef __SWITCH__
    s32 before = 0;
    u64 cores  = 0;
    if (R_SUCCEEDED(svcGetThreadCoreMask(&before, &cores, CUR_THREAD_HANDLE)) &&
        R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, wanted, 1u << wanted)))
    {
        this->core = before;
        this->mask = cores;
    }
#else
    (void)wanted;
#endif
}

OnCore::~OnCore()
{
#ifdef __SWITCH__
    if (this->mask != 0)
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, this->core, static_cast<u32>(this->mask));
#endif
}

} // namespace relay::http
