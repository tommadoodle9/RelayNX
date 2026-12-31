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

// Long stretches: a busy site answers a request per mouthful with a 429
constexpr uint64_t STRETCH = 32ull * 1024 * 1024;
constexpr uint64_t LEAST   = 256ull * 1024;

} // namespace

Ahead::Ahead(std::string url, std::vector<std::string> headers, std::vector<Span> files)
    : url(std::move(url)), headers(std::move(headers)), files(std::move(files))
{
    for (const Span& file : this->files)
        this->total = std::max(this->total, file.at + file.size);
}

Ahead::~Ahead()
{
    this->stop = true;
    if (this->next.valid())
        this->next.wait();
}

uint64_t Ahead::endOf(uint64_t at) const
{
    for (const Span& file : this->files)
        if (at >= file.at && at < file.at + file.size)
            return file.at + file.size;
    return at;
}

Ahead::Chunk Ahead::fetch(uint64_t at) const
{
    Chunk chunk;
    chunk.at = at;
    if (at >= this->total)
    {
        chunk.error = "the package ended early";
        return chunk;
    }
    const uint64_t rest = std::min(this->total - at, std::max(this->endOf(at) - at, LEAST));
    const uint64_t want = std::min(rest, STRETCH);

    // Giving up costs everything unpacked of this content so far, so a server
    // that falters is waited for
    for (int attempt = 0; attempt < 6 && !this->stop; attempt++)
    {
        for (int second = 0; attempt > 0 && second < (1 << attempt) && !this->stop; second++)
            std::this_thread::sleep_for(std::chrono::seconds(1));
        if (fetchRange(this->url, at, want, this->headers, chunk.bytes, &chunk.error) && chunk.bytes.size() == want)
        {
            chunk.ok = true;
            break;
        }
        if (chunk.error.empty())
            chunk.error = "the server sent less than it was asked for";
    }
    return chunk;
}

bool Ahead::advance(uint64_t at)
{
    const auto began = std::chrono::steady_clock::now();
    bool found       = false;
    if (this->next.valid())
    {
        this->now = this->next.get();
        found     = this->now.ok && this->now.at == at;
    }
    if (!found)
        this->now = this->fetch(at);
    this->idle += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    if (!this->now.ok)
    {
        this->why = this->now.error;
        return false;
    }

    const uint64_t after = this->now.at + this->now.bytes.size();
    if (after < this->endOf(at))
        this->next = std::async(std::launch::async, [this, after]()
            {
            OnCore apart(2);
            return this->fetch(after); });
    return true;
}

bool Ahead::read(uint64_t at, std::vector<unsigned char>& out, size_t length)
{
    out.clear();
    out.reserve(length);
    while (out.size() < length)
    {
        const uint64_t from = at + out.size();
        const uint64_t held = this->now.at + this->now.bytes.size();
        if (!this->now.ok || from < this->now.at || from >= held)
        {
            if (!this->advance(from))
                return false;
            continue;
        }
        const size_t inside = static_cast<size_t>(from - this->now.at);
        const size_t take   = std::min(length - out.size(), this->now.bytes.size() - inside);
        const auto* bytes   = reinterpret_cast<const unsigned char*>(this->now.bytes.data()) + inside;
        out.insert(out.end(), bytes, bytes + take);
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
