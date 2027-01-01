// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — taking an NSZ apart

#include "core/ncz.hpp"

#include "core/config.hpp"
#include "core/files.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <zstd.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::ncz
{

namespace
{

// SHA-256, for the check the format offers: the NCA's digest has to match the
// name the file carries. Checked against openssl, in ncz.test below.
class Sha256
{
  public:
    Sha256() { this->reset(); }

    void reset()
    {
        static const uint32_t start[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        std::memcpy(this->state, start, sizeof(this->state));
        this->length = 0;
        this->filled = 0;
    }

    void update(const void* data, size_t size)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        this->length += size;

        while (size > 0)
        {
            const size_t take = std::min(size, static_cast<size_t>(64 - this->filled));
            std::memcpy(this->block + this->filled, bytes, take);
            this->filled += take;
            bytes += take;
            size -= take;

            if (this->filled == 64)
            {
                this->compress(this->block);
                this->filled = 0;
            }
        }
    }

    void finish(unsigned char out[32])
    {
        const uint64_t bits = this->length * 8;

        unsigned char padding[72] = { 0x80 };
        size_t padLength          = (this->filled < 56) ? (56 - this->filled) : (120 - this->filled);
        for (int i = 0; i < 8; i++)
            padding[padLength + i] = static_cast<unsigned char>((bits >> ((7 - i) * 8)) & 0xFF);
        this->update(padding, padLength + 8);

        for (int i = 0; i < 8; i++)
        {
            out[i * 4]     = static_cast<unsigned char>(this->state[i] >> 24);
            out[i * 4 + 1] = static_cast<unsigned char>(this->state[i] >> 16);
            out[i * 4 + 2] = static_cast<unsigned char>(this->state[i] >> 8);
            out[i * 4 + 3] = static_cast<unsigned char>(this->state[i]);
        }
    }

  private:
    static uint32_t rotate(uint32_t value, int bits) { return (value >> bits) | (value << (32 - bits)); }

    void compress(const unsigned char* data)
    {
        static const uint32_t K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
        };

        uint32_t word[64];
        for (int i = 0; i < 16; i++)
            word[i] = (static_cast<uint32_t>(data[i * 4]) << 24) | (static_cast<uint32_t>(data[i * 4 + 1]) << 16) |
                      (static_cast<uint32_t>(data[i * 4 + 2]) << 8) | static_cast<uint32_t>(data[i * 4 + 3]);
        for (int i = 16; i < 64; i++)
        {
            const uint32_t s0 = rotate(word[i - 15], 7) ^ rotate(word[i - 15], 18) ^ (word[i - 15] >> 3);
            const uint32_t s1 = rotate(word[i - 2], 17) ^ rotate(word[i - 2], 19) ^ (word[i - 2] >> 10);
            word[i]           = word[i - 16] + s0 + word[i - 7] + s1;
        }

        uint32_t a = this->state[0], b = this->state[1], c = this->state[2], d = this->state[3];
        uint32_t e = this->state[4], f = this->state[5], g = this->state[6], h = this->state[7];

        for (int i = 0; i < 64; i++)
        {
            const uint32_t s1    = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
            const uint32_t choice = (e & f) ^ (~e & g);
            const uint32_t temp1 = h + s1 + choice + K[i] + word[i];
            const uint32_t s0    = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
            const uint32_t major = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = s0 + major;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        this->state[0] += a;
        this->state[1] += b;
        this->state[2] += c;
        this->state[3] += d;
        this->state[4] += e;
        this->state[5] += f;
        this->state[6] += g;
        this->state[7] += h;
    }

    uint32_t state[8] = {};
    uint64_t length   = 0;
    size_t filled     = 0;
    unsigned char block[64] = {};
};

// AES-128, encrypting only — a content stored decrypted is put back into its
// AES-CTR encryption, and CTR needs nothing but the block cipher. Checked
// against the standard's own vector and against openssl's cipher, in
// ncz.test below.
const unsigned char SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82,
    0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26,
    0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96,
    0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
    0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb,
    0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f,
    0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff,
    0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32,
    0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
    0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6,
    0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
    0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e,
    0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf, 0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f,
    0xb0, 0x54, 0xbb, 0x16,
};

const unsigned char RCON[11] = { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36 };

unsigned char xtime(unsigned char value)
{
    return static_cast<unsigned char>((value << 1) ^ ((value & 0x80) ? 0x1B : 0x00));
}

void expandKey(const unsigned char key[16], unsigned char roundKeys[176])
{
    std::memcpy(roundKeys, key, 16);
    for (int i = 16; i < 176; i += 4)
    {
        unsigned char word[4] = { roundKeys[i - 4], roundKeys[i - 3], roundKeys[i - 2], roundKeys[i - 1] };
        if (i % 16 == 0)
        {
            const unsigned char first = word[0];
            word[0]                   = SBOX[word[1]] ^ RCON[i / 16];
            word[1]                   = SBOX[word[2]];
            word[2]                   = SBOX[word[3]];
            word[3]                   = SBOX[first];
        }
        for (int j = 0; j < 4; j++)
            roundKeys[i + j] = roundKeys[i - 16 + j] ^ word[j];
    }
}

void encryptBlock(const unsigned char roundKeys[176], const unsigned char in[16], unsigned char out[16])
{
    unsigned char state[16];
    for (int i = 0; i < 16; i++)
        state[i] = in[i] ^ roundKeys[i];

    for (int round = 1; round <= 10; round++)
    {
        // SubBytes and ShiftRows, by column
        unsigned char shifted[16];
        for (int column = 0; column < 4; column++)
            for (int row = 0; row < 4; row++)
                shifted[column * 4 + row] = SBOX[state[((column + row) % 4) * 4 + row]];

        if (round != 10)
        {
            for (int column = 0; column < 4; column++)
            {
                unsigned char* c = shifted + column * 4;
                const unsigned char all = c[0] ^ c[1] ^ c[2] ^ c[3];
                const unsigned char a0  = c[0];
                c[0] = c[0] ^ all ^ xtime(c[0] ^ c[1]);
                c[1] = c[1] ^ all ^ xtime(c[1] ^ c[2]);
                c[2] = c[2] ^ all ^ xtime(c[2] ^ c[3]);
                c[3] = c[3] ^ all ^ xtime(c[3] ^ a0);
            }
        }

        for (int i = 0; i < 16; i++)
            state[i] = shifted[i] ^ roundKeys[round * 16 + i];
    }
    std::memcpy(out, state, 16);
}

/// AES-CTR, matching what the format uses: the section's nonce, then the block
/// number as a big endian 64-bit value.
void ctrEncrypt(const unsigned char key[16], const unsigned char nonce[16], uint64_t offset,
    unsigned char* data, size_t length)
{
    unsigned char roundKeys[176];
    expandKey(key, roundKeys);

    unsigned char counter[16];
    std::memcpy(counter, nonce, 8);
    uint64_t block = offset >> 4;
    for (int i = 0; i < 8; i++)
        counter[8 + i] = static_cast<unsigned char>((block >> ((7 - i) * 8)) & 0xFF);

    unsigned char stream[16];
    size_t at = 0;
    while (at < length)
    {
        encryptBlock(roundKeys, counter, stream);

        // The first block starts part way in when the offset is not aligned
        size_t skip = 0;
        if (at == 0)
            skip = static_cast<size_t>(offset & 0xF);

        for (size_t i = skip; i < 16 && at < length; i++)
            data[at++] ^= stream[i];

        for (int i = 15; i >= 8; i--)
            if (++counter[i] != 0)
                break;
    }
}

#ifdef __SWITCH__

/// The same cipher by the processor's own instructions: a whole game goes
/// through here, and a byte at a time that was most of an install
void ctrByProcessor(const unsigned char key[16], const unsigned char nonce[16], uint64_t offset,
    unsigned char* data, size_t length)
{
    unsigned char counter[16];
    std::memcpy(counter, nonce, 8);
    const uint64_t block = offset >> 4;
    for (int i = 0; i < 8; i++)
        counter[8 + i] = static_cast<unsigned char>((block >> ((7 - i) * 8)) & 0xFF);

    Aes128CtrContext context;
    aes128CtrContextCreate(&context, key, counter);
    unsigned char skipped[16] = {};
    if (const size_t skip = static_cast<size_t>(offset & 0xF); skip > 0)
        aes128CtrCrypt(&context, skipped, skipped, skip);
    aes128CtrCrypt(&context, data, data, length);
}

/// Checked against the plain one before it is trusted with a game
bool processorAgrees()
{
    static const bool agrees = []()
    {
        unsigned char key[16];
        unsigned char nonce[16];
        for (int i = 0; i < 16; i++)
        {
            key[i]   = static_cast<unsigned char>(i * 7 + 1);
            nonce[i] = static_cast<unsigned char>(i * 13 + 5);
        }
        std::vector<unsigned char> one(1000, 0x5A);
        std::vector<unsigned char> two = one;
        ctrEncrypt(key, nonce, 0xFFFF5, one.data(), one.size());
        ctrByProcessor(key, nonce, 0xFFFF5, two.data(), two.size());
        return one == two;
    }();
    return agrees;
}

void encryptSection(const unsigned char key[16], const unsigned char nonce[16], uint64_t offset,
    unsigned char* data, size_t length)
{
    if (processorAgrees())
        ctrByProcessor(key, nonce, offset, data, length);
    else
        ctrEncrypt(key, nonce, offset, data, length);
}

/// SHA-256 the same way
class FastSha256
{
  public:
    FastSha256() { sha256ContextCreate(&this->context); }
    void update(const void* data, size_t size) { sha256ContextUpdate(&this->context, data, size); }
    void finish(unsigned char out[32]) { sha256ContextGetHash(&this->context, out); }

  private:
    Sha256Context context;
};

#else

using FastSha256 = Sha256;

void encryptSection(const unsigned char key[16], const unsigned char nonce[16], uint64_t offset,
    unsigned char* data, size_t length)
{
    ctrEncrypt(key, nonce, offset, data, length);
}

#endif

constexpr uint64_t NCA_HEADER = 0x4000;
constexpr size_t CHUNK        = 0x10000;

uint64_t read64(const unsigned char* at)
{
    uint64_t value = 0;
    for (int i = 7; i >= 0; i--)
        value = (value << 8) | at[i];
    return value;
}

uint32_t read32(const unsigned char* at)
{
    return static_cast<uint32_t>(at[0]) | (static_cast<uint32_t>(at[1]) << 8) |
           (static_cast<uint32_t>(at[2]) << 16) | (static_cast<uint32_t>(at[3]) << 24);
}

/// Where each block of a compiled content begins, from the table
uint64_t blockAt(const Blocks& blocks, uint32_t index)
{
    uint64_t at = blocks.start;
    for (uint32_t i = 0; i < index && i < blocks.sizes.size(); i++)
        at += blocks.sizes[i];
    return at;
}

/// Reads the decompressed data as a stream: block by block, one kept at a time.
class BlockReader
{
  public:
    BlockReader(FILE* file, Blocks blocks) : file(file), blocks(std::move(blocks)) {}

    /// `length` bytes of the decompressed stream at `offset`.
    bool read(uint64_t offset, uint64_t length, std::vector<unsigned char>& out, std::string& error)
    {
        out.clear();
        out.reserve(static_cast<size_t>(length));

        while (out.size() < length)
        {
            const uint32_t block = static_cast<uint32_t>(offset / this->blocks.blockSize);
            if (block >= this->blocks.sizes.size())
                break;

            if (!this->load(block, error))
                return false;

            const uint64_t inside = offset % this->blocks.blockSize;
            if (inside >= this->current.size())
                break;
            const uint64_t take = std::min<uint64_t>(length - out.size(), this->current.size() - inside);
            out.insert(out.end(), this->current.begin() + static_cast<long>(inside),
                this->current.begin() + static_cast<long>(inside + take));
            offset += take;
        }
        return out.size() == length;
    }

  private:
    bool load(uint32_t index, std::string& error)
    {
        if (this->loaded == index && !this->current.empty())
            return true;

        const uint32_t compressed = this->blocks.sizes[index];
        const uint64_t start      = blockAt(this->blocks, index);

        // The last block may be shorter than the others
        uint64_t room = this->blocks.blockSize;
        if (index + 1 == this->blocks.sizes.size() && this->blocks.decompressedSize % this->blocks.blockSize)
            room = this->blocks.decompressedSize % this->blocks.blockSize;

        std::vector<unsigned char> raw(compressed);
        if (std::fseek(this->file, static_cast<long>(start), SEEK_SET) != 0 ||
            std::fread(raw.data(), 1, compressed, this->file) != compressed)
        {
            error = "a block could not be read";
            return false;
        }

        this->current.clear();
        if (compressed < room)
        {
            // compressed: zstd says how big it is, but the block is known
            this->current.resize(static_cast<size_t>(room));
            const size_t got = ZSTD_decompress(this->current.data(), this->current.size(), raw.data(), raw.size());
            if (ZSTD_isError(got))
            {
                error = std::string("zstd: ") + ZSTD_getErrorName(got);
                return false;
            }
            this->current.resize(got);
        }
        else
            this->current = std::move(raw); // stored as it is

        this->loaded = index;
        return true;
    }

    FILE* file;
    Blocks blocks;
    std::vector<unsigned char> current;
    uint32_t loaded = UINT32_MAX;
};


/// The other shape the format uses: no block table, one zstd stream that
/// decompresses to the contents back to back. It is streamed once into the
/// cache, and then read by offset like any file — one pass, and no bookkeeping
/// to get wrong.
class StreamReader
{
  public:
    StreamReader(FILE* file, uint64_t start) : file(file), start(start) {}
    ~StreamReader()
    {
        if (this->stream)
            ZSTD_freeDStream(this->stream);
        if (this->materialised)
            std::fclose(this->materialised);
    }

    bool read(uint64_t offset, uint64_t length, std::vector<unsigned char>& out, std::string& error)
    {
        if (!this->materialised && !this->materialise(error))
            return false;

        out.resize(static_cast<size_t>(length));
        if (std::fseek(this->materialised, static_cast<long>(offset), SEEK_SET) != 0)
        {
            error = "the decompressed stream cannot be rewound";
            out.clear();
            return false;
        }
        const size_t got = std::fread(out.data(), 1, out.size(), this->materialised);
        out.resize(got);
        return got == length;
    }

  private:
    bool materialise(std::string& error)
    {
        this->stream = ZSTD_createDStream();
        if (!this->stream)
        {
            error = "zstd would not start";
            return false;
        }
        ZSTD_initDStream(this->stream);

        const std::string path = relay::paths::join(relay::paths::tempDir(), "stream.tmp");
        relay::files::makeDirs(relay::paths::tempDir());
        this->materialised = std::fopen(path.c_str(), "w+b");
        if (!this->materialised)
        {
            error = "cannot write to the cache";
            return false;
        }
        if (std::fseek(this->file, static_cast<long>(this->start), SEEK_SET) != 0)
        {
            error = "cannot seek to the compressed stream";
            return false;
        }

        std::vector<unsigned char> input(ZSTD_DStreamInSize());
        std::vector<unsigned char> output(ZSTD_DStreamOutSize());
        uint64_t written = 0;

        while (true)
        {
            const size_t read = std::fread(input.data(), 1, input.size(), this->file);
            if (read == 0)
                break;

            ZSTD_inBuffer in       = { input.data(), read, 0 };
            ZSTD_outBuffer filled  = { output.data(), output.size(), 0 };
            while (in.pos < in.size)
            {
                const size_t state = ZSTD_decompressStream(this->stream, &filled, &in);
                if (ZSTD_isError(state))
                {
                    error = std::string("zstd: ") + ZSTD_getErrorName(state);
                    return false;
                }
                if (filled.pos > 0)
                {
                    if (std::fwrite(output.data(), 1, filled.pos, this->materialised) != filled.pos)
                    {
                        error = "the cache filled up";
                        return false;
                    }
                    written += filled.pos;
                    filled.pos = 0;
                }
            }
        }

        std::fflush(this->materialised);
        this->bytes = written;
        return true;
    }

    FILE* file;
    FILE* materialised = nullptr;
    ZSTD_DStream* stream = nullptr;
    uint64_t start = 0;
    uint64_t bytes = 0;
};

/// The content stored decrypted is put back into its encryption, so the NCA is
/// the one the console expects.
void encrypt(const Section& section, uint64_t offset, std::vector<unsigned char>& data)
{
    if (section.crypto != 3 && section.crypto != 4)
        return;
    encryptSection(section.key, section.counter, offset, data.data(), data.size());
}

} // namespace

bool selfTest(std::string& report)
{
    bool ok = true;

    // SHA-256 of "abc", the value everyone quotes
    Sha256 digest;
    digest.update("abc", 3);
    unsigned char hash[32];
    digest.finish(hash);
    char hex[65];
    for (int i = 0; i < 32; i++)
        std::snprintf(hex + i * 2, 3, "%02x", hash[i]);
    const std::string expected = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    if (std::string(hex) != expected)
    {
        report += "sha256(abc) gave " + std::string(hex) + ", expected " + expected + "\n";
        ok = false;
    }

    // FIPS-197's own AES-128 example
    const unsigned char key[16]        = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
        0x0b, 0x0c, 0x0d, 0x0e, 0x0f };
    const unsigned char plain[16]      = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa,
        0xbb, 0xcc, 0xdd, 0xee, 0xff };
    const unsigned char want[16]       = { 0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30, 0xd8, 0xcd, 0xb7,
        0x80, 0x70, 0xb4, 0xc5, 0x5a };

    unsigned char roundKeys[176];
    expandKey(key, roundKeys);
    unsigned char got[16];
    encryptBlock(roundKeys, plain, got);
    if (std::memcmp(got, want, 16) != 0)
    {
        report += "AES-128 block does not match FIPS-197\n";
        ok = false;
    }

    // A block of AES-CTR from a known offset, as openssl produces it: the
    // counter placement and the byte order are where this goes wrong
    {
        const std::string text = "hello relay nx, this is a ctr test of four blocks...";
        std::vector<unsigned char> data(text.begin(), text.end());
        const unsigned char nonce[16] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa,
            0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00 };
        ctrEncrypt(key, nonce, 0x4000, data.data(), data.size());

        std::string hexOut;
        char piece[3];
        for (unsigned char byte : data)
        {
            std::snprintf(piece, sizeof(piece), "%02x", byte);
            hexOut += piece;
        }
        const std::string want =
            "23ccb802325c99dc8e18b840829c02fe02063fd62a1a6526227cdc8cb193ff777baf213aab38f6990054dfd469fc896fa6c40f10";
        if (hexOut != want)
        {
            report += "AES-CTR from offset 0x4000 gave " + hexOut + "\n";
            ok = false;
        }
    }

    return ok;
}

bool isCompressed(const std::string& path)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;

    std::vector<unsigned char> header(static_cast<size_t>(NCA_HEADER) + 8, 0);
    const size_t got = std::fread(header.data(), 1, header.size(), file);
    std::fclose(file);

    if (got < header.size())
        return false;
    return std::memcmp(header.data() + NCA_HEADER, "NCZSECTN", 8) == 0;
}

Result decompress(const std::string& from, const std::string& to,
    const std::function<void(uint64_t, uint64_t)>& progress)
{
    Result result;

    FILE* in = std::fopen(from.c_str(), "rb");
    if (!in)
    {
        result.error = "cannot open " + from;
        return result;
    }

    // The NCA header is the first 0x4000 bytes, unchanged
    std::vector<unsigned char> header(static_cast<size_t>(NCA_HEADER));
    if (std::fread(header.data(), 1, header.size(), in) != header.size())
    {
        std::fclose(in);
        result.error = "the file is shorter than an NCA header";
        return result;
    }

    unsigned char magic[8] = {};
    if (std::fread(magic, 1, 8, in) != 8 || std::memcmp(magic, "NCZSECTN", 8) != 0)
    {
        std::fclose(in);
        result.error = "no NCZSECTN: this content is not compressed";
        return result;
    }

    unsigned char countBytes[8] = {};
    if (std::fread(countBytes, 1, 8, in) != 8)
    {
        std::fclose(in);
        result.error = "the section count is missing";
        return result;
    }
    // A small NCA has one to four sections; a large one is cut into as many as
    // it needs — 545 in the wild, one per chunk of a multi-gigabyte program —
    // so the limit is only about nonsense values
    const uint64_t sectionCount = read64(countBytes);
    if (sectionCount == 0 || sectionCount > 0x10000)
    {
        std::fclose(in);
        result.error = "the content claims " + std::to_string(sectionCount) + " sections";
        return result;
    }

    std::vector<Section> sections(static_cast<size_t>(sectionCount));
    for (Section& section : sections)
    {
        unsigned char record[0x40] = {};
        if (std::fread(record, 1, sizeof(record), in) != sizeof(record))
        {
            std::fclose(in);
            result.error = "a section record is missing";
            return result;
        }
        section.offset = read64(record);
        section.size   = read64(record + 8);
        section.crypto = read64(record + 16);
        std::memcpy(section.key, record + 0x20, 16);
        std::memcpy(section.counter, record + 0x30, 16);
    }

    {
        char note[256];
        std::snprintf(note, sizeof(note), "sections=%llu first: off=0x%llx size=%llu crypto=%llu key=%02x%02x%02x%02x counter=%02x%02x blockSize=%u",
            static_cast<unsigned long long>(sectionCount),
            static_cast<unsigned long long>(sections[0].offset), static_cast<unsigned long long>(sections[0].size),
            static_cast<unsigned long long>(sections[0].crypto), sections[0].key[0], sections[0].key[1],
            sections[0].key[2], sections[0].key[3], sections[0].counter[0], sections[0].counter[1], 0u);
        result.note = note;
    }

    // Then either a block table or one zstd stream
    unsigned char blockMagic[8] = {};
    if (std::fread(blockMagic, 1, 8, in) != 8)
    {
        std::fclose(in);
        result.error = "the content ends before its data";
        return result;
    }

    // No block table means one zstd stream over the rest of the content
    const bool blocked = std::memcmp(blockMagic, "NCZBLOCK", 8) == 0;

    Blocks blocks;
    if (blocked)
    {
        unsigned char fixed[16] = {};
        if (std::fread(fixed, 1, sizeof(fixed), in) != sizeof(fixed))
        {
            std::fclose(in);
            result.error = "the block header is short";
            return result;
        }
        const unsigned char exponent = fixed[3];
        const uint32_t number        = read32(fixed + 4);
        blocks.decompressedSize      = read64(fixed + 8);
        if (exponent < 14 || exponent > 32 || number == 0 || number > (1u << 22))
        {
            std::fclose(in);
            result.error = "the block header is not believable";
            return result;
        }
        blocks.blockSize = 1u << exponent;

        std::vector<unsigned char> sizes(static_cast<size_t>(number) * 4);
        if (std::fread(sizes.data(), 1, sizes.size(), in) != sizes.size())
        {
            std::fclose(in);
            result.error = "the block sizes are short";
            return result;
        }
        blocks.sizes.resize(number);
        for (uint32_t i = 0; i < number; i++)
            blocks.sizes[i] = read32(sizes.data() + static_cast<size_t>(i) * 4);
        blocks.start = std::ftell(in) < 0 ? 0 : static_cast<uint64_t>(std::ftell(in));
    }


    FILE* out = std::fopen(to.c_str(), "wb");
    if (!out)
    {
        std::fclose(in);
        result.error = "cannot write " + to;
        return result;
    }

    FastSha256 hash;

    std::fwrite(header.data(), 1, header.size(), out);
    hash.update(header.data(), header.size());
    uint64_t written = header.size();

    BlockReader blockReader(in, blocks);
    // A stream starts where its data does, just after the 8 magic bytes
    StreamReader streamReader(in, static_cast<uint64_t>(std::ftell(in)) - 8);
    std::vector<unsigned char> chunk;
    std::string error;

    for (const Section& section : sections)
    {
        // A section may begin inside the header, whose bytes are already out
        uint64_t at   = std::max<uint64_t>(section.offset, NCA_HEADER);
        const uint64_t end = section.offset + section.size;

        while (at < end)
        {
            const uint64_t take = std::min<uint64_t>(CHUNK, end - at);
            const bool got = blocked ? blockReader.read(at - NCA_HEADER, take, chunk, error)
                                     : streamReader.read(at - NCA_HEADER, take, chunk, error);
            if (!got)
            {
                error += " (asked " + std::to_string(at - NCA_HEADER) + " for " + std::to_string(take) +
                         ", got " + std::to_string(chunk.size()) + ")";
                std::fclose(in);
                std::fclose(out);
                relay::files::remove(to);
                result.error = error.empty() ? "the content ended early" : error;
                return result;
            }

            encrypt(section, at, chunk);
            if (std::fwrite(chunk.data(), 1, chunk.size(), out) != chunk.size())
            {
                std::fclose(in);
                std::fclose(out);
                relay::files::remove(to);
                result.error = "the NCA could not be written";
                return result;
            }
            hash.update(chunk.data(), chunk.size());

            at += take;
            written += take;
            if (progress)
                progress(written, section.offset + section.size);
        }
    }

    unsigned char digest[32];
    hash.finish(digest);

    char hex[65];
    for (int i = 0; i < 32; i++)
        std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    result.hash = hex;

    std::fclose(in);
    std::fclose(out);

    result.bytes = written;
    result.ok    = true;
    return result;
}


namespace
{

std::string digestHex(const unsigned char digest[32])
{
    char out[65];
    for (int i = 0; i < 32; i++)
        std::snprintf(out + i * 2, 3, "%02x", digest[i]);
    return std::string(out);
}

constexpr size_t STAGE   = 0x100000; ///< how much of the content goes out at once
constexpr size_t INTAKE  = 0x40000;  ///< how much compressed data is asked for
constexpr uint64_t TABLE = NCA_HEADER + 8;    ///< the section count, just past "NCZSECTN"

} // namespace

Plan plan(const std::vector<unsigned char>& head)
{
    Plan plan;
    if (head.size() < TABLE + 8)
    {
        plan.error = "shorter than an NCA header";
        return plan;
    }

    plan.header.assign(head.begin(), head.begin() + static_cast<long>(NCA_HEADER));

    // A content that was never compressed is written through as it is
    if (std::memcmp(head.data() + NCA_HEADER, "NCZSECTN", 8) != 0)
    {
        plan.compressed = false;
        plan.ok         = true;
        plan.bodySize   = head.size();
        return plan;
    }

    const uint64_t count = read64(head.data() + TABLE);
    if (count == 0 || count > 0x10000)
    {
        plan.error = "the content claims " + std::to_string(count) + " sections";
        return plan;
    }

    const uint64_t records = TABLE + 8;
    if (head.size() < records + count * 0x40 + 8)
    {
        plan.error = "the section table is cut short";
        return plan;
    }

    plan.sections.resize(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; i++)
    {
        const unsigned char* record = head.data() + records + i * 0x40;
        Section& section            = plan.sections[static_cast<size_t>(i)];
        section.offset              = read64(record);
        section.size                = read64(record + 8);
        section.crypto              = read64(record + 16);
        std::memcpy(section.key, record + 0x20, 16);
        std::memcpy(section.counter, record + 0x30, 16);
    }

    // Only what follows the first 16 KiB is compressed. A small content's first
    // section can start before that, and its head is in the part kept as it
    // was; one that starts later leaves a gap, which was never encrypted
    while (!plan.sections.empty() && plan.sections.front().offset < NCA_HEADER)
    {
        Section& first     = plan.sections.front();
        const uint64_t end = first.offset + first.size;
        if (end > NCA_HEADER)
        {
            first.offset = NCA_HEADER;
            first.size   = end - NCA_HEADER;
            break;
        }
        plan.sections.erase(plan.sections.begin());
    }
    if (!plan.sections.empty() && plan.sections.front().offset > NCA_HEADER)
    {
        Section gap = {};
        gap.offset  = NCA_HEADER;
        gap.size    = plan.sections.front().offset - NCA_HEADER;
        gap.crypto  = 1;
        plan.sections.insert(plan.sections.begin(), gap);
    }

    // The sections have to tile the content from the end of its header, or the
    // bytes would not land where the content expects them
    uint64_t at = NCA_HEADER;
    for (const Section& section : plan.sections)
    {
        if (section.offset != at)
        {
            plan.error = "the sections do not tile the content";
            return plan;
        }
        at += section.size;
    }
    plan.bodySize = at - NCA_HEADER;

    const uint64_t after   = records + count * 0x40;
    plan.streamAt          = after;
    plan.blocked           = std::memcmp(head.data() + after, "NCZBLOCK", 8) == 0;
    if (plan.blocked)
        plan.streamAt = after + 24; // past the magic and the fixed header

    plan.ok = true;
    return plan;
}

Plan plan(const ByteSource& source, uint64_t size)
{
    std::string error;
    std::vector<unsigned char> head;
    if (!source(0, static_cast<size_t>(TABLE + 8), head, error))
    {
        Plan plan;
        plan.error = error.empty() ? "the content would not open" : error;
        return plan;
    }

    Plan first = relay::ncz::plan(head);
    if (first.ok && !first.compressed)
    {
        first.streamEnd = size;
        first.bodySize  = size > NCA_HEADER ? size - NCA_HEADER : 0;
        return first;
    }

    // The count comes before the table, so the table can be asked for whole
    if (head.size() < TABLE + 8 || std::memcmp(head.data() + NCA_HEADER, "NCZSECTN", 8) != 0)
    {
        Plan plan;
        plan.error = head.size() < TABLE + 8 ? "the content is too short" : "no NCZSECTN: this content is not compressed";
        return plan;
    }

    const uint64_t count = read64(head.data() + TABLE);
    if (count == 0 || count > 0x10000)
    {
        Plan plan;
        plan.error = "the content claims " + std::to_string(count) + " sections";
        return plan;
    }

    const uint64_t need = TABLE + 8 + count * 0x40 + 24; // table, and a block header after it
    if (head.size() < need && !source(0, static_cast<size_t>(need), head, error))
    {
        Plan plan;
        plan.error = error.empty() ? "the section table would not arrive" : error;
        return plan;
    }

    Plan plan = relay::ncz::plan(head);
    if (!plan.ok)
        return plan;
    plan.streamEnd = size;

    if (!plan.blocked)
        return plan;

    const unsigned char* fixed = head.data() + plan.streamAt - 16;
    const unsigned char exponent = fixed[3];
    const uint32_t number        = read32(fixed + 4);
    plan.blocks.decompressedSize = read64(fixed + 8);
    if (exponent < 14 || exponent > 32 || number == 0 || number > (1u << 22))
    {
        plan.ok    = false;
        plan.error = "the block header is not believable";
        return plan;
    }
    plan.blocks.blockSize = 1u << exponent;

    const uint64_t sizesAt = plan.streamAt;
    const uint64_t sizesTo = sizesAt + static_cast<uint64_t>(number) * 4;
    std::vector<unsigned char> sizes;
    if (!source(sizesAt, static_cast<size_t>(sizesTo - sizesAt), sizes, error))
    {
        plan.ok    = false;
        plan.error = error.empty() ? "the block sizes would not arrive" : error;
        return plan;
    }
    plan.blocks.sizes.resize(number);
    for (uint32_t i = 0; i < number; i++)
        plan.blocks.sizes[i] = read32(sizes.data() + static_cast<size_t>(i) * 4);

    plan.blocks.start = sizesTo;
    plan.streamAt     = sizesTo;
    return plan;
}

namespace
{

/// Takes the decompressed content, cuts it on the section boundaries, puts the
/// encryption back, hashes it, and hands it on a megabyte at a time
struct Emitter
{
    const Plan& plan;
    FastSha256& hash;
    const ByteSink& sink;
    std::string& error;
    std::vector<unsigned char> stage = std::vector<unsigned char>(STAGE);
    size_t filled                    = 0;
    size_t section                   = 0;
    uint64_t at                      = NCA_HEADER;
    uint64_t bytes                   = 0;

    bool flush()
    {
        if (this->filled == 0)
            return true;
        this->hash.update(this->stage.data(), this->filled);
        if (!this->sink(this->stage.data(), this->filled, this->error))
            return false;
        this->filled = 0;
        return true;
    }

    bool emit(const unsigned char* data, size_t length)
    {
        while (length > 0)
        {
            while (this->section + 1 < this->plan.sections.size() &&
                   this->at >= this->plan.sections[this->section].offset + this->plan.sections[this->section].size)
                this->section++;

            const Section& current = this->plan.sections[this->section];
            const uint64_t end     = current.offset + current.size;
            const size_t room      = this->stage.size() - this->filled;
            const uint64_t left    = end > this->at ? end - this->at : 0;
            const size_t take      = static_cast<size_t>(std::min<uint64_t>(left, std::min<uint64_t>(room, length)));

            std::memcpy(this->stage.data() + this->filled, data, take);
            if (current.crypto == 3 || current.crypto == 4)
                encryptSection(current.key, current.counter, this->at, this->stage.data() + this->filled, take);

            this->filled += take;
            this->at += take;
            this->bytes += take;
            data += take;
            length -= take;

            if (this->filled == this->stage.size() && !this->flush())
                return false;
        }
        return true;
    }
};

} // namespace

Streamed unpack(const Plan& plan, const ByteSource& source, const ByteSink& sink,
    const std::function<void(uint64_t, uint64_t)>& progress, const std::atomic<bool>* cancel)
{
    Streamed done;
    if (!plan.ok)
    {
        done.error = plan.error;
        return done;
    }

    FastSha256 hash;
    hash.update(plan.header.data(), plan.header.size());
    if (!sink(plan.header.data(), plan.header.size(), done.error))
        return done;

    Emitter out{ plan, hash, sink, done.error };

    if (!plan.compressed || plan.bodySize == 0)
    {
        unsigned char digest[32];
        hash.finish(digest);
        done.ok   = true;
        done.hash = digestHex(digest);
        return done;
    }

    std::string error;
    if (plan.blocked && !plan.blocks.sizes.empty())
    {
        std::vector<unsigned char> raw;
        std::vector<unsigned char> plain(plan.blocks.blockSize);
        uint64_t at = plan.blocks.start;

        for (uint32_t i = 0; i < plan.blocks.sizes.size(); i++)
        {
            if (cancel && cancel->load())
            {
                done.error = "cancelled";
                return done;
            }

            raw.resize(plan.blocks.sizes[i]);
            if (!source(at, raw.size(), raw, error))
            {
                done.truncated = true;
                done.error     = error.empty() ? "the content ran out" : error;
                return done;
            }
            at += raw.size();

            uint64_t room = plan.blocks.blockSize;
            if (i + 1 == plan.blocks.sizes.size() && plan.blocks.decompressedSize % plan.blocks.blockSize)
                room = plan.blocks.decompressedSize % plan.blocks.blockSize;

            size_t got = 0;
            if (raw.size() < room)
            {
                got = ZSTD_decompress(plain.data(), static_cast<size_t>(room), raw.data(), raw.size());
                if (ZSTD_isError(got))
                {
                    done.error = "block " + std::to_string(i) + ": " + ZSTD_getErrorName(got);
                    return done;
                }
            }
            else
            {
                plain = raw;
                got   = raw.size();
            }

            if (!out.emit(plain.data(), got))
                return done;
            if (progress)
                progress(out.bytes, plan.bodySize);
        }
    }
    else
    {
        ZSTD_DStream* stream = ZSTD_createDStream();
        if (!stream)
        {
            done.error = "zstd would not start";
            return done;
        }
        ZSTD_DCtx_setParameter(stream, ZSTD_d_windowLogMax, 27);
        ZSTD_initDStream(stream);

        std::vector<unsigned char> raw(INTAKE);
        std::vector<unsigned char> plain(STAGE);
        uint64_t at      = plan.streamAt;
        const uint64_t end = plan.streamEnd;
        size_t pending   = 0;

        while (out.bytes < plan.bodySize)
        {
            if (cancel && cancel->load())
            {
                ZSTD_freeDStream(stream);
                done.error = "cancelled";
                return done;
            }

            if (pending == 0)
            {
                const uint64_t left = end > at ? end - at : 0;
                if (left == 0)
                {
                    done.truncated = true;
                    done.error     = "the content ran out before it was whole";
                    break;
                }
                raw.resize(static_cast<size_t>(std::min<uint64_t>(left, raw.size() ? raw.size() : INTAKE)));
                if (!source(at, raw.size(), raw, error))
                {
                    ZSTD_freeDStream(stream);
                    done.truncated = true;
                    done.error     = error.empty() ? "the content ran out" : error;
                    return done;
                }
                at += raw.size();
                pending = raw.size();
            }

            ZSTD_inBuffer input = { raw.data() + (raw.size() - pending), pending, 0 };
            while (input.pos < input.size)
            {
                ZSTD_outBuffer output = { plain.data(), plain.size(), 0 };
                const size_t code     = ZSTD_decompressStream(stream, &output, &input);
                if (ZSTD_isError(code))
                {
                    ZSTD_freeDStream(stream);
                    done.error = ZSTD_getErrorName(code);
                    return done;
                }
                if (output.pos > 0 && !out.emit(plain.data(), output.pos))
                {
                    ZSTD_freeDStream(stream);
                    return done;
                }
                if (progress)
                    progress(out.bytes, plan.bodySize);
                if (code == 0 && out.bytes >= plan.bodySize)
                    break;
            }
            pending = input.size - input.pos;
        }

        ZSTD_freeDStream(stream);
    }

    if (!out.flush())
        return done;

    if (out.bytes != plan.bodySize)
    {
        if (done.error.empty())
            done.error = "the content came out short";
        return done;
    }

    unsigned char digest[32];
    hash.finish(digest);
    done.ok    = true;
    done.bytes = out.bytes;
    done.hash  = digestHex(digest);
    return done;
}


} // namespace relay::ncz
