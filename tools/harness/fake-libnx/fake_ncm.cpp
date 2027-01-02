// SPDX-License-Identifier: GPL-3.0-or-later
// The fake content manager: a directory that behaves like the card's NCM.
//
// Root: RELAY_FAKE_NCM (the harness sets it). Inside:
//
//   journal.ndjson        one line per call install.cpp makes, in order
//   placeholders/<uuid>   a placeholder while its content is being written
//   contents/<content id> a registered content, byte for byte
//   meta/<key>            a committed content meta entry (the meta blob)
//   tickets/<n>           an imported ticket, its certificate beside it
//   records/<title id>    an application record the installer pushed
//
// Nothing here is part of the app. It exists so that the sequence an install
// performs can be read back and asserted without a console.

#include "switch.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

std::string root()
{
    static std::string cached;
    static bool read = false;
    if (!read)
    {
        read = true;
        const char* where = std::getenv("RELAY_FAKE_NCM");
        if (!where || !*where)
            where = std::getenv("RELAY_PREVIEW_NCM_DIR");
        if (where)
            cached = where;
    }
    return cached;
}

std::string number(uint64_t value)
{
    return std::to_string(value);
}

std::string quoted(const std::string& text)
{
    std::string out = "\"";
    for (char c : text)
    {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    return out + "\"";
}

std::string hex(const unsigned char* bytes, size_t size)
{
    static const char* table = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; i++)
    {
        out += table[bytes[i] >> 4];
        out += table[bytes[i] & 0xF];
    }
    return out;
}

std::string idOf(const NcmContentId* id) { return hex(id->c, 16); }
std::string idOf(const NcmPlaceHolderId* id) { return hex(id->uuid.uuid, 16); }

/// The journal is written with one write(2) per line, so a kill leaves the
/// truth behind rather than a buffer that never reached the card
void append(const std::string& line)
{
    const std::string where = root();
    if (where.empty())
        return;
    const int fd = ::open((where + "/journal.ndjson").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0)
        return;
    const std::string text = line + "\n";
    ssize_t wrote          = ::write(fd, text.data(), text.size());
    (void)wrote;
    ::close(fd);
}

bool exists(const std::string& path)
{
    struct stat info = {};
    return ::stat(path.c_str(), &info) == 0;
}

uint64_t fileSize(const std::string& path)
{
    struct stat info = {};
    if (::stat(path.c_str(), &info) != 0)
        return 0;
    return static_cast<uint64_t>(info.st_size);
}

bool makeDirs(const std::string& path)
{
    std::string sofar;
    for (size_t i = 0; i <= path.size(); i++)
    {
        if (i == path.size() || path[i] == '/')
        {
            if (i > 0 && sofar != "/")
                ::mkdir(sofar.c_str(), 0755);
        }
        if (i < path.size())
            sofar += path[i];
    }
    return true;
}

std::string contentPath(const std::string& id) { return root() + "/contents/" + id; }
std::string placeholderPath(const std::string& id) { return root() + "/placeholders/" + id; }

std::string metaKey(const NcmContentMetaKey* key)
{
    char text[64];
    std::snprintf(text, sizeof(text), "%016llx-%08x-%02x", static_cast<unsigned long long>(key->id), key->version,
        key->type);
    return text;
}

// ---------------------------------------------------------------- faults ---

/// A number from the environment, or -1 when it is not set
int64_t setting(const char* name)
{
    const char* text = std::getenv(name);
    if (!text || !*text)
        return -1;
    return std::strtoll(text, nullptr, 10);
}

/// Takes the process down the way the console does when an applet is closed or
/// the card is pulled: no flush, no cleanup, no chance to tidy a placeholder
[[noreturn]] void die(uint64_t wrote, const char* why)
{
    append("{\"t\":\"die\",\"wrote\":" + number(wrote) + ",\"why\":" + quoted(why) + "}");
    ::sync();
    ::raise(SIGKILL);
    ::_exit(137);
}

struct Jail
{
    /// Bytes written to the placeholder being filled, and the size it was
    /// declared with — a kill point is a percentage of the content, since that
    /// is what an interrupted install has in flight
    uint64_t wrote = 0; ///< into the placeholder in hand
    uint64_t total = 0; ///< written since the jail was opened
    int contents   = 0; ///< registered so far
};

Jail& jail()
{
    static Jail one;
    return one;
}

/// The kill points: RELAY_FAKE_NCM_KILL_AT=<pct> of the content being written,
/// RELAY_FAKE_NCM_KILL_AT_BYTES=<n> of the whole install, or
/// RELAY_FAKE_NCM_KILL_AFTER_CONTENTS=<n> between two contents. A test that
/// wants "10% of the install" knows the package's total and passes bytes; one
/// that wants "half way through this content" passes a percentage.
void maybeDie(uint64_t wrote, uint64_t size)
{
    const int64_t after = setting("RELAY_FAKE_NCM_KILL_AFTER_CONTENTS");
    if (after >= 0 && jail().contents >= after && wrote == 0)
        die(wrote, "after contents");

    const int64_t bytes = setting("RELAY_FAKE_NCM_KILL_AT_BYTES");
    if (bytes >= 0 && jail().total >= static_cast<uint64_t>(bytes))
        die(jail().total, "whole install");

    const int64_t percent = setting("RELAY_FAKE_NCM_KILL_AT");
    if (size == 0 || percent < 0)
        return;
    if (wrote * 100 >= size * static_cast<uint64_t>(percent))
        die(wrote, "mid content");
}

// ---------------------------------------------------------------- digest ---

uint32_t rotateRight(uint32_t value, int bits) { return (value >> bits) | (value << (32 - bits)); }

void compressBlock(Sha256Context* ctx, const unsigned char* data)
{
    static const uint32_t K[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
        0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7,
        0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c,
        0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

    uint32_t word[64];
    for (int i = 0; i < 16; i++)
        word[i] = (static_cast<uint32_t>(data[i * 4]) << 24) | (static_cast<uint32_t>(data[i * 4 + 1]) << 16) |
                  (static_cast<uint32_t>(data[i * 4 + 2]) << 8) | static_cast<uint32_t>(data[i * 4 + 3]);
    for (int i = 16; i < 64; i++)
    {
        const uint32_t s0 = rotateRight(word[i - 15], 7) ^ rotateRight(word[i - 15], 18) ^ (word[i - 15] >> 3);
        const uint32_t s1 = rotateRight(word[i - 2], 17) ^ rotateRight(word[i - 2], 19) ^ (word[i - 2] >> 10);
        word[i]           = word[i - 16] + s0 + word[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (int i = 0; i < 64; i++)
    {
        const uint32_t s1     = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
        const uint32_t choice = (e & f) ^ (~e & g);
        const uint32_t temp1  = h + s1 + choice + K[i] + word[i];
        const uint32_t s0     = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
        const uint32_t major  = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2  = s0 + major;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

/// The digest of a file, read in one pass
std::string digestOf(const std::string& path)
{
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return "unreadable";

    Sha256Context ctx = {};
    sha256ContextCreate(&ctx);
    std::vector<unsigned char> buffer(1 << 20);
    size_t got = 0;
    while ((got = std::fread(buffer.data(), 1, buffer.size(), file)) > 0)
        sha256ContextUpdate(&ctx, buffer.data(), got);
    std::fclose(file);

    sha256ContextGetHash(&ctx, ctx.digest);
    return hex(ctx.digest, 32);
}

} // namespace

namespace fakelib
{

bool live() { return !root().empty(); }

void event(const char* line) { append(line); }

Result dispatch(s32 command) { return MAKERESULT(Module_Libnx, command); }

} // namespace fakelib

void sha256ContextCreate(Sha256Context* ctx)
{
    static const uint32_t start[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c,
        0x1f83d9ab, 0x5be0cd19 };
    std::memset(ctx, 0, sizeof(*ctx));
    std::memcpy(ctx->state, start, sizeof(start));
}

void sha256ContextUpdate(Sha256Context* ctx, const void* data, size_t size)
{
    const auto* bytes = static_cast<const unsigned char*>(data);
    ctx->length += size;
    while (size > 0)
    {
        const size_t take = size < 64 - ctx->filled ? size : 64 - ctx->filled;
        std::memcpy(ctx->block + ctx->filled, bytes, take);
        ctx->filled += take;
        bytes += take;
        size -= take;
        if (ctx->filled == 64)
        {
            compressBlock(ctx, ctx->block);
            ctx->filled = 0;
        }
    }
}

void sha256ContextGetHash(Sha256Context* ctx, void* hash)
{
    const uint64_t bits = ctx->length * 8;
    unsigned char padding[72] = { 0x80 };
    const size_t length       = ctx->filled < 56 ? 56 - ctx->filled : 120 - ctx->filled;
    for (int i = 0; i < 8; i++)
        padding[length + i] = static_cast<unsigned char>((bits >> ((7 - i) * 8)) & 0xFF);
    sha256ContextUpdate(ctx, padding, length + 8);

    auto* out = static_cast<unsigned char*>(hash);
    for (int i = 0; i < 8; i++)
    {
        out[i * 4]     = static_cast<unsigned char>(ctx->state[i] >> 24);
        out[i * 4 + 1] = static_cast<unsigned char>(ctx->state[i] >> 16);
        out[i * 4 + 2] = static_cast<unsigned char>(ctx->state[i] >> 8);
        out[i * 4 + 3] = static_cast<unsigned char>(ctx->state[i]);
    }
}

// ------------------------------------------------------------------ sm ---

Result smGetService(Service* service, const char* name)
{
    if (!service)
        return MAKERESULT(Module_Libnx, 2);
    service->handle = 1;
    append("{\"t\":\"service\",\"name\":" + quoted(name) + "}");
    return 0;
}

void serviceClose(Service* service)
{
    if (service)
        service->handle = 0;
}

Result nsGetApplicationManagerInterface(Service* service)
{
    service->handle = 2;
    return 0;
}

Result serviceDispatchImpl(Service* service, u32 command, const void* in, size_t inSize, void* out, size_t outSize,
    SfDispatchParams params)
{
    (void)service;
    (void)in;
    (void)inSize;
    (void)out;
    (void)outSize;
    (void)params;

    // ES: 1 = import a ticket, 9 and 10 = count them. NS: 16 = push a record.
    if (command == 1)
    {
        append("{\"t\":\"ticket-import\"}");
        return 0;
    }
    if (command == 9 || command == 10)
        return 0;
    if (command == 16)
    {
        // `{last_event, padding, tid}` then the storage record: the title the
        // installer filed, which is what the home menu reads
        u64 title = 0;
        if (in && inSize >= 16)
            std::memcpy(&title, static_cast<const unsigned char*>(in) + 8, 8);
        char text[96];
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(title));
        makeDirs(root() + "/records");
        const std::string where = root() + "/records/" + text;
        // The entries themselves, for command 17 to hand back
        if (std::FILE* file = std::fopen(where.c_str(), "wb"))
        {
            std::fwrite(params.buffers[0].ptr, 1, params.buffers[0].size, file);
            std::fclose(file);
        }
        std::string entries;
        for (size_t at = 0; at + 0x18 <= params.buffers[0].size; at += 0x18)
        {
            NcmContentMetaKey key = {};
            std::memcpy(&key, static_cast<const unsigned char*>(params.buffers[0].ptr) + at, sizeof(key));
            char id[24];
            std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(key.id));
            entries += (entries.empty() ? "" : ",") + ("{\"id\":" + quoted(id)) + ",\"version\":" + number(key.version) + "}";
        }
        append("{\"t\":\"record\",\"title\":" + quoted(text) + ",\"entries\":[" + entries + "]}");
        return 0;
    }
    if (command == 17)
    {
        u64 title = 0;
        std::memcpy(&title, static_cast<const unsigned char*>(in) + 8, 8);
        char text[24];
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(title));
        s32 count = 0;
        if (std::FILE* file = std::fopen((root() + "/records/" + text).c_str(), "rb"))
        {
            count = static_cast<s32>(std::fread(params.buffers[0].ptr, 0x18, params.buffers[0].size / 0x18, file));
            std::fclose(file);
        }
        std::memcpy(out, &count, sizeof(count));
        return 0;
    }
    if (command == 27)
    {
        u64 title = 0;
        std::memcpy(&title, in, std::min<size_t>(inSize, 8));
        char text[24];
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(title));
        ::unlink((root() + "/records/" + text).c_str());
        append("{\"t\":\"record-delete\"}");
        return 0;
    }
    append("{\"t\":\"dispatch\",\"command\":" + number(command) + "}");
    return 0;
}

Result avmInitialize() { return 0; }
void avmExit() { }

Result avmGetLaunchRequiredVersion(u64 application, u32* version)
{
    (void)application;
    const char* wanted = std::getenv("RELAY_FAKE_LAUNCH_VERSION");
    *version           = wanted ? static_cast<u32>(std::strtoul(wanted, nullptr, 10)) : 0;
    return 0;
}

Result avmPushLaunchVersion(u64 application, u32 version)
{
    append("{\"t\":\"launch-version\",\"title\":" + number(application) + ",\"version\":" + number(version) + "}");
    return 0;
}

Result nsIsGameCardInserted(bool* out)
{
    *out = std::getenv("RELAY_FAKE_GAME_CARD") != nullptr;
    return 0;
}

Result nsListApplicationIdOnGameCard(u64* ids, s32 count, s32* total)
{
    *total            = 0;
    const char* cards = std::getenv("RELAY_FAKE_CARD_TITLES");
    if (!cards)
        return 0;
    std::string text(cards);
    size_t at = 0;
    while (at <= text.size())
    {
        const size_t comma = text.find(',', at);
        const std::string one = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        if (!one.empty() && *total < count)
            ids[(*total)++] = std::strtoull(one.c_str(), nullptr, 16);
        if (comma == std::string::npos)
            break;
        at = comma + 1;
    }
    return 0;
}

Result nsListApplicationContentMetaStatus(u64 application, s32 index, NsApplicationContentMetaStatus* list, s32 count,
    s32* total)
{
    // The entries the record holds, read back the way the console reports them
    *total = 0;
    char text[24];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(application));
    std::FILE* file = std::fopen((root() + "/records/" + text).c_str(), "rb");
    if (!file)
        return 0;
    unsigned char raw[0x18];
    s32 seen = 0, written = 0;
    while (std::fread(raw, 1, sizeof(raw), file) == sizeof(raw))
    {
        if (seen++ < index)
            continue;
        if (written >= count)
            break;
        NsApplicationContentMetaStatus& one = list[written++];
        one                                 = {};
        std::memcpy(&one.version, raw + 8, 4);
        one.meta_type      = raw[0x0C];
        one.storageID      = raw[0x10];
        one.application_id = application;
    }
    std::fclose(file);
    *total = seen;
    return 0;
}

Result nsGetApplicationControlData(NsApplicationControlSource source, u64 id, NsApplicationControlData* buffer, size_t size,
    u64* actual_size)
{
    (void)source;
    (void)id;
    (void)buffer;
    (void)size;
    if (actual_size)
        *actual_size = 0;
    return 0;
}

Result nsGetApplicationView(NsApplicationView* views, const u64* ids, s32 count)
{
    const char* flags = std::getenv("RELAY_FAKE_VIEW_FLAGS");
    for (s32 i = 0; i < count; i++)
    {
        views[i]                 = {};
        views[i].application_id = ids[i];
        views[i].flags           = flags ? static_cast<u32>(std::strtoul(flags, nullptr, 0)) : 0;
    }
    return 0;
}

Result nsListApplicationRecord(NsApplicationRecord* records, s32 count, s32 offset, s32* out)
{
    // The records the installer pushed, in the order they were made: the
    // console lists its own the same way, and install.cpp asks twice — once
    // for the commit readback and once for "does ns know the title"
    std::vector<std::string> titles;
    const std::string where = root() + "/records";
    if (DIR* folder = ::opendir(where.c_str()))
    {
        while (dirent* entry = ::readdir(folder))
        {
            const std::string name = entry->d_name;
            if (name.empty() || name[0] == '.')
                continue;
            titles.push_back(name);
        }
        ::closedir(folder);
    }
    std::sort(titles.begin(), titles.end());

    s32 written = 0;
    for (size_t i = static_cast<size_t>(offset); i < titles.size() && written < count; i++)
    {
        records[written]             = {};
        records[written].application_id = std::strtoull(titles[i].c_str(), nullptr, 16);
        records[written].last_event  = 1;
        records[written].last_updated = 1;
        written++;
    }
    if (out)
        *out = written;
    append("{\"t\":\"list-records\",\"offset\":" + number(static_cast<uint64_t>(offset)) +
           ",\"count\":" + number(static_cast<uint64_t>(written)) + "}");
    return 0;
}

Result nsDeleteApplicationEntity(u64 applicationId)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(applicationId));
    ::unlink((root() + "/records/" + text).c_str());
    append("{\"t\":\"record-delete\",\"title\":" + quoted(text) + "}");
    return 0;
}

// ------------------------------------------------------------------ ncm ---

Result ncmOpenContentStorage(NcmContentStorage* storage, NcmStorageId where)
{
    if (!fakelib::live())
        return MAKERESULT(Module_Libnx, 0x802);
    makeDirs(root() + "/placeholders");
    makeDirs(root() + "/contents");
    storage->s.handle = 5;
    append("{\"t\":\"open-storage\",\"storage\":" + number(static_cast<uint64_t>(where)) + "}");
    return 0;
}

void ncmContentStorageClose(NcmContentStorage* storage)
{
    if (storage)
        storage->s.handle = 0;
    append("{\"t\":\"close-storage\"}");
}

Result ncmContentStorageGeneratePlaceHolderId(NcmContentStorage* storage, NcmPlaceHolderId* out)
{
    (void)storage;
    // A fresh uuid per placeholder, as the console does: two attempts at the
    // same content get two placeholders
    static uint64_t counter = 0;
    counter++;
    std::memset(out, 0, sizeof(*out));
    const uint64_t stamp = static_cast<uint64_t>(::getpid());
    std::memcpy(out->uuid.uuid, &counter, 8);
    std::memcpy(out->uuid.uuid + 8, &stamp, 8);
    append("{\"t\":\"generate-placeholder\",\"ph\":" + quoted(idOf(out)) + "}");
    return 0;
}

Result ncmContentStorageCreatePlaceHolder(NcmContentStorage* storage, const NcmContentId* id,
    const NcmPlaceHolderId* placeholder, s64 size)
{
    (void)storage;
    const std::string where = placeholderPath(idOf(placeholder));

    std::FILE* file = std::fopen(where.c_str(), "wb");
    if (!file)
    {
        append("{\"t\":\"fail\",\"what\":\"create-placeholder\",\"id\":" + quoted(idOf(id)) + "}");
        return MAKERESULT(Module_Libnx, 0x803);
    }
    // Sparse: the size is reserved, the bytes arrive where they belong
    if (::truncate(where.c_str(), static_cast<off_t>(size)) != 0)
    {
        std::fclose(file);
        return MAKERESULT(Module_Libnx, 0x803);
    }
    std::fclose(file);

    append("{\"t\":\"create-placeholder\",\"id\":" + quoted(idOf(id)) + ",\"ph\":" + quoted(idOf(placeholder)) +
           ",\"size\":" + number(static_cast<uint64_t>(size)) + "}");
    return 0;
}

Result ncmContentStorageWritePlaceHolder(NcmContentStorage* storage, const NcmPlaceHolderId* placeholder, u64 offset,
    const void* data, size_t size)
{
    (void)storage;
    const std::string where = placeholderPath(idOf(placeholder));
    const uint64_t declared = fileSize(where);

    const int64_t failAt = setting("RELAY_FAKE_NCM_FAIL_WRITE_AT");
    if (failAt >= 0 && static_cast<uint64_t>(failAt) == offset)
    {
        append("{\"t\":\"fail\",\"what\":\"write\",\"ph\":" + quoted(idOf(placeholder)) + ",\"offset\":" + number(offset) +
               ",\"code\":\"0x00000E05\"}");
        return MAKERESULT(Module_Libnx, 0x805);
    }

    // Writing past the size the placeholder reserved is a bug on our side, and
    // the console answers it with an error rather than growing the file
    if (offset + size > declared)
    {
        append("{\"t\":\"fail\",\"what\":\"write-past-end\",\"ph\":" + quoted(idOf(placeholder)) + ",\"offset\":" +
               number(offset) + ",\"len\":" + number(size) + ",\"size\":" + number(declared) + "}");
        return MAKERESULT(Module_Libnx, 0x806);
    }

    const int fd = ::open(where.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return MAKERESULT(Module_Libnx, 0x803);

    const auto* bytes = static_cast<const unsigned char*>(data);
    size_t done       = 0;
    while (done < size)
    {
        const ssize_t wrote = ::pwrite(fd, bytes + done, size - done, static_cast<off_t>(offset + done));
        if (wrote <= 0)
        {
            ::close(fd);
            return MAKERESULT(Module_Libnx, 0x803);
        }
        done += static_cast<size_t>(wrote);
    }
    ::close(fd);

    jail().wrote += size;
    jail().total += size;
    append("{\"t\":\"write\",\"ph\":" + quoted(idOf(placeholder)) + ",\"offset\":" + number(offset) +
           ",\"len\":" + number(size) + "}");

    maybeDie(jail().wrote, declared);
    return 0;
}

Result ncmContentStorageRegister(NcmContentStorage* storage, const NcmContentId* id, const NcmPlaceHolderId* placeholder)
{
    (void)storage;
    const int64_t failAt = setting("RELAY_FAKE_NCM_FAIL_REGISTER");
    if (failAt >= 0 && jail().contents == failAt)
    {
        append("{\"t\":\"fail\",\"what\":\"register\",\"id\":" + quoted(idOf(id)) + ",\"code\":\"0x00000E07\"}");
        return MAKERESULT(Module_Libnx, 0x807);
    }

    const std::string from = placeholderPath(idOf(placeholder));
    const std::string to   = contentPath(idOf(id));
    const uint64_t size    = fileSize(from);
    if (::rename(from.c_str(), to.c_str()) != 0)
    {
        append("{\"t\":\"fail\",\"what\":\"register\",\"id\":" + quoted(idOf(id)) + "}");
        return MAKERESULT(Module_Libnx, 0x807);
    }

    jail().contents++;
    jail().wrote = 0;
    append("{\"t\":\"register\",\"id\":" + quoted(idOf(id)) + ",\"ph\":" + quoted(idOf(placeholder)) + ",\"bytes\":" +
           number(size) + ",\"sha256\":" + quoted(digestOf(to)) + "}");
    return 0;
}

Result ncmContentStorageDeletePlaceHolder(NcmContentStorage* storage, const NcmPlaceHolderId* placeholder)
{
    (void)storage;
    ::unlink(placeholderPath(idOf(placeholder)).c_str());
    append("{\"t\":\"delete-placeholder\",\"ph\":" + quoted(idOf(placeholder)) + "}");
    return 0;
}

Result ncmContentStorageDelete(NcmContentStorage* storage, const NcmContentId* id)
{
    (void)storage;
    ::unlink(contentPath(idOf(id)).c_str());
    append("{\"t\":\"delete-content\",\"id\":" + quoted(idOf(id)) + "}");
    return 0;
}

Result ncmContentStorageHas(NcmContentStorage* storage, bool* out, const NcmContentId* id)
{
    (void)storage;
    const bool here = exists(contentPath(idOf(id)));
    if (out)
        *out = here;
    append("{\"t\":\"has\",\"id\":" + quoted(idOf(id)) + ",\"present\":" + (here ? "1" : "0") + "}");
    return 0;
}

// ------------------------------------------------------- content meta db ---

Result ncmOpenContentMetaDatabase(NcmContentMetaDatabase* database, NcmStorageId where)
{
    if (!fakelib::live())
        return MAKERESULT(Module_Libnx, 0x802);
    makeDirs(root() + "/meta");
    database->s.handle = 6;
    append("{\"t\":\"open-db\",\"storage\":" + number(static_cast<uint64_t>(where)) + "}");
    return 0;
}

void ncmContentMetaDatabaseClose(NcmContentMetaDatabase* database)
{
    if (database)
        database->s.handle = 0;
    append("{\"t\":\"close-db\"}");
}

Result ncmContentMetaDatabaseSet(NcmContentMetaDatabase* database, const NcmContentMetaKey* key, const void* data, u64 size)
{
    (void)database;
    // Staged where a commit can find it: written beside the journal, durable
    // only at the commit — which is the moment install.cpp cares about
    makeDirs(root() + "/meta");
    const std::string where = root() + "/meta/" + metaKey(key) + ".staged";
    std::FILE* file         = std::fopen(where.c_str(), "wb");
    if (!file)
        return MAKERESULT(Module_Libnx, 0x803);
    std::fwrite(data, 1, static_cast<size_t>(size), file);
    std::fclose(file);

    const std::string digest = digestOf(where);
    append("{\"t\":\"meta-set\",\"key\":" + quoted(metaKey(key)) + ",\"bytes\":" + number(size) + ",\"sha256\":" +
           quoted(digest) + "}");
    return 0;
}

Result ncmContentMetaDatabaseGet(NcmContentMetaDatabase* database, const NcmContentMetaKey* key, u64* outSize, void* out,
    u64 outSize2)
{
    (void)database;
    const std::string where = root() + "/meta/" + metaKey(key) + ".staged";
    if (!exists(where))
        return MAKERESULT(Module_Libnx, 0x808);

    const uint64_t size = fileSize(where);
    if (outSize)
        *outSize = size;
    std::FILE* file = std::fopen(where.c_str(), "rb");
    if (!file)
        return MAKERESULT(Module_Libnx, 0x803);
    const size_t got = std::fread(out, 1, static_cast<size_t>(std::min<uint64_t>(size, outSize2)), file);
    std::fclose(file);
    append("{\"t\":\"meta-get\",\"key\":" + quoted(metaKey(key)) + ",\"bytes\":" + number(got) + "}");
    return 0;
}

Result ncmContentMetaDatabaseRemove(NcmContentMetaDatabase* database, const NcmContentMetaKey* key)
{
    (void)database;
    ::unlink((root() + "/meta/" + metaKey(key) + ".staged").c_str());
    ::unlink((root() + "/meta/" + metaKey(key) + ".bin").c_str());
    append("{\"t\":\"meta-remove\",\"key\":" + quoted(metaKey(key)) + "}");
    return 0;
}

Result ncmContentMetaDatabaseHas(NcmContentMetaDatabase* database, bool* out, const NcmContentMetaKey* key)
{
    (void)database;
    // Before a commit the console answers "no such entry": the staged blob is
    // not visible through the database's own questions
    const bool here = exists(root() + "/meta/" + metaKey(key) + ".bin");
    if (out)
        *out = here;
    append("{\"t\":\"meta-has\",\"key\":" + quoted(metaKey(key)) + ",\"present\":" + (here ? "1" : "0") + "}");
    return 0;
}

Result ncmContentMetaDatabaseGetSize(NcmContentMetaDatabase* database, u64* out, const NcmContentMetaKey* key)
{
    (void)database;
    const std::string where = root() + "/meta/" + metaKey(key) + ".bin";
    const uint64_t size     = fileSize(where);
    if (out)
        *out = size;
    append("{\"t\":\"meta-size\",\"key\":" + quoted(metaKey(key)) + ",\"exists\":" + (exists(where) ? "1" : "0") +
           ",\"size\":" + number(size) + "}");
    return 0;
}

Result ncmContentMetaDatabaseCommit(NcmContentMetaDatabase* database)
{
    (void)database;
    const int64_t fail = setting("RELAY_FAKE_NCM_FAIL_COMMIT");
    if (fail > 0)
    {
        append("{\"t\":\"fail\",\"what\":\"commit\",\"code\":\"0x00000E09\"}");
        return MAKERESULT(Module_Libnx, 0x809);
    }

    // Every staged entry becomes the entry: the rename is the commit
    const std::string folder = root() + "/meta";
    if (DIR* mine = ::opendir(folder.c_str()))
    {
        while (dirent* entry = ::readdir(mine))
        {
            const std::string name = entry->d_name;
            if (name.size() > 7 && name.compare(name.size() - 7, 7, ".staged") == 0)
            {
                const std::string staged = folder + "/" + name;
                ::rename(staged.c_str(), (staged.substr(0, staged.size() - 7) + ".bin").c_str());
            }
        }
        ::closedir(mine);
    }
    append("{\"t\":\"meta-commit\"}");
    return 0;
}

Result ncmContentMetaDatabaseGetLatestContentMetaKey(NcmContentMetaDatabase* database, NcmContentMetaKey* out, u64 id)
{
    (void)database;
    // The highest version the jail holds for the id: the entry the title will
    // be launched from
    const std::string folder = root() + "/meta";
    NcmContentMetaKey best   = {};
    bool found               = false;
    if (DIR* mine = ::opendir(folder.c_str()))
    {
        while (dirent* entry = ::readdir(mine))
        {
            const std::string name = entry->d_name;
            if (name.size() < 8 || name.compare(name.size() - 4, 4, ".bin") != 0)
                continue;
            unsigned long long got = 0;
            unsigned version       = 0;
            unsigned type          = 0;
            if (std::sscanf(name.c_str(), "%16llx-%8x-%2x", &got, &version, &type) != 3)
                continue;
            if (got != id)
                continue;
            if (!found || version > best.version)
            {
                best  = {};
                best.id      = got;
                best.version = version;
                best.type    = static_cast<u8>(type);
                found        = true;
            }
        }
        ::closedir(mine);
    }
    if (out)
        *out = best;
    append("{\"t\":\"meta-latest\",\"id\":\"" + [&]()
        {
            char text[32];
            std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(id));
            return std::string(text);
        }() + "\",\"found\":" + (found ? "1" : "0") + "}");
    return found ? 0 : MAKERESULT(Module_Libnx, 0x808);
}


Result ncmContentMetaDatabaseList(NcmContentMetaDatabase* database, s32* total, s32* written, NcmContentMetaKey* keys,
    s32 count, NcmContentMetaType type, u64 id, u64 idMin, u64 idMax, NcmContentInstallType installType)
{
    (void)database;
    (void)idMin;
    (void)idMax;
    (void)installType;

    std::vector<NcmContentMetaKey> found;
    const std::string folder = root() + "/meta";
    if (DIR* mine = ::opendir(folder.c_str()))
    {
        while (dirent* entry = ::readdir(mine))
        {
            const std::string name = entry->d_name;
            if (name.size() < 8 || name.compare(name.size() - 4, 4, ".bin") != 0)
                continue;
            unsigned long long got = 0;
            unsigned version       = 0;
            unsigned kind          = 0;
            if (std::sscanf(name.c_str(), "%16llx-%8x-%2x", &got, &version, &kind) != 3)
                continue;
            // Asked by the game: its update and its add-ons are its own too
            if (id != 0 && got != id && (got & ~0x1FFFull) != id)
                continue;
            if (static_cast<u8>(kind) != static_cast<u8>(type))
                continue;
            NcmContentMetaKey key = {};
            key.id                = got;
            key.version           = version;
            key.type              = static_cast<u8>(kind);
            found.push_back(key);
        }
        ::closedir(mine);
    }

    s32 held = 0;
    for (const NcmContentMetaKey& key : found)
        if (held < count)
            keys[held++] = key;
    if (total)
        *total = static_cast<s32>(found.size());
    if (written)
        *written = held;
    append("{\"t\":\"meta-list\",\"type\":" + number(type) + ",\"count\":" + number(held) + "}");
    return 0;
}

Result ncmContentMetaDatabaseListApplication(NcmContentMetaDatabase* database, s32* total, s32* written,
    NcmApplicationContentMetaKey* keys, s32 count, NcmContentMetaType type)
{
    std::vector<NcmContentMetaKey> found;
    s32 held = 0;
    ncmContentMetaDatabaseList(database, nullptr, nullptr, nullptr, 0, type, 0, 0, UINT64_MAX,
        NcmContentInstallType_Full);

    const std::string folder = root() + "/meta";
    if (DIR* mine = ::opendir(folder.c_str()))
    {
        while (dirent* entry = ::readdir(mine))
        {
            const std::string name = entry->d_name;
            if (name.size() < 8 || name.compare(name.size() - 4, 4, ".bin") != 0)
                continue;
            unsigned long long id  = 0;
            unsigned version       = 0;
            unsigned kind          = 0;
            if (std::sscanf(name.c_str(), "%16llx-%8x-%2x", &id, &version, &kind) != 3)
                continue;
            if (static_cast<u8>(kind) != static_cast<u8>(type))
                continue;
            if (held < count)
            {
                keys[held].key            = {};
                keys[held].key.id         = id;
                keys[held].key.version    = version;
                keys[held].key.type       = static_cast<u8>(kind);
                keys[held].application_id = id;
                held++;
            }
            found.push_back({});
        }
        ::closedir(mine);
    }

    if (total)
        *total = static_cast<s32>(found.size());
    if (written)
        *written = held;
    append("{\"t\":\"meta-list-application\",\"count\":" + number(held) + "}");
    return 0;
}

Result ncmContentMetaDatabaseListContentInfo(NcmContentMetaDatabase* database, s32* written, NcmContentInfo* info,
    s32 count, const NcmContentMetaKey* key, s32 start)
{
    (void)database;
    (void)info;
    (void)count;
    (void)key;
    (void)start;
    if (written)
        *written = 0;
    return 0;
}
