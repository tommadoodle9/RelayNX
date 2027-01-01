// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the console's keys, and reading an archive's own header with them.
//
// A package's `.cnmt.nca` carries the content list — including each content's
// type — inside an encrypted archive. Reading it needs only the key dump and
// plain file reads: no services, no mounts, nothing that needs the console.
// The chain is the standard one the key dumping tools use, and it is checked
// against the dump's own `header_key` at startup (see selfTest).

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace relay::keys
{

/// The key = value file a console dump produces (`prod.keys`).
struct Set
{
    bool loaded = false;
    std::string error;
    std::map<std::string, std::vector<uint8_t>> items;

    std::vector<uint8_t> get(const std::string& name) const;
};

/// Reads a dump. The values stay in memory; nothing here writes them anywhere.
Set load(const std::string& path);

/// AES-128-ECB. The console's key chain is built out of these two directions.
std::vector<uint8_t> ecbEncrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data);
std::vector<uint8_t> ecbDecrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data);

/// The 32-byte NCA header key, derived when the dump only carries the sources.
/// Empty when the dump cannot produce it.
std::vector<uint8_t> headerKey(const Set& set);

/// `titlekek_XX` for a key generation, from the dump or derived.
std::vector<uint8_t> titleKek(const Set& set, int generation);

/// `key_area_key_application_XX`, from the dump or derived.
std::vector<uint8_t> keyAreaKey(const Set& set, int generation);

/// One NCA's header, as the installer needs to see it.
struct NcaHeader
{
    bool ok = false;
    std::string error;
    uint8_t contentType      = 0; ///< 0x205
    uint8_t keyGenerationOld = 0; ///< 0x206
    uint8_t kaekIndex        = 0; ///< 0x207
    uint8_t keyGeneration    = 0; ///< 0x220
    uint64_t contentSize     = 0; ///< 0x208
    uint64_t titleId         = 0; ///< 0x210
    std::vector<uint8_t> rightsId;      ///< 0x230
    std::vector<uint8_t> encryptedKeyArea; ///< 0x300, 0x40 bytes

    struct Section
    {
        bool present            = false;
        uint64_t offset         = 0;
        uint64_t size           = 0;
        uint8_t fsType          = 0;
        uint8_t hashType        = 0;
        uint8_t cryptType       = 0; ///< 0 auto, 1 none, 2 xts, 3 ctr
        uint64_t archiveAt      = 0; ///< HashData.region1.offset: the archive, after its hashes
        uint8_t nonce[8]        = {}; ///< FsHeader + 0x140
    } section[4];
};

/// Decrypts the first 0xC00 bytes of an NCA and reads what an install needs.
NcaHeader readHeader(const Set& keys, const unsigned char* first, size_t size);

/// The AES-CTR key of a section: from the key area, or from the ticket's title
/// key when the archive carries a rights id.
std::vector<uint8_t> sectionCtrKey(const Set& keys, const NcaHeader& header, const std::vector<uint8_t>& ticket);

/// AES-CTR over a section, with the nonce and offset the header gives.
void decryptSection(const std::vector<uint8_t>& key, const NcaHeader& header, int index, const unsigned char* in,
    unsigned char* out, size_t size);

/// Checks the AES and XTS here against published vectors, and — when the dump
/// carries one — that the key chain reproduces its `header_key`.
bool selfTest(const Set* dump = nullptr);

} // namespace relay::keys
