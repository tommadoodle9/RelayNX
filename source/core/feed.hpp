// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the bridge between a download that pushes and a decompressor
// that pulls.
//
// http::downloadStream hands bytes over as they arrive, strictly in order,
// from several connections at once, on the calling thread. ncz::unpack asks
// for offsets in turn, through a ByteSource. Feed stands between them: the
// download pushes into a bounded window, the content reader pulls out of it,
// and neither side runs more than `window` bytes ahead of the other. A 20 GB
// content therefore goes from the wire through zstd into the console with no
// file in between and no memory to speak of.
//
//   relay::feed::Feed feed;
//
//   // a worker of its own: downloadStream blocks while the window is full
//   std::thread producer([&] {
//       relay::http::Download got = relay::http::downloadStream(url, { 0, UINT64_MAX },
//           [&feed](uint64_t at, const unsigned char* bytes, size_t size) { return feed.push(at, bytes, size); },
//           {}, nullptr, {}, 4);
//       if (got.ok()) feed.done(); else feed.fail(got.error);
//   });
//
//   // the content reader, on this thread
//   relay::ncz::Streamed done = relay::ncz::unpack(plan, [&feed](uint64_t at, size_t length,
//       std::vector<unsigned char>& out, std::string& error) { return feed.pull(at, length, out, error); }, sink);
//   producer.join();
//
// The window is a bound on what is held, not on what may be asked for: a pull
// longer than the window is served in pieces as the producer fills them, and a
// push larger than the window goes through when nothing is held, so a small
// window cannot deadlock a download whose pieces are bigger than it. The first
// `min(window, 8 MiB)` bytes are kept past the window so a reader may go back
// over the opening table — ncz::plan asks for offset 0 twice — without the
// download being restarted. A pull that starts beyond what is held skips the
// bytes in between: they are never needed again by a forwards reader. A push
// at the wrong offset means the stream restarted, and is refused.
//
// The producer waits on the window without spinning, the reader waits on the
// bytes the same way, and either wait ends when the other side finishes, fails
// or gives up, so no state of two threads can leave both of them asleep.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace relay::feed
{

class Feed
{
    public:
    /// `window`: bytes of download held for the reader before the producer
    /// waits. 8 MiB is several seconds of a console's download at full speed.
    explicit Feed(uint64_t window = 8 * 1024 * 1024);

    /// Producer side, called by downloadStream's consumer on its thread, in
    /// order. Blocks while the window is full and the reader is behind. False
    /// means stop: the reader gave up, or the stream restarted under us.
    bool push(uint64_t at, const unsigned char* bytes, size_t size);

    /// Producer side: every byte has been pushed. The reader drains what is
    /// held, then reads a clean end.
    void done();

    /// Producer side: no more bytes will come, and what is held is suspect.
    /// The reader is woken and its next pull fails with `why`.
    void fail(const std::string& why);

    /// Reader side: the content gave up. A producer blocked in push returns
    /// false at once.
    void cancel();

    /// True once the reader has given up. The producer may poll it, though a
    /// push already returns false.
    bool stopped() const;

    /// Reader side, matching ncz::ByteSource. Serves `length` bytes from `at`,
    /// waiting for the producer as it goes, so a range longer than the window
    /// arrives in pieces. False with an empty `error` is the clean end of the
    /// stream; false with a reason is a failure.
    bool pull(uint64_t at, size_t length, std::vector<unsigned char>& out, std::string& error);

    private:
    struct Segment
    {
        uint64_t at = 0;
        std::vector<unsigned char> bytes;
        size_t used = 0;
    };

    /// Offset of the first byte still held for the reader
    uint64_t front() const;
    /// Bytes held from `at` on, 0 when `at` is not the start of what is held
    uint64_t available(uint64_t at) const;
    /// Lets go of everything held below `at`
    void dropBefore(uint64_t at);

    const uint64_t window_;
    const uint64_t keep_;

    mutable std::mutex lock_;
    std::condition_variable ready_;
    std::deque<Segment> held_;
    uint64_t heldBytes_ = 0; ///< sum of what is left in `held_`
    uint64_t next_      = 0; ///< the offset the producer will push next
    bool began_         = false;
    bool closed_        = false; ///< done, failed, or given up: nothing more arrives
    bool broken_        = false; ///< closed because something went wrong
    std::string why_;
    std::vector<unsigned char> head_; ///< the opening bytes, for a reader that goes back
    std::atomic<bool> stop_{ false };
};

} // namespace relay::feed
