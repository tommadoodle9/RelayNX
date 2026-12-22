// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — reading an NCA header, with the console's keys.
//
// Everything here is plain C++: AES-128 and XTS are small enough to carry, and
// carrying them means the same code runs off the console, where it can be
// checked against published vectors and against the key dump's own values.

#include "core/keys.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace relay::keys
{

namespace
{

const uint8_t SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9,
    0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f,
    0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07,
    0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3,
    0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58,
    0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3,
    0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f,
    0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73, 0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88,
    0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac,
    0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a,
    0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70,
    0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
    0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf, 0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42,
    0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

const uint8_t RCON[11] = { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36 };

uint8_t invSbox(uint8_t value)
{
    for (int i = 0; i < 256; i++)
        if (SBOX[i] == value)
            return static_cast<uint8_t>(i);
    return 0;
}

struct Aes
{
    uint8_t round[176];

    explicit Aes(const std::vector<uint8_t>& key)
    {
        std::memcpy(this->round, key.data(), 16);
        for (int i = 4; i < 44; i++)
        {
            uint8_t temp[4];
            std::memcpy(temp, this->round + (i - 1) * 4, 4);
            if (i % 4 == 0)
            {
                const uint8_t first = temp[0];
                temp[0]            = static_cast<uint8_t>(SBOX[temp[1]] ^ RCON[i / 4]);
                temp[1]            = SBOX[temp[2]];
                temp[2]            = SBOX[temp[3]];
                temp[3]            = SBOX[first];
            }
            for (int j = 0; j < 4; j++)
                this->round[i * 4 + j] = static_cast<uint8_t>(this->round[(i - 4) * 4 + j] ^ temp[j]);
        }
    }

    static void addRound(uint8_t* state, const uint8_t* key)
    {
        for (int i = 0; i < 16; i++)
            state[i] ^= key[i];
    }

    void encryptBlock(uint8_t* state) const
    {
        addRound(state, this->round);
        for (int r = 1; r <= 10; r++)
        {
            for (int i = 0; i < 16; i++)
                state[i] = SBOX[state[i]];
            uint8_t shifted[16];
            for (int row = 0; row < 4; row++)
                for (int col = 0; col < 4; col++)
                    shifted[row + col * 4] = state[row + ((col + row) % 4) * 4];
            std::memcpy(state, shifted, 16);
            if (r != 10)
            {
                for (int col = 0; col < 4; col++)
                {
                    uint8_t* c     = state + col * 4;
                    const uint8_t a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                    const auto mul = [](uint8_t x) { return static_cast<uint8_t>(x << 1) ^ ((x >> 7) ? 0x1b : 0); };
                    c[0] = static_cast<uint8_t>(mul(a0) ^ (mul(a1) ^ a1) ^ a2 ^ a3);
                    c[1] = static_cast<uint8_t>(a0 ^ mul(a1) ^ (mul(a2) ^ a2) ^ a3);
                    c[2] = static_cast<uint8_t>(a0 ^ a1 ^ mul(a2) ^ (mul(a3) ^ a3));
                    c[3] = static_cast<uint8_t>((mul(a0) ^ a0) ^ a1 ^ a2 ^ mul(a3));
                }
            }
            addRound(state, this->round + r * 16);
        }
    }

    void decryptBlock(uint8_t* state) const
    {
        addRound(state, this->round + 160);
        for (int r = 9; r >= 0; r--)
        {
            uint8_t shifted[16];
            for (int row = 0; row < 4; row++)
                for (int col = 0; col < 4; col++)
                    shifted[row + ((col + row) % 4) * 4] = state[row + col * 4];
            for (int i = 0; i < 16; i++)
                state[i] = invSbox(shifted[i]);
            addRound(state, this->round + r * 16);
            if (r != 0)
            {
                for (int col = 0; col < 4; col++)
                {
                    uint8_t* c     = state + col * 4;
                    const uint8_t a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                    const auto gf  = [](uint8_t a, uint8_t b)
                    {
                        uint8_t result = 0;
                        for (int i = 0; i < 8; i++)
                        {
                            if (b & 1)
                                result ^= a;
                            const bool high = (a & 0x80) != 0;
                            a               = static_cast<uint8_t>(a << 1);
                            if (high)
                                a ^= 0x1b;
                            b = static_cast<uint8_t>(b >> 1);
                        }
                        return result;
                    };
                    c[0] = static_cast<uint8_t>(gf(a0, 0x0e) ^ gf(a1, 0x0b) ^ gf(a2, 0x0d) ^ gf(a3, 0x09));
                    c[1] = static_cast<uint8_t>(gf(a0, 0x09) ^ gf(a1, 0x0e) ^ gf(a2, 0x0b) ^ gf(a3, 0x0d));
                    c[2] = static_cast<uint8_t>(gf(a0, 0x0d) ^ gf(a1, 0x09) ^ gf(a2, 0x0e) ^ gf(a3, 0x0b));
                    c[3] = static_cast<uint8_t>(gf(a0, 0x0b) ^ gf(a1, 0x0d) ^ gf(a2, 0x09) ^ gf(a3, 0x0e));
                }
            }
        }
    }
};

void xorBlock(uint8_t* out, const uint8_t* in, const uint8_t* against)
{
    for (int i = 0; i < 16; i++)
        out[i] = static_cast<uint8_t>(in[i] ^ against[i]);
}

void xtsMultiply(uint8_t* tweak)
{
    uint8_t carry = 0;
    for (int i = 0; i < 16; i++)
    {
        const uint8_t next = static_cast<uint8_t>(tweak[i] >> 7);
        tweak[i]           = static_cast<uint8_t>((tweak[i] << 1) | carry);
        carry              = next;
    }
    if (carry)
        tweak[0] ^= 0x87;
}

/// The console writes the sector number big-endian at the end of the tweak, not
/// little-endian at the start as the standard does. This one detail is why no
/// header ever decrypted before.
void nintendoTweak(uint8_t tweak[16], uint64_t sector)
{
    std::memset(tweak, 0, 16);
    for (int i = 15; i >= 0 && sector; i--)
    {
        tweak[i] = static_cast<uint8_t>(sector & 0xFF);
        sector >>= 8;
    }
}

void xtsDecrypt(const std::vector<uint8_t>& key, const uint8_t tweakInput[16], const uint8_t* in, uint8_t* out,
    size_t size)
{
    const std::vector<uint8_t> first(key.begin(), key.begin() + 16);
    const std::vector<uint8_t> second(key.begin() + 16, key.begin() + 32);
    const Aes data(first);
    const Aes tweakKey(second);

    uint8_t tweak[16];
    std::memcpy(tweak, tweakInput, 16);
    tweakKey.encryptBlock(tweak);

    uint8_t block[16];
    for (size_t at = 0; at < size; at += 16)
    {
        xorBlock(block, in + at, tweak);
        data.decryptBlock(block);
        xorBlock(out + at, block, tweak);
        xtsMultiply(tweak);
    }
}

/// One link of the console's key chain: decrypt a source under a master-derived
/// key, then under the next source.
std::vector<uint8_t> generateKek(const Set& set, const std::vector<uint8_t>& master, const std::string& first,
    const std::string& second)
{
    std::vector<uint8_t> kek = set.get(first);
    std::vector<uint8_t> key = set.get(second);
    if (master.size() != 16 || kek.size() != 16 || key.size() < 16)
        return {};

    kek = ecbDecrypt(master, kek);
    return ecbDecrypt(kek, std::vector<uint8_t>(key.begin(), key.begin() + 16));
}

std::string hex2(int value)
{
    char text[8];
    std::snprintf(text, sizeof(text), "%02x", value);
    return text;
}

} // namespace

std::vector<uint8_t> ecbEncrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data)
{
    std::vector<uint8_t> out(data.size());
    if (key.size() != 16)
        return out;
    const Aes aes(key);
    for (size_t at = 0; at + 16 <= data.size(); at += 16)
    {
        std::memcpy(out.data() + at, data.data() + at, 16);
        aes.encryptBlock(out.data() + at);
    }
    return out;
}

std::vector<uint8_t> ecbDecrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data)
{
    std::vector<uint8_t> out(data.size());
    if (key.size() != 16)
        return out;
    const Aes aes(key);
    for (size_t at = 0; at + 16 <= data.size(); at += 16)
    {
        std::memcpy(out.data() + at, data.data() + at, 16);
        aes.decryptBlock(out.data() + at);
    }
    return out;
}

std::vector<uint8_t> Set::get(const std::string& name) const
{
    const auto found = this->items.find(name);
    return found == this->items.end() ? std::vector<uint8_t>() : found->second;
}

Set load(const std::string& path)
{
    Set set;
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
    {
        set.error = "no key dump at " + path;
        return set;
    }

    std::string text;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
        text.append(buffer, got);
    std::fclose(file);

    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(at, end - at);
        at               = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;

        const size_t equals = line.find('=');
        if (equals == std::string::npos)
            continue;

        std::string name = line.substr(0, equals);
        std::string hex  = line.substr(equals + 1);
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
            name.pop_back();
        while (!hex.empty() && (hex.front() == ' ' || hex.front() == '\t'))
            hex.erase(hex.begin());

        std::vector<uint8_t> value;
        bool valid = hex.size() >= 32 && hex.size() % 2 == 0;
        for (size_t i = 0; valid && i + 1 < hex.size(); i += 2)
        {
            const auto digit = [](char c) -> int
            {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                return -1;
            };
            const int high = digit(hex[i]);
            const int low  = digit(hex[i + 1]);
            if (high < 0 || low < 0)
            {
                valid = false;
                break;
            }
            value.push_back(static_cast<uint8_t>((high << 4) | low));
        }
        if (valid)
            set.items[name] = std::move(value);
    }

    set.loaded = !set.items.empty();
    if (!set.loaded)
        set.error = "the key dump at " + path + " holds no keys";
    return set;
}

std::vector<uint8_t> headerKey(const Set& set)
{
    if (const std::vector<uint8_t> stored = set.get("header_key"); stored.size() == 32)
        return stored;

    const std::vector<uint8_t> master = set.get("master_key_00");
    const std::vector<uint8_t> source = set.get("header_key_source");
    if (master.size() != 16 || source.size() < 32)
        return {};

    // master -> header_kek_source -> aes_key_generation_source -> header key
    std::vector<uint8_t> kek = set.get("aes_kek_generation_source");
    std::vector<uint8_t> kek2 = set.get("header_kek_source");
    std::vector<uint8_t> gen  = set.get("aes_key_generation_source");
    if (kek.size() != 16 || kek2.size() != 16 || gen.size() != 16)
        return {};

    kek  = ecbDecrypt(master, kek);
    kek2 = ecbDecrypt(kek, kek2);
    const std::vector<uint8_t> headerKek = ecbDecrypt(kek2, gen);

    std::vector<uint8_t> out = ecbDecrypt(headerKek, std::vector<uint8_t>(source.begin(), source.begin() + 16));
    const std::vector<uint8_t> second = ecbDecrypt(headerKek, std::vector<uint8_t>(source.begin() + 16, source.end()));
    out.insert(out.end(), second.begin(), second.end());
    return out;
}

std::vector<uint8_t> titleKek(const Set& set, int generation)
{
    if (const std::vector<uint8_t> stored = set.get("titlekek_" + hex2(generation)); stored.size() == 16)
        return stored;

    const std::vector<uint8_t> master = set.get("master_key_" + hex2(generation));
    const std::vector<uint8_t> source = set.get("titlekek_source");
    if (master.size() != 16 || source.size() != 16)
        return {};
    return ecbDecrypt(master, source);
}

std::vector<uint8_t> keyAreaKey(const Set& set, int generation)
{
    if (const std::vector<uint8_t> stored = set.get("key_area_key_application_" + hex2(generation)); stored.size() == 16)
        return stored;

    const std::vector<uint8_t> master = set.get("master_key_" + hex2(generation));
    if (master.size() != 16)
        return {};
    return generateKek(set, master, "key_area_key_application_source", "aes_key_generation_source");
}

NcaHeader readHeader(const Set& keys, const unsigned char* first, size_t size)
{
    NcaHeader header;
    if (size < 0xC00)
    {
        header.error = "the archive is too small to hold a header";
        return header;
    }

    const std::vector<uint8_t> key = headerKey(keys);
    if (key.size() != 32)
    {
        header.error = "the key dump cannot produce an NCA header key";
        return header;
    }

    std::vector<uint8_t> plain(0xC00);
    for (size_t sector = 0; sector < 6; sector++)
    {
        uint8_t tweak[16];
        nintendoTweak(tweak, sector);
        xtsDecrypt(key, tweak, first + sector * 0x200, plain.data() + sector * 0x200, 0x200);
    }

    if (std::memcmp(plain.data() + 0x200, "NCA", 3) != 0)
    {
        header.error = "the header did not decrypt";
        return header;
    }

    const auto u32 = [&](size_t at)
    {
        return static_cast<uint32_t>(plain[at]) | (static_cast<uint32_t>(plain[at + 1]) << 8) |
               (static_cast<uint32_t>(plain[at + 2]) << 16) | (static_cast<uint32_t>(plain[at + 3]) << 24);
    };
    const auto u64 = [&](size_t at)
    { return static_cast<uint64_t>(u32(at)) | (static_cast<uint64_t>(u32(at + 4)) << 32); };

    header.contentType      = plain[0x205];
    header.keyGenerationOld = plain[0x206];
    header.kaekIndex        = plain[0x207];
    header.contentSize      = u64(0x208);
    header.titleId          = u64(0x210);
    header.keyGeneration    = plain[0x220];
    header.rightsId.assign(plain.begin() + 0x230, plain.begin() + 0x240);
    header.encryptedKeyArea.assign(plain.begin() + 0x300, plain.begin() + 0x340);

    for (int i = 0; i < 4; i++)
    {
        const uint32_t start = u32(0x240 + i * 8);
        const uint32_t end   = u32(0x244 + i * 8);
        if (end <= start)
            continue;

        NcaHeader::Section& section = header.section[i];
        section.present             = true;
        section.offset              = static_cast<uint64_t>(start) * 0x200;
        section.size                = static_cast<uint64_t>(end - start) * 0x200;

        const size_t fs      = 0x400 + i * 0x200;
        section.fsType       = plain[fs + 0x002];
        section.hashType     = plain[fs + 0x003];
        section.cryptType    = plain[fs + 0x004];
        section.hashTableSize = u64(fs + 0x028);
        std::memcpy(section.nonce, plain.data() + fs + 0x140, 8);
    }

    header.ok = true;
    return header;
}

std::vector<uint8_t> sectionCtrKey(const Set& keys, const NcaHeader& header, const std::vector<uint8_t>& ticket)
{
    const int generation = std::max<int>(header.keyGenerationOld, header.keyGeneration);
    const int index      = generation > 0 ? generation - 1 : 0;

    const bool standardCrypto = std::all_of(header.rightsId.begin(), header.rightsId.end(),
        [](uint8_t value) { return value == 0; });

    if (standardCrypto)
    {
        const std::vector<uint8_t> kaek = keyAreaKey(keys, index);
        if (kaek.size() != 16 || header.encryptedKeyArea.size() != 0x40)
            return {};

        const std::vector<uint8_t> area = ecbDecrypt(kaek, header.encryptedKeyArea);
        if (area.size() < 0x30)
            return {};

        // Slot 2 holds the counter key for a CTR section, slots 0 and 1 an XTS key
        const bool ctr = header.section[0].cryptType == 3;
        return ctr ? std::vector<uint8_t>(area.begin() + 0x20, area.begin() + 0x30)
                   : std::vector<uint8_t>(area.begin(), area.begin() + 0x20);
    }

    if (ticket.size() < 0x190)
        return {};
    const std::vector<uint8_t> kek = titleKek(keys, index);
    if (kek.size() != 16)
        return {};
    return ecbDecrypt(kek, std::vector<uint8_t>(ticket.begin() + 0x180, ticket.begin() + 0x190));
}

void decryptSection(const std::vector<uint8_t>& key, const NcaHeader& header, int index, const unsigned char* in,
    unsigned char* out, size_t size)
{
    if (key.size() != 16)
        return;

    uint8_t iv[16] = {};
    for (int i = 0; i < 8; i++)
        iv[i] = header.section[index].nonce[7 - i];

    uint64_t block = header.section[index].offset >> 4;
    for (int i = 0; i < 8; i++)
    {
        iv[15 - i] = static_cast<uint8_t>(block & 0xFF);
        block >>= 8;
    }

    const Aes aes(key);
    uint8_t counter[16];
    std::memcpy(counter, iv, 16);

    uint8_t stream[16];
    for (size_t at = 0; at < size; at += 16)
    {
        std::memcpy(stream, counter, 16);
        aes.encryptBlock(stream);
        const size_t take = std::min<size_t>(16, size - at);
        for (size_t i = 0; i < take; i++)
            out[at + i] = static_cast<uint8_t>(in[at + i] ^ stream[i]);

        for (int i = 15; i >= 0; i--)
        {
            if (++counter[i] != 0)
                break;
        }
    }
}

bool selfTest(const Set* dump)
{
    // IEEE 1619, XTS-AES-128, data unit 0: the first block of ciphertext for
    // the plaintext 00 01 02 … ff
    const std::vector<uint8_t> key = { 0x27, 0x18, 0x28, 0x18, 0x28, 0x45, 0x90, 0x45, 0x23, 0x53, 0x60, 0x28, 0x74, 0x71,
        0x35, 0x26, 0x31, 0x41, 0x59, 0x26, 0x53, 0x58, 0x97, 0x93, 0x23, 0x84, 0x62, 0x64, 0x33, 0x83, 0x27, 0x95 };
    const uint8_t cipher[16] = { 0x27, 0xa7, 0x47, 0x9b, 0xef, 0xa1, 0xd4, 0x76, 0x48, 0x9f, 0x30, 0x8c, 0xd4, 0xcf, 0xa6,
        0xe2 };

    uint8_t tweak[16] = {};
    uint8_t plain[16] = {};
    xtsDecrypt(key, tweak, cipher, plain, sizeof(plain));
    for (int i = 0; i < 16; i++)
        if (plain[i] != static_cast<uint8_t>(i))
            return false;

    // FIPS-197, AES-128: the published known-answer pair
    const std::vector<uint8_t> fipsKey = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b,
        0x0c, 0x0d, 0x0e, 0x0f };
    const std::vector<uint8_t> fipsIn  = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb,
        0xcc, 0xdd, 0xee, 0xff };
    const std::vector<uint8_t> fipsOut = { 0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30, 0xd8, 0xcd, 0xb7, 0x80,
        0x70, 0xb4, 0xc5, 0x5a };
    if (ecbEncrypt(fipsKey, fipsIn) != fipsOut)
        return false;

    // The chain has to reproduce the dump's own header key, or every header it
    // reads will be noise
    if (dump && dump->get("header_key").size() == 32 && dump->get("master_key_00").size() == 16)
    {
        Set withoutHeader = *dump;
        withoutHeader.items.erase("header_key");
        const std::vector<uint8_t> derived = headerKey(withoutHeader);
        if (derived != dump->get("header_key"))
            return false;
    }

    return true;
}

} // namespace relay::keys
