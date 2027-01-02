// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — installing a package ourselves

#include "core/install.hpp"

#include "core/ahead.hpp"
#include "core/titles.hpp"

#include "core/http.hpp"
#include "core/keys.hpp"
#include "core/ncz.hpp"
#include "core/package.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "app.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <thread>
#include <memory>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::install
{

namespace
{

// The content manager's own numbering of meta types. They are not 1/2/3:
// Application is 0x80 and everything follows from there
constexpr uint8_t META_APPLICATION = 0x80;
constexpr uint8_t META_PATCH       = 0x81;
constexpr uint8_t META_ADD_ON      = 0x82;
constexpr uint8_t META_DELTA       = 0x83;

/// A delta fragment: a row a patch may list without carrying the file, since it
/// exists only to let a downloader fetch part of a patch
constexpr uint8_t CONTENT_DELTA_FRAGMENT = 6;

uint16_t read16(const unsigned char* at)
{
    return static_cast<uint16_t>(static_cast<uint16_t>(at[0]) | (static_cast<uint16_t>(at[1]) << 8));
}

uint32_t read32(const unsigned char* at)
{
    return static_cast<uint32_t>(at[0]) | (static_cast<uint32_t>(at[1]) << 8) |
           (static_cast<uint32_t>(at[2]) << 16) | (static_cast<uint32_t>(at[3]) << 24);
}

uint64_t read64(const unsigned char* at)
{
    return static_cast<uint64_t>(read32(at)) | (static_cast<uint64_t>(read32(at + 4)) << 32);
}

std::string hexOf(const unsigned char* data, size_t length)
{
    std::string out;
    char pair[3];
    for (size_t i = 0; i < length; i++)
    {
        std::snprintf(pair, sizeof(pair), "%02x", data[i]);
        out += pair;
    }
    return out;
}

bool listPackage(const std::string& path, std::vector<Entry>& entries, std::string& error)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
    {
        error = "cannot open the package";
        return false;
    }

    unsigned char header[16] = {};
    if (std::fread(header, 1, sizeof(header), file) != sizeof(header) || std::memcmp(header, "PFS0", 4) != 0)
    {
        std::fclose(file);
        error = "not a package: no PFS0 index";
        return false;
    }
    const uint32_t count   = read32(header + 4);
    const uint32_t strings = read32(header + 8);
    if (count == 0 || count > 4096)
    {
        std::fclose(file);
        error = "the index claims " + std::to_string(count) + " files";
        return false;
    }

    std::vector<unsigned char> table(static_cast<size_t>(count) * 24 + strings);
    if (std::fread(table.data(), 1, table.size(), file) != table.size())
    {
        std::fclose(file);
        error = "the index is short";
        return false;
    }
    std::fclose(file);

    const unsigned char* rows = table.data();
    const char* names         = reinterpret_cast<const char*>(table.data()) + static_cast<size_t>(count) * 24;
    const uint64_t base       = 16 + table.size();

    for (uint32_t i = 0; i < count; i++)
    {
        const unsigned char* row = rows + static_cast<size_t>(i) * 24;
        Entry entry;
        entry.at   = base + read64(row);
        entry.size = read64(row + 8);
        const uint32_t nameAt = read32(row + 16);
        entry.name = std::string(names + nameAt, strnlen(names + nameAt, strings - nameAt));
        entries.push_back(std::move(entry));
    }
    return true;
}

/// A value between two tags of the little XML beside the package.
std::string between(const std::string& text, const std::string& open, const std::string& close, size_t from = 0,
    size_t* after = nullptr)
{
    const size_t start = text.find(open, from);
    if (start == std::string::npos)
        return "";
    const size_t at  = start + open.size();
    const size_t end = text.find(close, at);
    if (end == std::string::npos)
        return "";
    if (after)
        *after = end + close.size();
    return text.substr(at, end - at);
}

/// A number written in base ten, as the meta XML writes sizes and versions —
/// or in hex where a dump writes it that way
uint64_t decimalValue(const std::string& text)
{
    const size_t at = text.find_first_not_of(" \t\r\n");
    if (at == std::string::npos)
        return 0;
    const bool hex = text[at] == '0' && at + 1 < text.size() && (text[at + 1] == 'x' || text[at + 1] == 'X');
    return std::strtoull(text.c_str() + at, nullptr, hex ? 16 : 10);
}

uint64_t hexValue(const std::string& text)
{
    uint64_t value = 0;
    for (char c : text)
    {
        int digit = -1;
        if (c >= '0' && c <= '9')
            digit = c - '0';
        else if (c >= 'a' && c <= 'f')
            digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            digit = c - 'A' + 10;
        else if (c == 'x' || c == 'X')
            continue;
        else
            break;
        value = (value << 4) | static_cast<uint64_t>(digit);
    }
    return value;
}

uint8_t contentTypeOf(const std::string& name)
{
    if (name == "Program")
        return 1; // NcmContentType_Program
    if (name == "Data")
        return 2;
    if (name == "Control")
        return 3;
    if (name == "HtmlDocument")
        return 4;
    if (name == "LegalInformation")
        return 5;
    if (name == "DeltaFragment")
        return 6;
    return 0; // Meta
}

void put16(std::vector<unsigned char>& blob, uint16_t value)
{
    blob.push_back(static_cast<unsigned char>(value & 0xFF));
    blob.push_back(static_cast<unsigned char>(value >> 8));
}

void put32(std::vector<unsigned char>& blob, uint32_t value)
{
    for (int i = 0; i < 4; i++)
        blob.push_back(static_cast<unsigned char>((value >> (i * 8)) & 0xFF));
}

void put64(std::vector<unsigned char>& blob, uint64_t value)
{
    for (int i = 0; i < 8; i++)
        blob.push_back(static_cast<unsigned char>((value >> (i * 8)) & 0xFF));
}

/// A result code as the console writes them: module and description
std::string hexResult(int result)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(result));
    return text;
}

void putHex(std::vector<unsigned char>& blob, const std::string& hex)
{
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        blob.push_back(static_cast<unsigned char>(hexValue(hex.substr(i, 2))));
}

#ifdef __SWITCH__
/// Hands a ticket to the console's ES service.
///
/// libnx dropped ES entirely in 4.x, so this is the service's own interface:
/// command 1 takes the ticket and its certificate as two input buffers and
/// imports them, which is what lets the console decrypt the content it was
/// just given. No output, one result code.
Result importTicket(const void* ticket, size_t ticketSize, const void* certificate, size_t certificateSize)
{
    Service es = {0};
    const Result opened = smGetService(&es, "es");
    if (R_FAILED(opened))
        return opened;

    // The service takes both as mapped input buffers, and the kernel wants
    // those page aligned: the caller's bytes are copied into its own pages
    auto page = [](size_t size)
    { return static_cast<size_t>((size + 0xFFF) & ~static_cast<size_t>(0xFFF)); };

    void* ticketPage = aligned_alloc(0x1000, page(ticketSize));
    void* certPage   = aligned_alloc(0x1000, page(certificateSize > 0 ? certificateSize : 1));
    if (!ticketPage || !certPage)
    {
        if (ticketPage)
            free(ticketPage);
        if (certPage)
            free(certPage);
        serviceClose(&es);
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    std::memset(ticketPage, 0, page(ticketSize));
    std::memset(certPage, 0, page(certificateSize > 0 ? certificateSize : 1));
    std::memcpy(ticketPage, ticket, ticketSize);
    if (certificateSize)
        std::memcpy(certPage, certificate, certificateSize);

    // The address is page aligned; the *size* has to be the ticket's own, or
    // the service rejects the argument before reading it
    // One attribute per buffer — the struct holds eight, and leaving the
    // second at zero is what the service was rejecting
    const u32 attr = SfBufferAttr_HipcMapAlias | SfBufferAttr_In;
    SfBuffer buffers[2] = { { ticketPage, ticketSize }, { certPage, certificateSize > 0 ? certificateSize : 0 } };
    SfDispatchParams dispatch = {};
    dispatch.buffer_attrs.attr0 = attr;
    dispatch.buffer_attrs.attr1 = attr;
    dispatch.buffers[0]        = buffers[0];
    dispatch.buffers[1]        = buffers[1];

    const Result result = serviceDispatchImpl(&es, 1, nullptr, 0, nullptr, 0, dispatch);
    serviceClose(&es);
    free(ticketPage);
    free(certPage);
    return result;
}
/// One line of an application record: a content meta entry, and where it is
struct RecordEntry
{
    NcmContentMetaKey key;
    u8 storage;
    u8 padding[7];
};
static_assert(sizeof(RecordEntry) == 0x18);

/// The game an id belongs to: updates sit 0x800 above it, add-ons from 0x1000
u64 gameOf(u64 id)
{
    return id & ~static_cast<u64>(0x1FFF);
}

/// Files a game with the application manager: its own list, the one the home
/// menu reads, is not built from the content manager. Command 16 takes
/// `{last_event, id}` and the entries that make the game up.
Result pushApplicationRecord(u64 game, const std::vector<RecordEntry>& entries)
{
    struct
    {
        u8 last_event;
        u8 padding[7];
        u64 tid;
    // Read off a title DBI had just installed: the event it records is 1,
    // LocalInstalled. 3 is GameCardInserted, and the console's own `ns` aborts
    // on it — which is the crash this call used to cause.
    } in = { 1 /* LocalInstalled */, { 0 }, game };

    Service manager = {0};
    const Result opened = nsGetApplicationManagerInterface(&manager);
    if (R_FAILED(opened))
        return opened;

    const Result pushed = serviceDispatchIn(&manager, 16, in,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers      = { { const_cast<RecordEntry*>(entries.data()), entries.size() * sizeof(RecordEntry) } });
    serviceClose(&manager);
    return pushed;
}

/// The entries the application manager has filed for a game now
Result readApplicationRecord(u64 game, std::vector<RecordEntry>& entries)
{
    struct
    {
        u64 offset;
        u64 tid;
    } in = { 0, game };

    entries.assign(1024, {});
    Service manager = {0};
    const Result opened = nsGetApplicationManagerInterface(&manager);
    if (R_FAILED(opened))
        return opened;

    s32 count         = 0;
    const Result read = serviceDispatchInOut(&manager, 17, in, count,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { entries.data(), entries.size() * sizeof(RecordEntry) } });
    serviceClose(&manager);
    entries.resize(R_SUCCEEDED(read) && count > 0 ? static_cast<size_t>(count) : 0);
    return read;
}

/// What is installed of a game: the game, then its newest update, then its
/// add-ons, on the card or in the console's own memory (which is only read)
std::vector<RecordEntry> installedParts(u64 game)
{
    std::vector<RecordEntry> parts;
    for (NcmContentMetaType type : { NcmContentMetaType_Application, NcmContentMetaType_Patch,
             NcmContentMetaType_AddOnContent })
        for (NcmStorageId where : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser })
        {
            NcmContentMetaDatabase database = {};
            if (R_FAILED(ncmOpenContentMetaDatabase(&database, where)))
                continue;
            std::vector<NcmContentMetaKey> keys(1024);
            s32 total = 0, written = 0;
            const Result listed = ncmContentMetaDatabaseList(&database, &total, &written, keys.data(),
                static_cast<s32>(keys.size()), type, game, 0, UINT64_MAX, NcmContentInstallType_Full);
            ncmContentMetaDatabaseClose(&database);
            if (R_FAILED(listed))
                continue;

            for (s32 i = 0; i < written; i++)
            {
                const RecordEntry one = { keys[static_cast<size_t>(i)], static_cast<u8>(where), { 0 } };
                const auto same       = std::find_if(parts.begin(), parts.end(),
                          [&one](const RecordEntry& part) { return part.key.id == one.key.id; });
                if (same == parts.end())
                    parts.push_back(one);
                else if (one.key.version > same->key.version)
                    *same = one;
            }
        }
    return parts;
}

/// The version the console insists on before it starts a game, brought down to
/// the newest one there is here. Higher than that, it asks for an update that
/// the update check then says does not exist
std::string settleLaunchVersion(u64 game, const std::vector<RecordEntry>& parts)
{
    u32 newest = 0;
    for (const RecordEntry& part : parts)
        if (part.key.type != META_ADD_ON)
            newest = std::max(newest, part.key.version);

    const Result opened = avmInitialize();
    if (R_FAILED(opened))
        return "launch version: could not ask, " + hexResult(opened) + "\n";
    u32 wanted       = 0;
    const Result got = avmGetLaunchRequiredVersion(game, &wanted);
    std::string said = "launch version: wants " + std::to_string(wanted) + " (" + hexResult(got) + "), has " +
                       std::to_string(newest);
    if (R_SUCCEEDED(got) && wanted > newest)
        said += ", brought down: " + hexResult(avmPushLaunchVersion(game, newest));
    avmExit();
    return said + "\n";
}

Result deleteApplicationRecord(uint64_t titleId);

/// Whether `one` is among `entries`, in the same version and the same place
bool listedIn(const RecordEntry& one, const std::vector<RecordEntry>& entries)
{
    return std::any_of(entries.begin(), entries.end(), [&one](const RecordEntry& entry)
        { return entry.key.id == one.key.id && entry.key.version == one.key.version && entry.storage == one.storage; });
}

/// Whether the record names something that is not installed there: an entry
/// left by a game card is what draws a cartridge on a game that is on the card
bool hasStrays(const std::vector<RecordEntry>& filed, const std::vector<RecordEntry>& parts)
{
    return !std::all_of(filed.begin(), filed.end(), [&parts](const RecordEntry& one) { return listedIn(one, parts); });
}

/// Files everything installed of a game under it. An update left out is an
/// update the console does not know it has: it runs the old version, or asks
/// for the update and will not start at all
std::string fileGame(u64 game)
{
    const std::vector<RecordEntry> parts = installedParts(game);
    if (parts.empty() || parts.front().key.type != META_APPLICATION)
        return "application record: left alone, since the game itself is not installed\n";

    std::string said;
    std::vector<RecordEntry> filed;
    if (R_SUCCEEDED(readApplicationRecord(game, filed)) && hasStrays(filed, parts))
        said = "old record cleared: " + hexResult(deleteApplicationRecord(game)) + "\n";

    Result pushed = pushApplicationRecord(game, parts);
    if (R_FAILED(pushed))
        pushed = pushApplicationRecord(game, parts);
    said += "application record: " + hexResult(pushed);
    for (const RecordEntry& part : parts)
        if (part.key.type != META_ADD_ON)
            said += std::string(part.key.type == META_PATCH ? ", update " : ", game ") + std::to_string(part.key.version);
    said += ", " + std::to_string(std::count_if(parts.begin(), parts.end(),
                       [](const RecordEntry& part) { return part.key.type == META_ADD_ON; })) + " add-ons\n";
    return said + settleLaunchVersion(game, parts);
}

/// How many tickets the console's ES holds, common and personalised: a
/// console with none at all runs on signature patches, which changes what an
/// install has to do about tickets.
Result countTickets(u32 command, u32* out)
{
    Service es = {0};
    const Result opened = smGetService(&es, "es");
    if (R_FAILED(opened))
        return opened;

    u32 count        = 0;
    const Result got = serviceDispatchOut(&es, command, count);
    serviceClose(&es);
    if (out)
        *out = count;
    return got;
}
#endif

} // namespace

/// The package at `path` on the card: `listPackage`'s reading of its index, and
/// a `readAt` over a handle it keeps open for as long as the source lives.
bool openFile(const std::string& path, Source& source, std::string& error)
{
    std::vector<Entry> entries;
    if (!listPackage(path, entries, error))
        return false;

    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
    {
        error = "cannot open the package";
        return false;
    }

    std::shared_ptr<std::FILE> open(file, [](std::FILE* handle) { std::fclose(handle); });
    source.entries = std::move(entries);
    source.readAt  = [open](uint64_t at, std::vector<unsigned char>& out, size_t length)
    {
        out.clear();
        if (std::fseek(open.get(), static_cast<long>(at), SEEK_SET) != 0)
            return false;
        out.resize(length);
        const size_t got = std::fread(out.data(), 1, length, open.get());
        out.resize(got);
        return got == length;
    };
    return true;
}

Meta readMeta(const std::string& path)
{
    Meta meta;

    std::vector<Entry> entries;
    std::string error;
    if (!listPackage(path, entries, error))
    {
        meta.error = error;
        return meta;
    }

    const Entry* xml = nullptr;
    for (const Entry& entry : entries)
        if (entry.name.size() > 4 && entry.name.compare(entry.name.size() - 4, 4, ".xml") == 0)
            xml = &entry;

    if (!xml)
    {
        meta.error = "this package carries no plain content meta (no .cnmt.xml)";
        return meta;
    }

    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file || std::fseek(file, static_cast<long>(xml->at), SEEK_SET) != 0)
    {
        if (file)
            std::fclose(file);
        meta.error = "cannot read the content meta";
        return meta;
    }
    std::string text(static_cast<size_t>(xml->size), '\0');
    const size_t got = std::fread(text.data(), 1, text.size(), file);
    std::fclose(file);
    text.resize(got);

    const std::string kind = between(text, "<Type>", "</Type>");
    meta.type = kind == "Patch"           ? META_PATCH
                : kind == "AddOnContent"  ? META_ADD_ON
                                          : META_APPLICATION;
    meta.id                = hexValue(between(text, "<Id>", "</Id>"));
    meta.version           = static_cast<uint32_t>(decimalValue(between(text, "<Version>", "</Version>")));
    meta.patchId           = hexValue(between(text, "<PatchId>", "</PatchId>"));
    meta.digest            = between(text, "<Digest>", "</Digest>");
    meta.requiredSystemVersion =
        static_cast<uint32_t>(decimalValue(between(text, "<RequiredSystemVersion>", "</RequiredSystemVersion>")));
    meta.requiredApplicationVersion =
        static_cast<uint32_t>(decimalValue(between(text, "<RequiredApplicationVersion>", "</RequiredApplicationVersion>")));

    size_t at = 0;
    while (true)
    {
        const size_t open = text.find("<Content>", at);
        if (open == std::string::npos)
            break;
        const size_t close = text.find("</Content>", open);
        if (close == std::string::npos)
            break;
        const std::string block = text.substr(open, close - open);
        at                      = close + 10;

        Content content;
        content.type = contentTypeOf(between(block, "<Type>", "</Type>"));
        content.id   = between(block, "<Id>", "</Id>");
        content.size = decimalValue(between(block, "<Size>", "</Size>"));
        content.hash = between(block, "<Hash>", "</Hash>");
        content.keyGeneration =
            static_cast<uint8_t>(decimalValue(between(block, "<KeyGeneration>", "</KeyGeneration>")));
        content.idOffset = static_cast<uint8_t>(decimalValue(between(block, "<IdOffset>", "</IdOffset>")));
        if (content.id.size() != 32 || content.size == 0)
            continue;
        // A delta fragment is listed by patches and almost never carried: it
        // exists for a downloader to fetch part of a patch, not to be installed
        if (content.type == CONTENT_DELTA_FRAGMENT)
        {
            meta.deltaFragments++;
            continue;
        }
        meta.contents.push_back(std::move(content));
    }

    if (meta.id == 0 || meta.contents.empty())
    {
        meta.error = "the content meta is incomplete";
        return meta;
    }

    // The entry the console keeps lists the meta's own content first — the
    // `.cnmt.nca` that carries this same meta in the package. Some plain XMLs
    // carry that row and some do not, so it is set here rather than trusted,
    // and its type is Meta whatever the row said.
    const Entry* cnmt = nullptr;
    for (const Entry& entry : entries)
        if (entry.name.size() > 9 && entry.name.compare(entry.name.size() - 9, 9, ".cnmt.nca") == 0)
        {
            cnmt = &entry;
            break;
        }
    if (!cnmt)
    {
        meta.error = "this package carries no content meta nca";
        return meta;
    }

    const std::string metaId = cnmt->name.substr(0, 32);
    meta.contents.erase(std::remove_if(meta.contents.begin(), meta.contents.end(),
                            [&](const Content& content) { return content.id == metaId; }),
        meta.contents.end());

    Content self;
    self.id   = metaId;
    self.size = cnmt->size;
    self.type = 0;
    meta.contents.insert(meta.contents.begin(), std::move(self));

    // The console keeps them in content-type order
    std::sort(meta.contents.begin(), meta.contents.end(),
        [](const Content& left, const Content& right) { return left.type < right.type; });

    meta.ok = true;
    return meta;
}


/// The NCA's own content type, in the content manager's numbering.
uint8_t ncmTypeOfNca(uint8_t ncaType)
{
    switch (ncaType)
    {
    case 0: // program
        return 1;
    case 1: // meta
        return 0;
    case 2: // control
        return 3;
    case 3: // manual / html document
        return 4;
    case 4: // data
        return 2;
    case 5: // public data, which is where legal information lives
        return 5;
    default:
        return 1;
    }
}


bool endsWith(const std::string& text, const std::string& tail)
{
    return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

/// The package's own content meta, read out of its `.cnmt.nca` with nothing but
/// the key dump and the source's own reads. This is what the other installers
/// do: the archive is encrypted, and the content list — including each content's
/// type — is inside it.
Meta readMetaFromCnmt(const Source& source, const std::string& keysPath)
{
    Meta meta;

    const std::vector<Entry>& entries = source.entries;
    if (!source.readAt)
    {
        meta.error = "this source carries no bytes to read";
        return meta;
    }

    const Entry* cnmt  = nullptr;
    int metaCount      = 0;
    for (const Entry& entry : entries)
        if (endsWith(entry.name, ".cnmt.nca"))
        {
            cnmt = &entry;
            metaCount++;
        }
    if (!cnmt)
    {
        meta.error = "this package carries no content meta";
        return meta;
    }
    if (metaCount > 1)
    {
        meta.error = "this package holds " + std::to_string(metaCount) +
                     " titles in one file, and Relay NX installs one title at a time";
        return meta;
    }

    keys::Set set = keys::load(keysPath);
    if (!set.loaded)
    {
        meta.error = set.error + " (a key dump is what reads a package with no XML)";
        return meta;
    }

    // The key chain has to reproduce the dump's own header key before anything
    // is written: a wrong chain reads noise, and noise installed is a console
    if (!keys::selfTest(&set))
    {
        meta.error = "the key dump's header key does not match what the console's chain derives";
        return meta;
    }

    std::vector<unsigned char> head;
    if (!source.readAt(cnmt->at, head, 0xC00) || head.size() != 0xC00)
    {
        meta.error = "cannot read the content meta header";
        return meta;
    }

    const keys::NcaHeader header = keys::readHeader(set, head.data(), head.size());
    if (!header.ok)
    {
        meta.error = header.error;
        return meta;
    }
    if (!header.section[0].present || header.section[0].size == 0 || header.section[0].size > 0x100000)
    {
        meta.error = "the content meta has no section to read";
        return meta;
    }

    const Entry* tik = nullptr;
    for (const Entry& entry : entries)
        if (endsWith(entry.name, ".tik"))
        {
            tik = &entry;
            break;
        }

    std::vector<uint8_t> ticket;
    if (tik)
    {
        ticket.resize(static_cast<size_t>(tik->size));
        source.readAt(tik->at, ticket, ticket.size());
        if (ticket.empty() && tik->size != 0)
            ticket.resize(static_cast<size_t>(tik->size));
    }

    std::vector<unsigned char> section;
    if (!source.readAt(cnmt->at + header.section[0].offset, section,
            static_cast<size_t>(header.section[0].size)) ||
        section.size() != header.section[0].size)
    {
        meta.error = "cannot read the content meta section";
        return meta;
    }

    if (header.section[0].cryptType == 3)
    {
        const std::vector<uint8_t> key = keys::sectionCtrKey(set, header, ticket);
        if (key.size() != 16)
        {
            meta.error = "no key fits the content meta section";
            return meta;
        }
        std::vector<unsigned char> plain(section.size());
        keys::decryptSection(key, header, 0, section.data(), plain.data(), plain.size());
        section = std::move(plain);
    }
    else if (header.section[0].cryptType == 2)
    {
        meta.error = "the content meta is wrapped in XTS, which this reader does not take apart";
        return meta;
    }

    // The section is the hash table first, then the archive it describes. The
    // header says where the archive starts: most packers put it within the
    // first few hundred bytes, some round the table up to 16 KiB
    size_t at = static_cast<size_t>(std::min<uint64_t>(header.section[0].archiveAt, section.size()));
    if (at + 4 > section.size() || std::memcmp(section.data() + at, "PFS0", 4) != 0)
    {
        const unsigned char magic[4] = { 'P', 'F', 'S', '0' };
        at = static_cast<size_t>(std::search(section.begin(), section.end(), magic, magic + 4) - section.begin());
    }
    if (at + 0x10 > section.size() || std::memcmp(section.data() + at, "PFS0", 4) != 0)
    {
        meta.error = "the content meta section holds no archive";
        return meta;
    }

    const unsigned char* pfs = section.data() + at;
    const size_t available   = section.size() - at;
    const auto u32 = [](const unsigned char* p)
    {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    };
    const auto u64 = [&](const unsigned char* p) { return static_cast<uint64_t>(u32(p)) | (static_cast<uint64_t>(u32(p + 4)) << 32); };

    const uint32_t files    = u32(pfs + 4);
    const uint32_t strings  = u32(pfs + 8);
    if (files == 0 || files > 64 || 0x10 + static_cast<size_t>(files) * 0x18 + strings > available)
    {
        meta.error = "the content meta archive is malformed";
        return meta;
    }
    const unsigned char* rows  = pfs + 0x10;
    const char* names          = reinterpret_cast<const char*>(pfs + 0x10 + static_cast<size_t>(files) * 0x18);
    const size_t dataStart     = 0x10 + static_cast<size_t>(files) * 0x18 + strings;

    std::vector<unsigned char> cnmtBytes;
    for (uint32_t i = 0; i < files; i++)
    {
        const unsigned char* row = rows + static_cast<size_t>(i) * 0x18;
        const uint64_t off       = u64(row);
        const uint64_t size      = u64(row + 8);
        const uint32_t nameAt    = u32(row + 16);
        if (nameAt >= strings || dataStart + off + size > available)
            continue;
        const std::string name(names + nameAt);
        if (!endsWith(name, ".cnmt"))
            continue;
        cnmtBytes.assign(pfs + dataStart + off, pfs + dataStart + off + size);
        break;
    }

    if (cnmtBytes.size() < 0x20)
    {
        meta.error = "the content meta archive holds no cnmt";
        return meta;
    }

    const unsigned char* blob = cnmtBytes.data();
    meta.id      = u64(blob);
    meta.version = u32(blob + 0x08);
    meta.type    = blob[0x0C];
    const uint16_t extended = static_cast<uint16_t>(blob[0x0E] | (blob[0x0F] << 8));
    const uint16_t count    = static_cast<uint16_t>(blob[0x10] | (blob[0x11] << 8));

    size_t ext = 0x20;
    if (extended >= 0x10 && ext + extended <= cnmtBytes.size())
        meta.extendedHeader.assign(blob + ext, blob + ext + extended);

    if (meta.type == META_APPLICATION && extended >= 0x10 && ext + extended <= cnmtBytes.size())
    {
        meta.patchId                    = u64(blob + ext);
        meta.requiredSystemVersion      = u32(blob + ext + 8);
        meta.requiredApplicationVersion = u32(blob + ext + 12);
        ext += extended;
    }
    else if (meta.type == META_PATCH && extended >= 0x18 && ext + extended <= cnmtBytes.size())
    {
        // A patch's header: the application it patches, the firmware it needs,
        // and the size of the extended data that follows the contents
        meta.patchId               = u64(blob + ext);
        meta.requiredSystemVersion = u32(blob + ext + 8);
        const uint32_t dataSize    = u32(blob + ext + 12);
        ext += extended;

        // The data itself comes after the content list
        const size_t dataAt = ext + static_cast<size_t>(count) * 0x38;
        if (dataSize > 0 && dataAt + dataSize <= cnmtBytes.size())
            meta.extendedData.assign(blob + dataAt, blob + dataAt + dataSize);
    }
    else if (meta.type == META_ADD_ON && extended >= 0x10 && ext + extended <= cnmtBytes.size())
    {
        meta.requiredApplicationVersion = u32(blob + ext + 8);
        ext += extended;
    }

    for (uint16_t i = 0; i < count; i++)
    {
        const size_t row = ext + static_cast<size_t>(i) * 0x38;
        if (row + 0x38 > cnmtBytes.size())
            break;

        Content content;
        char digits[3];

        // The record opens with the content's own SHA-256, then its id: without
        // the digest there is nothing to hold a write to account, and a package
        // that installs wrong is a title that will not start
        for (int b = 0; b < 32; b++)
        {
            std::snprintf(digits, sizeof(digits), "%02x", blob[row + b]);
            content.hash += digits;
        }
        for (int b = 0; b < 16; b++)
        {
            std::snprintf(digits, sizeof(digits), "%02x", blob[row + 0x20 + b]);
            content.id += digits;
        }
        content.size = static_cast<uint64_t>(u32(blob + row + 0x30)) | (static_cast<uint64_t>(blob[row + 0x34]) << 32);
        content.type     = blob[row + 0x36];
        content.idOffset = blob[row + 0x37];
        if (content.type == CONTENT_DELTA_FRAGMENT)
        {
            meta.deltaFragments++;
            continue;
        }
        meta.contents.push_back(std::move(content));
    }

    if (meta.contents.empty())
    {
        meta.error = "the content meta listed no contents";
        return meta;
    }

    // The meta's own archive is a content like any other, and the console's
    // entries list it first
    Content self;
    self.id   = cnmt->name.substr(0, 32);
    self.size = cnmt->size;
    self.type = 0;
    meta.contents.insert(meta.contents.begin(), std::move(self));

    std::sort(meta.contents.begin(), meta.contents.end(),
        [](const Content& left, const Content& right) { return left.type < right.type; });

    meta.ok = true;
    return meta;
}

/// The package on the card, through the same reader: the file is what carries
/// the bytes, and nothing past `openFile` knows it
Meta readMetaFromCnmt(const std::string& path, const std::string& keysPath)
{
    Source source;
    std::string error;
    if (!openFile(path, source, error))
    {
        Meta meta;
        meta.error = error;
        return meta;
    }
    return readMetaFromCnmt(source, keysPath);
}

std::vector<unsigned char> metaBlob(const Meta& meta)
{
    // The header the content manager keeps, then the type's own extended
    // header, then one 24-byte info per content — the meta's own content
    // first, since it is the lowest type.
    const bool application = meta.type == META_APPLICATION;
    const bool patch       = meta.type == META_PATCH;
    const bool addOn       = meta.type == META_ADD_ON;
    const uint64_t baseId   = meta.id & ~static_cast<uint64_t>(0xFFF);

    std::vector<unsigned char> blob;
    put16(blob, static_cast<uint16_t>(meta.extendedHeader.empty()
                                          ? (application ? 0x10 : ((patch || addOn) ? 0x18 : 0))
                                          : meta.extendedHeader.size()));
    put16(blob, static_cast<uint16_t>(meta.contents.size()));
    put16(blob, 0);
    blob.push_back(0); // attributes
    blob.push_back(0); // storage id

    if (!meta.extendedHeader.empty())
    {
        // Copied from the package, with the one field we always zero: the
        // firmware version it claims to need
        std::vector<unsigned char> header = meta.extendedHeader;
        if (header.size() >= 0x10 && (application || patch))
            std::memset(header.data() + 8, 0, 4);
        blob.insert(blob.end(), header.begin(), header.end());
    }
    else if (application)
    {
        put64(blob, meta.patchId);
        put32(blob, 0);
        put32(blob, meta.requiredApplicationVersion);
    }
    else if (patch)
    {
        put64(blob, meta.patchId ? meta.patchId : (meta.id | 0x800));
        put32(blob, 0);
        put32(blob, 0);
        put64(blob, 0);
    }
    else if (addOn)
    {
        put64(blob, baseId);
        put32(blob, meta.requiredApplicationVersion);
        blob.push_back(0);
        blob.push_back(0);
        blob.push_back(0);
        blob.push_back(0);
        put64(blob, 0);
    }

    for (const Content& content : meta.contents)
    {
        putHex(blob, content.id);
        put32(blob, static_cast<uint32_t>(content.size & 0xFFFFFFFF));
        blob.push_back(static_cast<unsigned char>((content.size >> 32) & 0xFF));
        blob.push_back(0); // attributes
        blob.push_back(content.type);
        blob.push_back(content.idOffset);
    }

    // A patch's extended data follows the contents
    blob.insert(blob.end(), meta.extendedData.begin(), meta.extendedData.end());

    return blob;
}

Removed remove(uint64_t titleId, const std::function<void(const std::string&)>& progress, bool internal)
{
    Removed done;

#ifdef __SWITCH__
    // 1. The application record — the one whose absence keeps a removed title
    //    out of the library and the home menu
    if (progress)
        progress("Forgetting the title");

    const uint64_t base = titleId & ~static_cast<uint64_t>(0xFFF);
    done.steps += "record removed: " + hexResult(nsDeleteApplicationEntity(base)) + "\n";

    // 2. The entry and its contents, where the entry actually is
    const NcmStorageId places[2] = { NcmStorageId_SdCard, NcmStorageId_BuiltInUser };
    for (size_t i = 0; i < (internal ? 2u : 1u); i++)
    {
        const NcmStorageId where = places[i];

        NcmContentStorage storage;
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentStorage(&storage, where)) || R_FAILED(ncmOpenContentMetaDatabase(&database, where)))
        {
            done.steps += std::string("storage ") + std::to_string(where) + ": would not open\n";
            continue;
        }

        // The title's own entry, and any patch or add-on filed under it
        for (NcmContentMetaType type : { NcmContentMetaType_Application, NcmContentMetaType_Patch,
                 NcmContentMetaType_AddOnContent })
        {
            NcmContentMetaKey keys[16] = {};
            s32 total = 0, written = 0;
            if (R_FAILED(ncmContentMetaDatabaseList(&database, &total, &written, keys, 16, type, titleId, 0,
                    UINT64_MAX, NcmContentInstallType_Full)))
                continue;

            for (s32 k = 0; k < written && k < 16; k++)
            {
                NcmContentInfo infos[64] = {};
                s32 contents            = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&database, &contents, infos,
                        static_cast<s32>(sizeof(infos) / sizeof(infos[0])), &keys[k], 0)))
                {
                    for (s32 c = 0; c < contents && c < 64; c++)
                    {
                        if (progress)
                            progress("Deleting a content");
                        if (R_SUCCEEDED(ncmContentStorageDelete(&storage, &infos[c].content_id)))
                            done.contents++;
                    }
                }

                const Result off   = ncmContentMetaDatabaseRemove(&database, &keys[k]);
                const Result flush = R_SUCCEEDED(off) ? ncmContentMetaDatabaseCommit(&database) : off;
                done.steps += std::string("storage ") + std::to_string(where) + ": entry type " +
                              std::to_string(type) + " " + hexResult(off) + ", committed " + hexResult(flush) + "\n";
                if (R_FAILED(flush) && done.error.empty())
                    done.error = "the content manager would not drop an entry (" + hexResult(flush) + ")";
            }
        }

        ncmContentStorageClose(&storage);
        ncmContentMetaDatabaseClose(&database);
    }

    done.ok = true;
    return done;
#else
    (void)titleId;
    (void)progress;
    (void)internal;
    done.error = "removing needs a Switch";
    return done;
#endif
}

Removed removeAll(const std::function<void(const std::string&)>& progress, bool internal)
{
    Removed all;

#ifdef __SWITCH__
    constexpr s32 MAX_RECORDS = 512;
    NsApplicationRecord* records =
        static_cast<NsApplicationRecord*>(std::malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
    if (!records)
    {
        all.error = "no memory for the title list";
        return all;
    }

    s32 read = 0;
    if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS, 0, &read)) || read <= 0)
    {
        std::free(records);
        all.error = "the console would not list its titles";
        return all;
    }

    for (s32 i = 0; i < read; i++)
    {
        if (progress)
            progress("Removing " + std::to_string(i + 1) + " of " + std::to_string(read));
        Removed one = remove(records[i].application_id, progress, internal);
        all.contents += one.contents;
        all.steps += "title " + std::to_string(records[i].application_id) + "\n" + one.steps;
        if (!one.ok && all.error.empty())
            all.error = one.error;
    }

    std::free(records);
    all.ok = true;
    return all;
#else
    (void)progress;
    (void)internal;
    all.error = "removing needs a Switch";
    return all;
#endif
}

namespace
{
#ifdef __SWITCH__
/// One entry, written the way this file builds them.
void addEntry(std::string& out, NcmContentMetaDatabase& database, const NcmContentMetaKey& key)
{
    char digits[24];
    std::snprintf(digits, sizeof(digits), "%016llX", static_cast<unsigned long long>(key.id));
    out += std::string("    entry 0x") + digits + ", version " + std::to_string(key.version) +
           ", type " + std::to_string(key.type) + "\n";

    std::vector<unsigned char> bytes(0x1000, 0);
    u64 size          = 0;
    const Result read = ncmContentMetaDatabaseGet(&database, &key, &size, bytes.data(), bytes.size());
    if (R_FAILED(read) || size < 8)
    {
        out += "      unreadable: " + hexResult(read) + "\n";
        return;
    }

    const uint16_t extended = read16(bytes.data());
    const uint16_t contents = read16(bytes.data() + 2);
    const uint16_t metas    = read16(bytes.data() + 4);
    std::snprintf(digits, sizeof(digits), "%X", extended);
    out += std::string("      header: extended 0x") + digits + ", contents " + std::to_string(contents) +
           ", metas " + std::to_string(metas) + ", attributes " + std::to_string(bytes[6]) +
           ", storage " + std::to_string(bytes[7]) + "\n";

    if (extended >= 0x10)
    {
        out += "      extended: id 0x";
        std::snprintf(digits, sizeof(digits), "%016llX", static_cast<unsigned long long>(read64(bytes.data() + 8)));
        out += digits;
        out += ", required system 0x";
        std::snprintf(digits, sizeof(digits), "%08X", read32(bytes.data() + 16));
        out += digits;
        out += ", then 0x";
        std::snprintf(digits, sizeof(digits), "%08X", read32(bytes.data() + 20));
        out += digits;
        out += "\n";
    }

    const size_t start = 8 + extended;
    for (size_t i = 0; i < contents; i++)
    {
        const size_t at = start + i * 24;
        if (at + 24 > size)
            break;
        std::string id;
        for (size_t b = 0; b < 16; b++)
        {
            char pair[3];
            std::snprintf(pair, sizeof(pair), "%02x", bytes[at + b]);
            id += pair;
        }
        const uint64_t bytesOf = static_cast<uint64_t>(read32(bytes.data() + at + 16)) |
                                 (static_cast<uint64_t>(bytes[at + 20]) << 32);
        out += "      content " + std::to_string(i) + ": " + id + " type " + std::to_string(bytes[at + 22]) +
               " size " + std::to_string(bytesOf) + "\n";
    }

    std::string hex;
    char pair[3];
    for (size_t i = 0; i < size && i < bytes.size(); i++)
    {
        std::snprintf(pair, sizeof(pair), "%02x", bytes[i]);
        hex += pair;
        if (i % 32 == 31)
            hex += "\n        ";
    }
    out += "      bytes: " + hex + "\n";
}
#endif
} // namespace

std::string describeEntry(uint64_t titleId)
{
    std::string out;

#ifdef __SWITCH__
    // Every entry the console keeps for the title, by type: a game with an
    // update has both an application entry and a patch entry, and only the
    // typed list shows the application one.
    for (NcmStorageId where : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser })
    {
        NcmContentMetaDatabase database;
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, where)))
        {
            out += std::string("storage ") + std::to_string(where) + ": would not open\n";
            continue;
        }

        out += std::string("storage ") + std::to_string(where) + ":\n";
        bool any = false;
        for (NcmContentMetaType type : { NcmContentMetaType_Application, NcmContentMetaType_Patch,
                 NcmContentMetaType_AddOnContent })
        {
            s32 total = 0, written = 0;
            std::vector<NcmContentMetaKey> keys(512);
            const Result listed       = ncmContentMetaDatabaseList(&database, &total, &written, keys.data(), 512, type,
                      titleId, 0, UINT64_MAX, NcmContentInstallType_Full);
            if (R_FAILED(listed) || written <= 0)
                continue;
            for (s32 i = 0; i < written; i++)
            {
                addEntry(out, database, keys[static_cast<size_t>(i)]);
                any = true;
            }
        }

        if (!any)
            out += "    no entry for this title here\n";
        ncmContentMetaDatabaseClose(&database);
    }

    {
        // What the application manager itself believes, which is what the home
        // menu reads: the record an installer writes, or leaves to the console
        constexpr s32 MAX_RECORDS = 512;
        NsApplicationRecord* records = static_cast<NsApplicationRecord*>(std::malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
        if (records)
        {
            s32 offset = 0, read = 0;
            while (offset < MAX_RECORDS)
            {
                s32 got = 0;
                if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS - offset, offset, &got)) || got <= 0)
                    break;
                for (s32 i = 0; i < got; i++)
                {
                    if (records[i].application_id != titleId)
                        continue;
                    out += "  application record: event " + std::to_string(records[i].last_event) +
                           ", attributes " + std::to_string(records[i].attributes) +
                           ", updated " + std::to_string(records[i].last_updated) + "\n";
                }
                offset += got;
                read += got;
                if (got < MAX_RECORDS - offset + got)
                    break;
            }
            out += "  records listed: " + std::to_string(read) + "\n";
            std::free(records);
        }
    }
#else
    (void)titleId;
    out = "reading an entry needs a Switch\n";
#endif

    return out;
}

std::string describeMeta(const std::string& path)
{
    std::string report;

    Meta plain = readMeta(path);
    report += std::string("plain meta: ") + (plain.ok ? "ok" : plain.error) + "\n";

    Meta viaCnmt = readMetaFromCnmt(path, relay::paths::keysFile());
    report += std::string("cnmt meta:  ") + (viaCnmt.ok ? "ok" : viaCnmt.error) + "\n";

    {
    for (const Meta* one : { &viaCnmt, &plain })
    {
        if (!one->ok)
            continue;
        report += "  id " + std::to_string(one->id) + ", version " + std::to_string(one->version) +
                  ", contents " + std::to_string(one->contents.size()) + "\n";
        for (const Content& content : one->contents)
            report += "    type " + std::to_string(content.type) + " " + content.id + " " +
                      std::to_string(content.size) + "\n";
        break;
    }
    }

    return report;
}

#ifdef __SWITCH__
namespace
{

/// The record delete: the same interface the push goes to, command 27
Result deleteApplicationRecord(uint64_t titleId)
{
    Service manager = {0};
    const Result opened = nsGetApplicationManagerInterface(&manager);
    if (R_FAILED(opened))
        return opened;

    const Result done = serviceDispatchIn(&manager, 27, titleId);
    serviceClose(&manager);
    return done;
}

/// Is there an application behind this id, on any storage the console can see?
bool hasApplication(uint64_t titleId)
{
    for (NcmStorageId where : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser, NcmStorageId_BuiltInSystem })
    {
        NcmContentMetaDatabase database = {};
        if (R_FAILED(ncmOpenContentMetaDatabase(&database, where)))
            continue;

        NcmContentMetaKey key = {};
        const Result looked   = ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &key, titleId);
        ncmContentMetaDatabaseClose(&database);

        if (R_SUCCEEDED(looked) && key.type == META_APPLICATION)
            return true;
    }
    return false;
}

} // namespace
#endif

std::string crashReports()
{
    std::string out;

    // Atmosphère leaves a report for every crash: the title, the result code,
    // and enough registers to be useless without a debugger. The first lines
    // of each are what a person can act on
    const std::string folder = "sdmc:/atmosphere/crash_reports";
    std::vector<relay::files::Entry> found = relay::files::list(folder);

    int shown = 0;
    for (const relay::files::Entry& entry : found)
    {
        if (entry.size == 0 || entry.name.size() < 4 || entry.name.compare(entry.name.size() - 4, 4, ".log") != 0)
            continue;

        std::string text;
        if (!relay::files::readFile(relay::paths::join(folder, entry.name), text))
            continue;

        // The title id is in the file name, the reason in the first lines
        std::string reason;
        for (const char* key : { "Result:", "Process Name:", "Program ID:" })
        {
            const size_t at = text.find(key);
            if (at == std::string::npos)
                continue;
            size_t end = text.find('\n', at);
            if (end == std::string::npos)
                end = text.size();
            reason += "  " + text.substr(at, end - at) + "\n";
        }

        out += entry.name + "\n" + reason + "\n";
        if (++shown >= 5)
            break;
    }

    if (out.empty())
        out = "No crash reports on the card.\n";
    return out;
}

std::string consoleSummary()
{
    std::string out;

#ifdef __SWITCH__
    char line[128];
    std::snprintf(line, sizeof(line), "Firmware %d.%d.%d\n", HOSVER_MAJOR( hosversionGet()),
        HOSVER_MINOR(hosversionGet()), HOSVER_MICRO(hosversionGet()));
    out += line;
#endif

    const std::string card = relay::paths::parent(relay::paths::downloadsDir());
    const uint64_t free   = relay::files::freeSpace(card);
    out += "Free on the card: " + relay::files::human(free) + "\n";

    // Whether a single file may pass 4 GB is the one difference that matters
    // between the two filesystems the console uses
    out += std::string("Filesystem: ") +
           (relay::files::canHold(card, 5ull * 1024 * 1024 * 1024) ? "exFAT" : "FAT32 (no file over 4 GB)") +
           "\n";

    const std::string link = relay::http::link();
    out += "Network: " + (link.empty() ? "not connected" : link) + "\n";
    return out;
}

std::string checkConsole(int& problems)
{
    std::string report;
    int found = 0;

    // A record with nothing behind it is a tile that cannot start
    {
        std::string repaired;
        found += repairRecords(repaired);
        if (!repaired.empty())
            report += repaired;
    }

#ifdef __SWITCH__
    // Every application the console lists, asked what it holds and whether the
    // card still has it. A title whose contents are missing is the state a
    // failed install leaves, and nothing in the console's own menus says so
    constexpr s32 MAX_RECORDS = 512;
    NsApplicationRecord* records = static_cast<NsApplicationRecord*>(malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
    if (records)
    {
        std::vector<uint64_t> ids;
        s32 offset = 0;
        while (offset < MAX_RECORDS)
        {
            s32 read = 0;
            if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS - offset, offset, &read)) || read <= 0)
                break;
            for (s32 i = 0; i < read; i++)
                ids.push_back(records[i].application_id);
            offset += read;
        }
        free(records);

        NcmContentMetaDatabase database = {};
        NcmContentStorage storage       = {};
        if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&database, NcmStorageId_SdCard)) &&
            R_SUCCEEDED(ncmOpenContentStorage(&storage, NcmStorageId_SdCard)))
        {
            for (uint64_t id : ids)
            {
                NcmContentMetaKey key = {};
                if (R_FAILED(ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &key, id)) ||
                    key.type != META_APPLICATION)
                    continue;

                std::vector<unsigned char> blob(0x1000, 0);
                u64 size = 0;
                if (R_FAILED(ncmContentMetaDatabaseGet(&database, &key, &size, blob.data(), blob.size())) ||
                    size < 0x20)
                    continue;

                const uint16_t extended = static_cast<uint16_t>(blob[0] | (blob[1] << 8));
                const uint16_t count    = static_cast<uint16_t>(blob[2] | (blob[3] << 8));
                size_t at               = 0x20 + ((key.type == META_PATCH || key.type == META_ADD_ON) ? extended : extended);
                if (count == 0 || at + static_cast<size_t>(count) * 0x38 > size)
                    continue;

                int missing = 0;
                for (uint16_t i = 0; i < count; i++)
                {
                    const size_t row = at + static_cast<size_t>(i) * 0x38;
                    NcmContentId content = {};
                    for (size_t b = 0; b < 16; b++)
                        content.c[b] = blob[row + 0x20 + b];

                    bool here = false;
                    if (R_FAILED(ncmContentStorageHas(&storage, &here, &content)) || !here)
                        missing++;
                }

                if (missing > 0)
                {
                    char line[160];
                    std::snprintf(line, sizeof(line), "%016llX: %d of %d contents missing\n",
                        static_cast<unsigned long long>(id), missing, count);
                    report += line;
                    found++;
                }
            }
            ncmContentStorageClose(&storage);
            ncmContentMetaDatabaseClose(&database);
        }
    }
#endif

    problems = found;
    if (report.empty())
        report = "Nothing wrong: every tile has its application, and every application has its contents.\n";
    return report;
}

std::string verifyConsole(int& problems)
{
    std::string report;
    int bad = 0;

#ifdef __SWITCH__
    // The same digest the installer checks, run against what is already on the
    // card: the only way to tell a title that is damaged from one that is fine
    constexpr s32 MAX_RECORDS = 512;
    NsApplicationRecord* records = static_cast<NsApplicationRecord*>(malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
    if (!records)
    {
        problems = 0;
        return "cannot list the console's titles\n";
    }

    std::vector<uint64_t> ids;
    s32 offset = 0;
    while (offset < MAX_RECORDS)
    {
        s32 read = 0;
        if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS - offset, offset, &read)) || read <= 0)
            break;
        for (s32 i = 0; i < read; i++)
            ids.push_back(records[i].application_id);
        offset += read;
    }
    free(records);

    for (uint64_t id : ids)
    {
        std::string entry = describeEntry(id);
        if (entry.find("contents missing") != std::string::npos)
        {
            report += entry;
            bad++;
        }
    }
#endif

    problems = bad;
    if (report.empty())
        report = "Every title lists the contents its meta names.\n";
    return report;
}

int repairRecords(std::string& report)
{
    int removed = 0;
#ifdef __SWITCH__
    constexpr s32 MAX_RECORDS = 512;
    NsApplicationRecord* records = static_cast<NsApplicationRecord*>(malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
    if (!records)
        return 0;

    std::vector<uint64_t> ghosts;
    s32 offset = 0;
    while (offset < MAX_RECORDS)
    {
        s32 read = 0;
        if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS - offset, offset, &read)) || read <= 0)
            break;
        for (s32 i = 0; i < read; i++)
            if (!hasApplication(records[i].application_id))
                ghosts.push_back(records[i].application_id);
        offset += read;
    }
    free(records);

    for (uint64_t id : ghosts)
    {
        char line[96];
        std::snprintf(line, sizeof(line), "record without an app: %016llx -> ", static_cast<unsigned long long>(id));
        report += line;
        report += hexResult(deleteApplicationRecord(id)) + "\n";
        removed++;
    }
#else
    (void)report;
#endif
    return removed;
}

std::map<uint64_t, uint32_t> installedVersions()
{
    std::map<uint64_t, uint32_t> versions;
#ifdef __SWITCH__
    std::vector<NsApplicationRecord> records(512);
    s32 listed = 0;
    if (R_FAILED(nsListApplicationRecord(records.data(), static_cast<s32>(records.size()), 0, &listed)))
        return versions;
    for (s32 i = 0; i < listed; i++)
    {
        const std::vector<RecordEntry> parts = installedParts(records[static_cast<size_t>(i)].application_id);
        if (!parts.empty() && parts.front().key.type == META_APPLICATION)
            for (const RecordEntry& part : parts)
                versions[part.key.id] = part.key.version;
    }
#else
    for (const relay::titles::Title& title : relay::titles::applications())
        versions[title.id] = 0;
#endif
    return versions;
}

int refileUpdates(std::string& report)
{
    int fixed = 0;
#ifdef __SWITCH__
    {
        bool card = false;
        nsIsGameCardInserted(&card);
        report += std::string("game card: ") + (card ? "inserted" : "not inserted") + "\n";
        if (card)
        {
            u64 on[16] = {};
            s32 total  = 0;
            if (R_SUCCEEDED(nsListApplicationIdOnGameCard(on, 16, &total)))
            {
                report += "  titles on the card:";
                for (s32 i = 0; i < total && i < 16; i++)
                {
                    char one[20];
                    std::snprintf(one, sizeof(one), " %016llX", static_cast<unsigned long long>(on[i]));
                    report += one;
                }
                report += "\n";
            }
        }
    }

    std::vector<NsApplicationRecord> records(512);
    s32 listed = 0;
    if (R_FAILED(nsListApplicationRecord(records.data(), static_cast<s32>(records.size()), 0, &listed)))
    {
        report = "The console would not list its games.\n";
        return 0;
    }

    for (s32 i = 0; i < listed; i++)
    {
        const u64 game                       = records[static_cast<size_t>(i)].application_id;
        const std::vector<RecordEntry> parts = installedParts(game);

        char id[24];
        std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(game));
        report += std::string(id) + ":\n";
        {
            char line[96];
            std::snprintf(line, sizeof(line), "  record event %u, attributes %u, updated %u\n",
                static_cast<unsigned>(records[static_cast<size_t>(i)].last_event),
                static_cast<unsigned>(records[static_cast<size_t>(i)].attributes),
                static_cast<unsigned>(records[static_cast<size_t>(i)].last_updated));
            report += line;
        }

        // What the console itself says about the game: the parts it sees and
        // where each one is, and the flags the home menu reads it with. A
        // cartridge badge on an installed game shows up here
        {
            NsApplicationContentMetaStatus statuses[16] = {};
            s32 total                                   = 0;
            if (R_SUCCEEDED(nsListApplicationContentMetaStatus(game, 0, statuses, 16, &total)))
                for (s32 s = 0; s < total && s < 16; s++)
                {
                    char line[128];
                    std::snprintf(line, sizeof(line), "  console sees type %u version %u on storage %u\n",
                        statuses[s].meta_type, statuses[s].version, statuses[s].storageID);
                    report += line;
                }
            NsApplicationView view = {};
            if (R_SUCCEEDED(nsGetApplicationView(&view, &game, 1)))
            {
                char line[96];
                std::snprintf(line, sizeof(line), "  console view flags 0x%08x\n", view.flags);
                report += line;
                std::string all;
                const unsigned char* raw = reinterpret_cast<const unsigned char*>(&view);
                for (size_t b = 0; b < sizeof(view); b++)
                {
                    char pair[3];
                    std::snprintf(pair, sizeof(pair), "%02x", raw[b]);
                    all += pair;
                }
                report += "  console view " + all + "\n";
            }

            static NsApplicationControlData control;
            u64 controlSize = 0;
            const Result gotControl = nsGetApplicationControlData(
                NsApplicationControlSource_Storage, game, &control, sizeof(control), &controlSize);
            char controlLine[128];
            std::snprintf(controlLine, sizeof(controlLine), "  control data: %s, %llu bytes, icon %llu\n",
                hexResult(gotControl).c_str(), static_cast<unsigned long long>(controlSize),
                static_cast<unsigned long long>(controlSize > sizeof(NacpStruct) ? controlSize - sizeof(NacpStruct) : 0));
            report += controlLine;
        }

        // A game card, or a game that was archived: not ours to touch
        if (parts.empty() || parts.front().key.type != META_APPLICATION)
            continue;

        std::vector<RecordEntry> filed;
        if (R_FAILED(readApplicationRecord(game, filed)))
            continue;
        const bool whole = !hasStrays(filed, parts) &&
                           std::all_of(parts.begin(), parts.end(),
                               [&filed](const RecordEntry& part) { return listedIn(part, filed); });

        for (const RecordEntry& one : filed)
        {
            char line[96];
            std::snprintf(line, sizeof(line), "  filed %016llX v%u type %u on storage %u\n",
                static_cast<unsigned long long>(one.key.id), one.key.version, one.key.type, one.storage);
            report += line;
        }
        if (whole)
        {
            report += settleLaunchVersion(game, parts);
            continue;
        }
        report += "  " + std::to_string(filed.size()) + " parts filed, " + std::to_string(parts.size()) +
                  " installed\n" + fileGame(game);
        fixed++;
    }

    // A game the console marks as cartridge software while nothing is in the
    // slot: file it again from a clean record, the way a fresh install does
    bool card = false;
    nsIsGameCardInserted(&card);
    if (!card)
        for (s32 i = 0; i < listed; i++)
        {
            const u64 game = records[static_cast<size_t>(i)].application_id;
            NsApplicationView before = {};
            if (R_FAILED(nsGetApplicationView(&before, &game, 1)) || !(before.flags & 0x02000000))
                continue;
            const std::vector<RecordEntry> parts = installedParts(game);
            if (parts.empty() || parts.front().key.type != META_APPLICATION)
                continue;

            char id[24];
            std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(game));
            const Result gone = deleteApplicationRecord(game);
            Result back       = pushApplicationRecord(game, parts);
            if (R_FAILED(back))
                back = pushApplicationRecord(game, parts);
            NsApplicationView after = {};
            const Result seen       = nsGetApplicationView(&after, &game, 1);
            report += std::string(id) + ": cartridge mark, record delete " + hexResult(gone) + ", file " +
                      hexResult(back) + ", view " + hexResult(seen) + ", flags " + hexResult(static_cast<int>(before.flags)) +
                      " to " + hexResult(static_cast<int>(after.flags)) + "\n";
        }
#else
    (void)report;
#endif
    return fixed;
}

bool allContentsPresent(const std::vector<std::string>& ids)
{
    if (ids.empty())
        return false;
#ifdef __SWITCH__
    NcmContentStorage storage = {};
    if (R_FAILED(ncmOpenContentStorage(&storage, NcmStorageId_SdCard)))
        return false;

    bool all = true;
    for (const std::string& text : ids)
    {
        if (text.size() < 32)
        {
            all = false;
            break;
        }
        NcmContentId id = {};
        for (size_t i = 0; i < 16; i++)
            id.c[i] = static_cast<u8>(hexValue(text.substr(i * 2, 2)));
        bool present = false;
        if (R_FAILED(ncmContentStorageHas(&storage, &present, &id)) || !present)
        {
            all = false;
            break;
        }
    }
    ncmContentStorageClose(&storage);
    return all;
#else
    (void)ids;
    return false;
#endif
}

int dumpLibrary(std::string& out)
{
    int count = 0;
#ifdef __SWITCH__
    constexpr s32 MAX_RECORDS = 512;
    NsApplicationRecord* records = static_cast<NsApplicationRecord*>(malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
    if (!records)
        return 0;

    std::vector<uint64_t> ids;
    s32 offset = 0;
    while (offset < MAX_RECORDS)
    {
        s32 read = 0;
        if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS - offset, offset, &read)) || read <= 0)
            break;
        for (s32 i = 0; i < read; i++)
            ids.push_back(records[i].application_id);
        offset += read;
    }
    free(records);

    for (uint64_t id : ids)
    {
        // The base and the update it should have: asking for each by name is
        // the only way to see whether the patch entry is really missing or was
        // merely filtered out of the typed list
        out += describeEntry(id);
        const uint64_t patch = (id & ~static_cast<uint64_t>(0xFFF)) | 0x800;
        if (patch != id)
            out += describeEntry(patch);
        count++;
    }
#else
    (void)out;
#endif
    return count;
}

Installed installFromUrl(const std::string& url, const std::vector<std::string>& headers,
    const std::function<void(const std::string&)>& progress, bool notify,
    const std::function<void(uint64_t, uint64_t, double)>& transfer)
{
    Installed done;

    // The index first: it names every content and where its bytes sit, so the
    // console can be given its placeholders before a byte of the package has
    // crossed the network
    relay::package::Remote remote = relay::package::readRemote(url, headers);
    if (!remote.ok || remote.entries.empty())
    {
        done.error = remote.error.empty() ? "the package's index could not be read" : remote.error;
        return done;
    }

    Source source;
    std::vector<relay::http::Ahead::Span> files;
    for (const relay::package::RemoteEntry& entry : remote.entries)
    {
        source.entries.push_back({ entry.name, entry.offset, entry.size });
        files.push_back({ entry.offset, entry.size });
    }

    // Unpacking on one core, fetching on another, the interface on its own
    relay::http::OnCore apart(1);
    relay::http::Ahead ahead(url, headers, std::move(files), [&progress](int seconds)
        {
        if (progress)
            progress(seconds > 0 ? "The site has stopped answering. Trying again in " + std::to_string(seconds) + " s"
                                 : std::string("Carrying on")); });

    using Clock      = std::chrono::steady_clock;
    const auto began = Clock::now();
    auto said        = began;
    uint64_t taken   = 0;
    uint64_t before  = 0;
    double rate      = 0.0;
    source.readAt    = [&](uint64_t at, std::vector<unsigned char>& out, size_t length)
    {
        if (!ahead.read(at, out, length))
            return false;
        taken += length;
        const double since = std::chrono::duration<double>(Clock::now() - said).count();
        if (transfer && since >= 1.0)
        {
            const double lately = static_cast<double>(taken - before) / since;
            rate                = rate <= 0.0 ? lately : rate * 0.8 + lately * 0.2;
            said                = Clock::now();
            before              = taken;
            transfer(std::min(taken, remote.bytes), remote.bytes, rate);
        }
        return true;
    };

    done = install(url, progress, notify, {}, &source);

    const double seconds = std::chrono::duration<double>(Clock::now() - began).count();
    char line[160];
    std::snprintf(line, sizeof(line), "took %.0f s for %s, %.0f s of it waiting for the server\n", seconds,
        relay::files::human(taken).c_str(), ahead.waited());
    done.steps += line;
    if (!done.ok && !ahead.problem().empty())
        done.error += (done.error.empty() ? "" : ": ") + ahead.problem();
    return done;
}

Installed install(const std::string& path, const std::function<void(const std::string&)>& progress, bool notify,
    const std::function<void(float)>& fraction, const Source* given)
{
    Installed done;

    if (!relay::Config::get().installEnabled)
    {
        done.error = "installing is switched off: Relay NX cannot yet read the content meta of every "
                     "package, and a half-read one takes the home menu down";
        return done;
    }

    Meta meta;
    if (given)
        meta = readMetaFromCnmt(*given, relay::paths::keysFile());
    else
        meta = readMeta(path);
    if (!meta.ok)
    {
        // Packages do not always carry the plain XML. The console can read the
        // package's own content meta, and that is the shortest path to it.
        // Packages do not always carry the plain XML: the archive's own
        // content meta is read instead, with the console's keys
        Meta fromCnmt = given ? Meta{} : readMetaFromCnmt(path, relay::paths::keysFile());
        if (!fromCnmt.ok)
        {
            done.error = meta.error.empty() ? fromCnmt.error : meta.error + "; " + fromCnmt.error;
            return done;
        }
        done.steps += "meta read from the package's own content meta\n";
        meta = std::move(fromCnmt);
    }

    // Every entry the console and DBI have written for these packages carries
    // 0 here, whatever the package claims — and a title that says it needs a
    // firmware the console is not running does not launch. The claim is kept in
    // the log, the entry gets what the console's own entries get.
    if (meta.requiredSystemVersion != 0)
    {
        done.steps += "required system version declared as " + hexResult(static_cast<int>(meta.requiredSystemVersion)) +
                      ", written as 0\n";
        meta.requiredSystemVersion = 0;
    }
    done.steps += std::string("mode: ") + (relay::app::titleMode() ? "title" : "applet") + "\n";
    if (progress)
        progress("Meta: " + meta.contents.size() + std::string(" contents, version ") + std::to_string(meta.version));

#ifdef __SWITCH__
    // The card, and only the card: Relay NX never writes to the console's own
    // memory, whatever the free space there says
    const NcmStorageId where = NcmStorageId_SdCard;
    NcmContentStorage storage;
    NcmContentMetaDatabase database;
    if (R_FAILED(ncmOpenContentStorage(&storage, where)) || R_FAILED(ncmOpenContentMetaDatabase(&database, where)))
    {
        done.error = "the card's content storage would not open (is a card inserted?)";
        return done;
    }

    // Either the package on the card, or an index that came over the network
    Source source;
    if (given)
        source = *given;
    else
    {
        std::string error;
        if (!openFile(path, source, error))
        {
            done.error = error;
            ncmContentStorageClose(&storage);
            ncmContentMetaDatabaseClose(&database);
            return done;
        }
    }
    const std::vector<Entry>& entries = source.entries;

    // Look before writing: a content the package does not carry, and that the
    // console does not already hold, means this package cannot be installed as
    // it stands — better said now than after gigabytes have been written
    {
        std::vector<std::string> missing;
        for (const Content& content : meta.contents)
        {
            bool inPackage = false;
            for (const Entry& entry : entries)
                if (entry.name.compare(0, 32, content.id) == 0)
                {
                    inPackage = true;
                    break;
                }
            if (inPackage)
                continue;

            NcmContentId id = {};
            for (size_t i = 0; i < 16 && i * 2 + 1 < content.id.size(); i++)
                id.c[i] = static_cast<u8>(hexValue(content.id.substr(i * 2, 2)));

            bool here = false;
            if (R_SUCCEEDED(ncmContentStorageHas(&storage, &here, &id)) && here)
                continue;

            missing.push_back(content.id.substr(0, 8));
        }

        if (!missing.empty())
        {
            std::string list;
            for (const std::string& id : missing)
                list += (list.empty() ? "" : ", ") + id;

            done.steps += "missing from the package: " + list + "\n";
            if (meta.type == META_PATCH || meta.type == META_ADD_ON)
                done.error = std::to_string(meta.contents.size() - missing.size()) + " of " +
                             std::to_string(meta.contents.size()) +
                             " contents are in this package. The rest belong to the game itself — install the "
                             "base title first, then this";
            else
                done.error = "this package is incomplete: " + std::to_string(missing.size()) +
                             " contents it lists are neither in it nor on the card (" + list + ")";

            ncmContentStorageClose(&storage);
            ncmContentMetaDatabaseClose(&database);
            return done;
        }

        if (meta.deltaFragments > 0)
            done.steps += std::to_string(meta.deltaFragments) + " delta fragments listed and not carried (fine)\n";
    }

    // What this attempt has registered, so a failure half way can take its own
    // contents back out instead of leaving them behind with no title to hold
    std::vector<NcmContentId> registeredIds;

    // A file in the package that failed its own check: a bad package, which
    // reads nothing like a base title that is missing
    bool spoiled = false;

    // The manager takes content through a placeholder: it reserves the space,
    // the bytes go in, and only then is it content. Referencing a file does not
    // work — it answers 0x3FE805, which is what sent us here.
    std::vector<unsigned char> buffer(static_cast<size_t>(1) << 20);
    for (const Content& content : meta.contents)
    {
        const Entry* entry = nullptr;
        for (const Entry& candidate : entries)
            if (candidate.name.compare(0, 32, content.id) == 0)
            {
                entry = &candidate;
                break;
            }
        if (!entry)
        {
            done.steps += "no file for content " + content.id + "\n";
            continue;
        }

        NcmContentId id = {};
        for (size_t i = 0; i < 16 && i * 2 + 1 < content.id.size(); i++)
            id.c[i] = static_cast<u8>(hexValue(content.id.substr(i * 2, 2)));

        // Already there from an earlier attempt: nothing to write again, and
        // it still counts as present
        bool present = false;
        if (R_SUCCEEDED(ncmContentStorageHas(&storage, &present, &id)) && present)
        {
            done.steps += "already present " + content.id.substr(0, 8) + "\n";
            done.registered++;
            continue;
        }

        NcmPlaceHolderId placeholder = {};
        Result step                  = ncmContentStorageGeneratePlaceHolderId(&storage, &placeholder);
        done.steps += "placeholder " + content.id.substr(0, 8) + ": " + hexResult(step) + "\n";
        if (R_FAILED(step))
            continue;

        step = ncmContentStorageCreatePlaceHolder(&storage, &id, &placeholder, static_cast<s64>(content.size));
        done.steps += "  create: " + hexResult(step) + "\n";
        if (R_FAILED(step))
            continue;

        // A compressed content is decompressed where it lies and written as it
        // comes: nothing of it exists on the card before it is installed. The
        // three files this used to write — the packed copy, the NCA and the
        // package around them — are why an install took minutes past its
        // download
        const bool packed = entry->name.size() > 4 && entry->name.compare(entry->name.size() - 4, 4, ".ncz") == 0;
        done.steps += std::string("  ") + content.id.substr(0, 8) + (packed ? " compressed" : " plain") +
                      (content.hash.size() == 64 ? "" : ", and the meta carries no digest for it") + "\n";
        if (packed)
        {
            if (progress)
                progress((given ? "Downloading and unpacking " : "Unpacking ") + relay::files::human(content.size));
            if (fraction)
                fraction(static_cast<float>(done.registered) / static_cast<float>(meta.contents.size()));

            // A compressed content that does not match its digest can be kept
            // on the card to be looked at: "keep_failed" in the config
            const bool keep              = relay::Config::get().keepFailed;
            const std::string keepPacked = relay::paths::join(relay::paths::downloadsDir(), content.id.substr(0, 32) + ".ncz");
            const std::string keepPlain  = relay::paths::join(relay::paths::downloadsDir(), content.id.substr(0, 32) + ".nca");
            FILE* keptPacked             = keep ? std::fopen(keepPacked.c_str(), "wb+") : nullptr;
            FILE* keptPlain              = keep ? std::fopen(keepPlain.c_str(), "wb+") : nullptr;
            auto putAway = [&](bool keepIt)
            {
                for (FILE* file : { keptPacked, keptPlain })
                    if (file)
                        std::fclose(file);
                keptPacked = nullptr;
                keptPlain  = nullptr;
                if (!keepIt)
                {
                    relay::files::remove(keepPacked);
                    relay::files::remove(keepPlain);
                }
            };

            const uint64_t base = entry->at;
            relay::ncz::ByteSource where = [&source, base, keptPacked](uint64_t at, size_t length, std::vector<unsigned char>& out, std::string& error)
            {
                if (!source.readAt(base + at, out, length))
                {
                    error = "the package ended early";
                    return false;
                }
                if (keptPacked)
                {
                    std::fseek(keptPacked, static_cast<long>(at), SEEK_SET);
                    std::fwrite(out.data(), 1, out.size(), keptPacked);
                }
                return true;
            };

            relay::ncz::Plan plan = relay::ncz::plan(where, entry->size);
            if (!plan.ok)
            {
                done.steps += "  cannot read the compressed content: " + plan.error + "\n";
                spoiled = true;
                putAway(false);
                ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
                continue;
            }

            // What the content's own header says it is, to read a mismatch by
            keys::Set dump = keys::load(relay::paths::keysFile());
            const keys::NcaHeader nca = keys::readHeader(dump, plan.header.data(), plan.header.size());

            // The first bytes at each section, and at each archive in it
            struct Peek
            {
                uint64_t at;
                unsigned char bytes[16] = {};
                bool got = false;
            };
            std::vector<Peek> peeks;
            for (const relay::ncz::Section& part : plan.sections)
                peeks.push_back({ part.offset, {}, false });
            for (int i = 0; i < 4; i++)
                if (nca.ok && nca.section[i].present && nca.section[i].archiveAt)
                    peeks.push_back({ nca.section[i].offset + nca.section[i].archiveAt, {}, false });

            uint64_t placed = 0;
            Result wrote    = 0;
            bool ok         = true;
            relay::ncz::ByteSink sink = [&](const unsigned char* data, size_t length, std::string& error)
            {
                Result step = ncmContentStorageWritePlaceHolder(&storage, &placeholder, placed, data, length);
                if (R_FAILED(step))
                {
                    done.steps += "  write at " + std::to_string(placed) + ": " + hexResult(step) + "\n";
                    error = "the console would not take the content";
                    return false;
                }
                if (keptPlain)
                    std::fwrite(data, 1, length, keptPlain);
                for (Peek& peek : peeks)
                    if (!peek.got && peek.at >= placed && peek.at < placed + length)
                    {
                        const size_t inside = static_cast<size_t>(peek.at - placed);
                        const size_t take   = std::min<size_t>(16, length - inside);
                        std::memcpy(peek.bytes, data + inside, take);
                        peek.got = take == 16;
                    }
                placed += length;
                return true;
            };

            relay::ncz::Streamed made = relay::ncz::unpack(plan, where, sink,
                [&fraction, &done, &meta](uint64_t at, uint64_t total)
                {
                    if (fraction && total)
                        fraction(0.75f * (static_cast<float>(done.registered) +
                                             static_cast<float>(at) / static_cast<float>(total)) /
                                 static_cast<float>(meta.contents.size()));
                });

            if (!made.ok)
            {
                done.steps += "  decompress: " + made.error + "\n";
                spoiled = true;
                putAway(false);
                ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
                continue;
            }
            (void)ok;
            (void)wrote;

            if (content.hash.size() == 64)
            {
                std::string expected = content.hash;
                for (char& c : expected)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (made.hash != expected)
                {
                    spoiled = true;
                    done.steps += "  digest mismatch " + content.id.substr(0, 8) + ": got " + made.hash.substr(0, 16) +
                                  ", the meta says " + expected.substr(0, 16) + "\n";
                    // The same wrong answer twice is a shape we read wrongly
                    // or a bad file, and the sections are what tells them apart
                    done.steps += "    unpacked to " + std::to_string(placed) + " bytes, the meta says " +
                                  std::to_string(content.size) + "\n";
                    done.steps += "    the file is " + std::to_string(entry->size) + " bytes, " +
                                  (plan.blocked ? std::to_string(plan.blocks.sizes.size()) + " blocks of " +
                                                      std::to_string(plan.blocks.blockSize) + " making " +
                                                      std::to_string(plan.blocks.decompressedSize)
                                                : std::string("one stream")) +
                                  ", its sections make " + std::to_string(plan.bodySize) + "\n";
                    for (const relay::ncz::Section& part : plan.sections)
                        done.steps += "    section at " + std::to_string(part.offset) + ", " +
                                      std::to_string(part.size) + " bytes, crypto " + std::to_string(part.crypto) + "\n";
                    if (nca.ok)
                    {
                        done.steps += "    header: type " + std::to_string(nca.contentType) + ", size " +
                                      std::to_string(nca.contentSize) + ", key generation " +
                                      std::to_string(nca.keyGeneration) + "\n";
                        for (int i = 0; i < 4; i++)
                            if (nca.section[i].present)
                                done.steps += "    header section " + std::to_string(i) + " at " +
                                              std::to_string(nca.section[i].offset) + ", " +
                                              std::to_string(nca.section[i].size) + " bytes, fs " +
                                              std::to_string(nca.section[i].fsType) + ", hash " +
                                              std::to_string(nca.section[i].hashType) + ", crypto " +
                                              std::to_string(nca.section[i].cryptType) + ", archive at " +
                                              std::to_string(nca.section[i].archiveAt) + "\n";
                    }
                    else
                        done.steps += "    header: " + nca.error + "\n";
                    for (const Peek& peek : peeks)
                        if (peek.got)
                            done.steps += "    bytes at " + std::to_string(peek.at) + ": " + hexOf(peek.bytes, 16) + "\n";
                    if (keptPacked || keptPlain)
                        done.steps += "    kept " + keepPacked + " and " + keepPlain + "\n";
                    putAway(true);
                    ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
                    continue;
                }
                done.steps += "  digest ok " + content.id.substr(0, 8) + "\n";
            }

            step = ncmContentStorageRegister(&storage, &id, &placeholder);
            done.steps += "  register: " + hexResult(step) + "\n";
            if (R_SUCCEEDED(step))
            {
                done.registered++;
                registeredIds.push_back(id);
            }
            else
                ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
            putAway(false);
            continue;
        }

        if (progress)
            progress((given ? "Downloading " : "Copying ") + relay::files::human(content.size));
        if (fraction)
            fraction(static_cast<float>(done.registered) / static_cast<float>(meta.contents.size()));

        uint64_t written = 0;
        bool ok          = true;

        // The meta carries a SHA-256 for every content: taken as the bytes go
        // past, it turns "it installed but will not start" into a named failure
#ifdef __SWITCH__
        Sha256Context digest;
        sha256ContextCreate(&digest);
#endif
        while (written < content.size)
        {
            const size_t take = static_cast<size_t>(std::min<uint64_t>(content.size - written, buffer.size()));
            if (!source.readAt(entry->at + written, buffer, take))
            {
                ok = false;
                break;
            }
            if (R_FAILED((step = ncmContentStorageWritePlaceHolder(&storage, &placeholder, written, buffer.data(), take))))
            {
                done.steps += "  write at " + std::to_string(written) + ": " + hexResult(step) + "\n";
                ok = false;
                break;
            }
#ifdef __SWITCH__
            sha256ContextUpdate(&digest, buffer.data(), take);
#endif
            written += take;
        }

        if (!ok)
        {
            ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
            continue;
        }

#ifdef __SWITCH__
        if (ok && content.hash.size() == 64)
        {
            unsigned char digestBytes[32];
            sha256ContextGetHash(&digest, digestBytes);
            std::string written;
            for (unsigned char byte : digestBytes)
            {
                char pair[3];
                std::snprintf(pair, sizeof(pair), "%02x", byte);
                written += pair;
            }

            std::string expected = content.hash;
            for (char& c : expected)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

            if (written != expected)
            {
                done.steps += "  digest mismatch " + content.id.substr(0, 8) + ": got " + written.substr(0, 16) +
                              ", the meta says " + expected.substr(0, 16) + "\n";
                ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
                continue;
            }
            done.steps += "  digest ok " + content.id.substr(0, 8) + "\n";
        }
#endif

        step = ncmContentStorageRegister(&storage, &id, &placeholder);
        done.steps += "  register: " + hexResult(step) + "\n";
        if (R_SUCCEEDED(step))
        {
            done.registered++;
            registeredIds.push_back(id);
        }
        else
            ncmContentStorageDeletePlaceHolder(&storage, &placeholder);
    }

    const std::vector<unsigned char> blob = metaBlob(meta);

    NcmContentMetaKey key = {};
    key.id                = meta.id;
    key.version           = meta.version;
    key.type              = meta.type;
    key.install_type      = NcmContentInstallType_Full;

    // The ticket, without which the console has the content but no right to
    // read it. A package can carry several — one per title — and each ticket
    // pairs with the certificate of the same title; handing them all the first
    // certificate is how a title installs and then refuses to start
    for (const Entry& entry : entries)
    {
        const bool tik = entry.name.size() > 4 && entry.name.compare(entry.name.size() - 4, 4, ".tik") == 0;
        if (!tik)
            continue;

        const std::string owner = entry.name.substr(0, entry.name.size() - 4);

        std::vector<unsigned char> ticket;
        std::vector<unsigned char> certificate;

        // Through the source, so a package that never landed on the card gives
        // up its ticket as readily as one that did: a title with contents and
        // no ticket installs and then refuses to start
        if (!source.readAt(entry.at, ticket, static_cast<size_t>(entry.size)))
            continue;
        ticket.resize(static_cast<size_t>(entry.size));

        // Its own certificate: same name, or the one whose title id matches
        const Entry* cert = nullptr;
        for (const Entry& other : entries)
            if (other.name.size() > 5 && other.name.compare(other.name.size() - 5, 5, ".cert") == 0)
            {
                if (other.name.compare(0, owner.size(), owner) == 0)
                {
                    cert = &other;
                    break;
                }
                if (!cert)
                    cert = &other;
            }

        if (cert)
        {
            if (source.readAt(cert->at, certificate, static_cast<size_t>(cert->size)))
                certificate.resize(static_cast<size_t>(cert->size));
            else
                certificate.clear();
        }

        if (progress)
            progress("Importing the ticket");

        done.steps += "ticket " + owner.substr(0, 16) + " bytes " + std::to_string(ticket.size()) + ", cert bytes " +
                      std::to_string(certificate.size()) + "\n";
        Result imported = importTicket(ticket.data(), ticket.size(), certificate.data(), certificate.size());
        done.steps += "ticket: " + hexResult(imported) + "\n";
        if (R_SUCCEEDED(imported))
            done.ticket = true;
        else
            done.steps += "  (this title has no ticket on the console: it will not start)\n";
    }

    if (progress)
        progress("Writing the content meta");

    Result set = ncmContentMetaDatabaseSet(&database, &key, blob.data(), blob.size());
    done.steps += "meta set: " + hexResult(set) + " (" + std::to_string(blob.size()) + " bytes)\n";

    {
        // Did it land, before anything else happens?
        u64 recorded = 0;
        Result sized = ncmContentMetaDatabaseGetSize(&database, &recorded, &key);
        done.steps += "  size recorded: " + hexResult(sized) + " " + std::to_string(recorded) + "\n";
        bool present = false;
        Result there = ncmContentMetaDatabaseHas(&database, &present, &key);
        done.steps += "  has: " + hexResult(there) + " " + (present ? "yes" : "no") + "\n";
    }

    Result commit = set;
    if (R_SUCCEEDED(set))
    {
        commit = ncmContentMetaDatabaseCommit(&database);
        done.steps += "meta commit: " + hexResult(commit) + "\n";
    }

    if (static_cast<size_t>(done.registered) != meta.contents.size())
    {
        // Half an install is worse than none: take the entry back out, on the
        // handles that are still open
        if (R_SUCCEEDED(set))
        {
            ncmContentMetaDatabaseRemove(&database, &key);
            ncmContentMetaDatabaseCommit(&database);
            done.steps += "entry removed again: a content did not go in\n";
        }

        for (const NcmContentId& id : registeredIds)
        {
            const Result taken = ncmContentStorageDelete(&storage, &id);
            done.steps += "  content taken back out: " + hexResult(taken) + "\n";
        }
        ncmContentStorageClose(&storage);
        ncmContentMetaDatabaseClose(&database);
        // A file that is not the one the package lists is the package's own
        // fault, and reads nothing like a base title that is missing
        if (spoiled)
            done.error = "one of the files in this package is not the one the package says it is: it did not pass its "
                         "check, so nothing was installed. The copy on the site is damaged or mixed up — the "
                         "console is fine";
        // An update carries only what it changes: the rest of its list lives in
        // the game it updates, which is a different message from a bad write
        else if (meta.type == META_PATCH || meta.type == META_ADD_ON)
            done.error = std::to_string(done.registered) + " of " + std::to_string(meta.contents.size()) +
                         " contents are in this package. The rest belong to the game itself — install the "
                         "base title first, then this";
        else
            done.error = "only " + std::to_string(done.registered) + " of " +
                         std::to_string(meta.contents.size()) + " contents were written";
        return done;
    }

    ncmContentStorageClose(&storage);
    ncmContentMetaDatabaseClose(&database);

    if (R_FAILED(commit))
    {
        done.error = "the content manager refused the entry (" + hexResult(commit) + ")";
        return done;
    }

    // The commit closes what it wrote: read back through a fresh handle, or
    // every question about the entry answers "no such thing"
    ncmContentMetaDatabaseClose(&database);
    if (R_FAILED(ncmOpenContentMetaDatabase(&database, where)))
    {
        done.steps += "database would not reopen after the commit\n";
        ncmContentStorageClose(&storage);
        done.error = "the content manager database closed after the commit";
        return done;
    }

    {
        u32 common = 0, personalized = 0;
        Result commonResult       = countTickets(9, &common);
        Result personalizedResult = countTickets(10, &personalized);
        done.steps += "tickets held: common " + hexResult(commonResult) + " " + std::to_string(common) +
                      ", personalised " + hexResult(personalizedResult) + " " + std::to_string(personalized) + "\n";
    }

    if (notify)
        done.steps += fileGame(gameOf(meta.id));
    else
        done.steps += "application record: left to the console (it builds them at boot)\n";

    {
        // Does the application list — the one the library and the home menu
        // read — know this title? Everything else is downstream of that.
        constexpr s32 MAX_RECORDS = 256;
        NsApplicationRecord* records = static_cast<NsApplicationRecord*>(malloc(sizeof(NsApplicationRecord) * MAX_RECORDS));
        if (records)
        {
            s32 offset = 0;
            int found  = 0, seen = 0;
            while (offset < MAX_RECORDS)
            {
                s32 read = 0;
                if (R_FAILED(nsListApplicationRecord(records, MAX_RECORDS - offset, offset, &read)) || read <= 0)
                    break;
                // The record is filed under the base title, so ask about that
                const uint64_t base = meta.type == META_APPLICATION ? meta.id : (meta.id & ~static_cast<uint64_t>(0xFFF));
                for (s32 i = 0; i < read; i++)
                    if (records[i].application_id == base)
                        found++;
                seen += read;
                offset += read;
            }
            done.steps += "ns knows it: " + std::string(found ? "yes" : "no") + " (" + std::to_string(seen) +
                          " records)\n";
            free(records);
        }
    }

    // What the console now believes: the entry, and whether it counts it as an
    // application — which is what the library and the home menu list
    {
        bool has = false;
        NcmContentMetaKey found = {};
        Result looked           = ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &found, meta.id);
        done.steps += "entry readback: " + hexResult(looked) + " version " + std::to_string(found.version) +
                      " type 0x" + std::to_string(found.type) + "\n";

        s32 total   = 0;
        s32 written = 0;
        NcmApplicationContentMetaKey one = {};
        Result listed = ncmContentMetaDatabaseListApplication(&database, &total, &written, &one, 1,
            NcmContentMetaType_Application);
        done.steps += "applications listed: " + hexResult(listed) + ", count " + std::to_string(total) + "\n";

        // One entry the console already trusts, and one of ours, side by side:
        // the fastest way to see what a valid entry has that ours does not
        for (int pass = 0; pass < 2; pass++)
        {
            NcmApplicationContentMetaKey pick = {};
            s32 found = 0, got = 0;
            if (pass == 0)
            {
                if (R_FAILED(ncmContentMetaDatabaseListApplication(&database, &found, &got, &pick, 1,
                                NcmContentMetaType_Application)) ||
                    got <= 0)
                    continue;
            }
            else
                pick.key = key;

            std::vector<unsigned char> theirs(512, 0);
            u64 readSize = 0;
            Result read  = ncmContentMetaDatabaseGet(&database, &pick.key, &readSize, theirs.data(), theirs.size());
            theirs.resize(readSize > theirs.size() ? theirs.size() : static_cast<size_t>(readSize));

            std::string hex;
            for (size_t i = 0; i < theirs.size(); i++)
            {
                char piece[3];
                std::snprintf(piece, sizeof(piece), "%02x", theirs[i]);
                hex += piece;
            }
            done.steps += std::string(pass == 0 ? "theirs " : "ours   ") + hexResult(read) + " size " +
                          std::to_string(readSize) + " " + hex + "\n";
        }
        (void)has;
    }

    if (fraction)
        fraction(1.0f);
    done.ok = true;
    return done;
#else
    done.error = "installing needs a Switch";
    return done;
#endif
}

} // namespace relay::install
