// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — taking an NSZ apart.
//
// An NSZ is an NSP whose contents are stored compressed: each game content is
// a `.ncz`, which is an NCA with its sections replaced by zstd blocks. DBI
// installs those directly; to do anything with them ourselves the first step is
// to turn one back into the NCA it stands for, exactly — which the format makes
// checkable, because the NCA's content id has to equal the start of the file
// name.
//
// The layout, from the format's own implementation (github.com/nicoboss/nsz):
//
//   NCA header            0x4000 bytes, copied out as it is
//   "NCZSECTN"            section table: count, then one record per section
//                         (offset, size, crypto type, key, counter)
//   "NCZBLOCK"            block compression: block size, block count, the
//                         compressed size of each block, then the blocks
//
// A section's data is read as one stream over the decompressed whole, then
// re-encrypted with its own key when the content was stored decrypted (crypto
// types 3 and 4).

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace relay::ncz
{

/// One span of the content that is encrypted with its own key and counter.
struct Section
{
    uint64_t offset = 0;
    uint64_t size   = 0;
    uint64_t crypto = 0;
    unsigned char key[16]     = {};
    unsigned char counter[16] = {};
};

/// The block table, when the content has one.
struct Blocks
{
    uint64_t start            = 0;
    uint64_t decompressedSize = 0;
    uint32_t blockSize        = 0;
    std::vector<uint32_t> sizes;
};

/// Where a `.ncz` keeps its pieces, read from its first kilobytes: enough to
/// start writing the content out without ever seeking backwards.
struct Plan
{
    bool ok         = false;
    bool compressed = true;  ///< false: a plain NCA, written through as it is
    bool blocked    = false;
    std::string error;
    std::vector<unsigned char> header; ///< the 0x4000 NCA header
    std::vector<Section> sections;     ///< ascending and contiguous
    Blocks blocks;
    uint64_t streamAt  = 0; ///< where the compressed body starts
    uint64_t streamEnd = 0; ///< the `.ncz`'s own size
    uint64_t bodySize  = 0; ///< bytes of content past the header
};

/// Asks for a stretch of the `.ncz` where it lives: a file, a range request,
/// or a byte stream that has already arrived.
using ByteSource = std::function<bool(uint64_t at, size_t length,
    std::vector<unsigned char>& out, std::string& error)>;
/// Takes the content as it is written out, in order, never more than `CHUNK`.
using ByteSink = std::function<bool(const unsigned char* data, size_t length,
    std::string& error)>;

struct Streamed
{
    bool ok        = false;
    bool truncated = false; ///< the source ran out before the content did
    std::string error;
    std::string hash;  ///< sha256 of the content written, 64 hex digits
    uint64_t bytes = 0;
};

/// Reads the header, the section table and the block table: a few kilobytes,
/// never the body.
Plan plan(const ByteSource& source, uint64_t size);
Plan plan(const std::vector<unsigned char>& head);

/// Turns a `.ncz` into the content it holds, purely forwards: the source is
/// asked for increasing offsets only, and the sink hears the bytes in order.
Streamed unpack(const Plan& plan, const ByteSource& source, const ByteSink& sink,
    const std::function<void(uint64_t, uint64_t)>& progress = {},
    const std::atomic<bool>* cancel = nullptr);

struct Result
{
    bool ok = false;
    std::string error;
    /// The sha256 of the NCA written: its first 32 hex digits are the name the
    /// file should carry, so a mismatch means the conversion went wrong
    std::string hash;
    uint64_t bytes = 0;
    /// What was read from the content table, for a diagnosis
    std::string note;
};

/// Turns the `.ncz` at `from` into the NCA it holds, at `to`. `progress` hears
/// how many bytes of the result are written.
Result decompress(const std::string& from, const std::string& to,
    const std::function<void(uint64_t, uint64_t)>& progress = {});

/// Checks the cipher and the digest against published vectors — the two
/// pieces whose failure would be silent. `report` says what did not match.
bool selfTest(std::string& report);

/// True when the file starts the way an NCA header does and carries the NCZ
/// section table: cheap enough to ask before doing any work.
bool isCompressed(const std::string& path);

} // namespace relay::ncz
