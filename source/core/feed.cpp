// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the window between a pushed download and a pulled decompressor.
// See feed.hpp for what the two sides promise each other.

#include "core/feed.hpp"

#include <algorithm>
#include <cstring>

namespace relay::feed
{

namespace
{

uint64_t kept(uint64_t window)
{
    return std::min<uint64_t>(window, 8ull * 1024 * 1024);
}

} // namespace

Feed::Feed(uint64_t window)
    : window_(window > 0 ? window : 1)
    , keep_(kept(window))
{
}

uint64_t Feed::front() const
{
    if (this->held_.empty())
        return this->next_;
    return this->held_.front().at + this->held_.front().used;
}

uint64_t Feed::available(uint64_t at) const
{
    if (this->held_.empty())
        return 0;
    const uint64_t from = this->front();
    const uint64_t end  = from + this->heldBytes_;
    if (at < from || at >= end)
        return 0;
    return end - at;
}

/// Forgets what is held below `at`: a reader that asks for a later offset
/// will never want it, and the producer needs the room back
void Feed::dropBefore(uint64_t at)
{
    while (!this->held_.empty() && this->front() < at)
    {
        Segment& segment   = this->held_.front();
        const uint64_t from = segment.at + segment.used;
        const size_t take =
            static_cast<size_t>(std::min<uint64_t>(segment.bytes.size() - segment.used, at - from));
        segment.used += take;
        this->heldBytes_ -= take;
        if (segment.used == segment.bytes.size())
            this->held_.pop_front();
        else
            break; // the front segment now starts at `at`
    }
}

bool Feed::push(uint64_t at, const unsigned char* bytes, size_t size)
{
    if (this->stop_.load())
        return false;
    if (size == 0)
        return true;

    std::unique_lock<std::mutex> guard(this->lock_);

    // Room in the window, or the feed is over, or nothing is held at all: a
    // piece bigger than the window must still get in, or a reader that waits
    // for it and a producer that waits for room would wait for each other.
    this->ready_.wait(guard, [&]()
        {
            return this->stop_.load() || this->closed_ || this->heldBytes_ == 0 ||
                   this->heldBytes_ + size <= this->window_;
        });
    if (this->stop_.load() || this->closed_)
        return false;

    if (!this->began_)
    {
        this->began_ = true;
        this->next_  = at;
    }
    if (at != this->next_)
    {
        // The stream restarted, or a piece went missing: what is held belongs
        // to a different file now, and no reader can be served from it
        this->broken_    = true;
        this->closed_    = true;
        this->why_       = "the bytes arrived out of order: expected " + std::to_string(this->next_) + ", got " +
                     std::to_string(at);
        this->held_.clear();
        this->heldBytes_ = 0;
        this->head_.clear();
        this->ready_.notify_all();
        return false;
    }

    if (at == this->head_.size() && this->head_.size() < this->keep_)
    {
        const size_t take = static_cast<size_t>(std::min<uint64_t>(this->keep_ - this->head_.size(), size));
        this->head_.insert(this->head_.end(), bytes, bytes + take);
    }

    Segment segment;
    segment.at = at;
    segment.bytes.assign(bytes, bytes + size);
    this->held_.push_back(std::move(segment));
    this->heldBytes_ += size;
    this->next_ = at + size;
    this->ready_.notify_all();
    return true;
}

void Feed::done()
{
    std::lock_guard<std::mutex> guard(this->lock_);
    this->closed_ = true;
    this->ready_.notify_all();
}

void Feed::fail(const std::string& why)
{
    std::lock_guard<std::mutex> guard(this->lock_);
    this->broken_ = true;
    this->closed_ = true;
    this->why_    = why;
    this->held_.clear();
    this->heldBytes_ = 0;
    this->head_.clear();
    this->ready_.notify_all();
}

void Feed::cancel()
{
    std::lock_guard<std::mutex> guard(this->lock_);
    this->stop_.store(true);
    this->closed_ = true;
    if (this->why_.empty())
        this->why_ = "the content gave up on the stream";
    this->held_.clear();
    this->heldBytes_ = 0;
    this->head_.clear();
    this->ready_.notify_all();
}

bool Feed::stopped() const
{
    return this->stop_.load();
}

bool Feed::pull(uint64_t at, size_t length, std::vector<unsigned char>& out, std::string& error)
{
    std::unique_lock<std::mutex> guard(this->lock_);
    out.clear();
    error.clear();
    if (length == 0)
        return true;

    const uint64_t end = at + static_cast<uint64_t>(length);
    if (end < at)
    {
        this->stop_.store(true);
        error = "the range asked for runs past the end of a 64-bit offset";
        this->ready_.notify_all();
        return false;
    }

    out.resize(length);
    size_t got = 0;

    while (got < length)
    {
        if (this->broken_)
        {
            error = this->why_.empty() ? "the stream failed" : this->why_;
            out.clear();
            return false;
        }
        if (this->stop_.load())
        {
            error = this->why_.empty() ? "the stream was cancelled" : this->why_;
            out.clear();
            return false;
        }

        const uint64_t cursor = at + got;

        // A reader may go back over the opening table: it is kept whole
        if (cursor < this->front())
        {
            if (cursor >= this->head_.size())
            {
                this->stop_.store(true);
                error = "the stream has already passed " + std::to_string(cursor) + " and only its first " +
                        std::to_string(this->head_.size()) + " bytes are kept";
                out.clear();
                this->ready_.notify_all();
                return false;
            }
            const size_t take =
                static_cast<size_t>(std::min<uint64_t>(this->head_.size() - cursor, length - got));
            std::memcpy(out.data() + got, this->head_.data() + cursor, take);
            got += take;
            continue;
        }

        const uint64_t have = this->available(cursor);
        if (have == 0)
        {
            if (this->closed_)
            {
                // Everything that will ever arrive has: what was already
                // gathered is a short read, as a file at its end gives, and
                // the pull after that is the clean end, told apart by an
                // empty reason so a reader can stop without guessing
                if (got > 0)
                {
                    out.resize(got);
                    return true;
                }
                out.clear();
                return false;
            }
            if (!this->held_.empty())
            {
                // Asked for past what is held: a forwards reader will not want
                // the backlog, and dropping it frees the producer to run on
                this->dropBefore(cursor);
                this->ready_.notify_all();
            }
            this->ready_.wait(guard, [&]()
                {
                    return this->closed_ || this->stop_.load() || this->broken_ || this->available(cursor) > 0;
                });
            continue;
        }

        if (cursor > this->front())
        {
            // A reader that skipped ahead inside the window: the bytes it
            // passed are not served, they are let go
            this->dropBefore(cursor);
            this->ready_.notify_all();
        }

        size_t want = static_cast<size_t>(std::min<uint64_t>(have, length - got));
        while (want > 0)
        {
            Segment& segment = this->held_.front();
            const size_t take = std::min(want, segment.bytes.size() - segment.used);
            std::memcpy(out.data() + got, segment.bytes.data() + segment.used, take);
            segment.used += take;
            got += take;
            want -= take;
            this->heldBytes_ -= take;
            if (segment.used == segment.bytes.size())
                this->held_.pop_front();
        }
        this->ready_.notify_all();
    }
    return true;
}

} // namespace relay::feed
