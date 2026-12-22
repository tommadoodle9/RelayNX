// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — reading what a package is, and handing it to DBI

#include "core/package.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/ncz.hpp"
#include "core/sources.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::package
{

namespace
{

uint32_t read32(const unsigned char* data)
{
    return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

uint64_t read64(const unsigned char* data)
{
    return static_cast<uint64_t>(read32(data)) | (static_cast<uint64_t>(read32(data + 4)) << 32);
}

bool readAt(FILE* file, uint64_t offset, void* buffer, size_t size)
{
    if (fseek(file, static_cast<long>(offset), SEEK_SET) != 0)
        return false;
    return std::fread(buffer, 1, size, file) == size;
}

/// The name table of a PFS0: a ticket among the names means the package
/// carries one, and installing it means importing it.
void readNames(FILE* file, uint64_t tableOffset, uint32_t tableSize, Package& package)
{
    if (tableSize == 0 || tableSize > 1024 * 1024)
        return;
    std::vector<char> table(tableSize + 1);
    if (!readAt(file, tableOffset, table.data(), tableSize))
        return;
    table[tableSize] = '\0';

    std::string all(table.data(), tableSize);
    if (all.find(".tik") != std::string::npos)
        package.ticket = true;
}

} // namespace

Package inspect(const std::string& path)
{
    Package package;
    package.path = path;
    package.name = paths::filename(path);
    package.size = files::size(path);

    std::string ext = paths::extension(path);
    if (ext == "nro")
        package.kind = "NRO";
    else if (ext == "xci")
        package.kind = "XCI";
    else if (ext == "nsz" || ext == "xcz")
        package.kind = "NSZ";

    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
    {
        package.error = "cannot be read";
        return package;
    }

    unsigned char header[16] = {};
    if (std::fread(header, 1, sizeof(header), file) == sizeof(header))
    {
        if (std::memcmp(header, "PFS0", 4) == 0)
        {
            // An NSZ is a PFS0 too: its name says which of the two it is
            if (package.kind != "NSZ")
                package.kind = "NSP";
            uint32_t count   = read32(header + 4);
            uint32_t strings = read32(header + 8);
            package.contents = static_cast<int>(count);

            uint64_t tableOffset = 16 + static_cast<uint64_t>(count) * 24;
            readNames(file, tableOffset, strings, package);
        }
        else if (std::memcmp(header, "HEAD", 4) == 0)
            package.kind = "XCI";
        else if (std::memcmp(header, "PKZ0", 4) == 0 || std::memcmp(header, "PKZ1", 4) == 0)
            package.kind = "NSZ";
    }
    std::fclose(file);
    return package;
}

Remote readRemote(const std::string& url, const std::vector<std::string>& headers)
{
    Remote remote;

    // The header states how many files follow and how long their names are
    std::string head;
    std::string error;
    if (!http::fetchRange(url, 0, 0x40, headers, head, &error))
    {
        remote.error = error.empty() ? "nothing came back" : error;
        return remote;
    }

    if (head.size() < 16)
    {
        remote.error = "the answer was too short to be a package";
        return remote;
    }
    const auto* bytes = reinterpret_cast<const unsigned char*>(head.data());

    if (std::memcmp(bytes, "PFS0", 4) == 0)
        remote.kind = "NSP";
    else if (std::memcmp(bytes, "HEAD", 4) == 0)
        remote.kind = "XCI";
    else
    {
        remote.error = "this is not a PFS0 package (a package starts with PFS0)";
        return remote;
    }

    if (remote.kind == "XCI")
    {
        remote.error = "XCI is not read yet: this step handles NSP and NSZ";
        return remote;
    }

    const uint32_t count   = read32(bytes + 4);
    const uint32_t strings = read32(bytes + 8);
    if (count == 0 || count > 4096)
    {
        remote.error = "the package claims " + std::to_string(count) + " files";
        return remote;
    }

    const uint64_t tableSize = static_cast<uint64_t>(count) * 24 + strings;
    std::string table;
    if (!http::fetchRange(url, 16, tableSize, headers, table, &error))
    {
        remote.error = error.empty() ? "the file table did not come back" : error;
        return remote;
    }
    if (table.size() < tableSize)
    {
        remote.error = "the file table is short: " + std::to_string(table.size()) + " of " +
                       std::to_string(tableSize) + " bytes";
        return remote;
    }

    const auto* rows    = reinterpret_cast<const unsigned char*>(table.data());
    const auto* names   = table.data() + static_cast<size_t>(count) * 24;
    const uint64_t data = 16 + tableSize;

    for (uint32_t i = 0; i < count; i++)
    {
        const auto* row     = rows + static_cast<size_t>(i) * 24;
        const uint64_t at   = read64(row);
        const uint64_t size = read64(row + 8);
        const uint32_t name = read32(row + 16);

        RemoteEntry entry;
        entry.offset = data + at;
        entry.size   = size;
        if (name < strings)
        {
            const char* start = names + name;
            entry.name        = std::string(start, strnlen(start, strings - name));
        }
        if (entry.name.empty())
            entry.name = "entry " + std::to_string(i);

        const bool nca = entry.name.size() > 4 && entry.name.compare(entry.name.size() - 4, 4, ".nca") == 0;
        const bool tik = entry.name.size() > 4 && entry.name.compare(entry.name.size() - 4, 4, ".tik") == 0;
        if (nca)
            remote.contents++;
        if (tik)
            remote.ticket = true;

        remote.bytes += entry.size;
        remote.entries.push_back(std::move(entry));
    }

    // What the contents are: an NCA that is still compressed has to be
    // decompressed before anything can be installed from it, and that is the
    // difference between a package Relay NX can read and one it cannot yet
    int probed = 0;
    for (RemoteEntry& entry : remote.entries)
    {
        const bool content = entry.name.size() > 4 && entry.name.compare(entry.name.size() - 4, 4, ".nca") == 0;
        if (!content || probed >= 2)
            continue;

        std::string magic;
        if (http::fetchRange(url, entry.offset, 16, headers, magic) && magic.size() >= 4)
            entry.magic = magic.substr(0, 4);
        probed++;
    }

    remote.ok = !remote.entries.empty();
    return remote;
}

Converted depack(const std::string& path, const std::function<void(const std::string&)>& progress,
    const std::function<void(float)>& fraction)
{
    Converted result;

    std::FILE* in = std::fopen(path.c_str(), "rb");
    if (!in)
    {
        result.error = "cannot open " + relay::paths::filename(path);
        return result;
    }

    unsigned char header[16] = {};
    if (std::fread(header, 1, sizeof(header), in) != sizeof(header) || std::memcmp(header, "PFS0", 4) != 0)
    {
        std::fclose(in);
        result.error = "not a package: no PFS0 index";
        return result;
    }
    const uint32_t count   = read32(header + 4);
    const uint32_t strings = read32(header + 8);
    if (count == 0 || count > 4096)
    {
        std::fclose(in);
        result.error = "the index claims " + std::to_string(count) + " files";
        return result;
    }

    std::vector<unsigned char> table(static_cast<size_t>(count) * 24 + strings);
    if (std::fread(table.data(), 1, table.size(), in) != table.size())
    {
        std::fclose(in);
        result.error = "the index is short";
        return result;
    }

    const unsigned char* rows = table.data();
    const char* names         = reinterpret_cast<const char*>(table.data()) + static_cast<size_t>(count) * 24;
    const uint64_t dataStart  = 16 + table.size();

    // A content is read where it already sits in the package, decompressed on
    // the way past, and written straight into the new package at its own
    // offset. The compressed copy, the temporary NCA and the second read that
    // this used to take are gone: two passes over the package, and one of them
    // only reads headers.
    relay::ncz::ByteSource source = [in](uint64_t at, size_t length, std::vector<unsigned char>& out, std::string& error)
    {
        out.resize(length);
        if (std::fseek(in, static_cast<long>(at), SEEK_SET) != 0 ||
            std::fread(out.data(), 1, length, in) != length)
        {
            error = "the package ended early";
            return false;
        }
        return true;
    };

    struct Part
    {
        std::string name;    ///< as it is stored in the package
        std::string stored;  ///< as it will be written in the new one
        uint64_t src   = 0; ///< where its bytes are in the package
        uint64_t size  = 0; ///< as they are stored there
        uint64_t dest  = 0; ///< where they go in the new one
        uint64_t out   = 0; ///< how much room they take there
        bool compressed = false;
        relay::ncz::Plan plan;
    };

    std::vector<Part> parts;
    parts.reserve(count);

    std::string outPath = path;
    if (outPath.size() > 4)
        outPath = outPath.substr(0, outPath.size() - 4) + ".unpacked.nsp";

    // First pass: how big each content is once it is whole, so the new index
    // can be written before any content is
    for (uint32_t i = 0; i < count; i++)
    {
        const unsigned char* row = rows + static_cast<size_t>(i) * 24;
        const uint32_t nameAt    = read32(row + 16);

        Part part;
        part.name = std::string(names + nameAt, strnlen(names + nameAt, strings - nameAt));
        part.stored = part.name;
        part.src  = dataStart + read64(row);
        part.size = read64(row + 8);
        part.out  = part.size;

        const bool ncz = part.name.size() > 4 && part.name.compare(part.name.size() - 4, 4, ".ncz") == 0;
        if (ncz)
        {
            const uint64_t base = part.src;
            relay::ncz::ByteSource where = [&source, base](uint64_t at, size_t length, std::vector<unsigned char>& out, std::string& error)
            {
                return source(base + at, length, out, error);
            };

            part.plan = relay::ncz::plan(where, part.size);
            if (!part.plan.ok)
            {
                std::fclose(in);
                result.error = part.name + ": " + part.plan.error;
                return result;
            }
            part.compressed = part.plan.compressed;
            part.out        = part.plan.compressed ? part.plan.bodySize + 0x4000 : part.size;
            if (part.compressed)
                part.stored = part.name.substr(0, part.name.size() - 4) + ".nca";
        }

        if (progress)
            progress("Reading " + part.name);
        parts.push_back(std::move(part));
    }

    uint64_t indexSize = 16 + static_cast<uint64_t>(count) * 24 + strings;
    uint64_t place     = indexSize;
    for (Part& part : parts)
    {
        part.dest = place;
        place += part.out;
    }

    std::FILE* out = std::fopen(outPath.c_str(), "wb");
    if (!out)
    {
        std::fclose(in);
        result.error = "cannot write " + relay::paths::filename(outPath);
        return result;
    }

    std::vector<unsigned char> index;
    index.reserve(static_cast<size_t>(indexSize));
    auto put32 = [&index](uint32_t value)
    {
        for (int i = 0; i < 4; i++)
            index.push_back(static_cast<unsigned char>((value >> (i * 8)) & 0xFF));
    };
    auto put64 = [&index](uint64_t value)
    {
        for (int i = 0; i < 8; i++)
            index.push_back(static_cast<unsigned char>((value >> (i * 8)) & 0xFF));
    };

    index.insert(index.end(), { 'P', 'F', 'S', '0' });
    put32(count);
    put32(strings);
    put32(0); // the four bytes of padding the format's header carries

    uint64_t nameAt = 0;
    for (const Part& part : parts)
    {
        put64(part.dest - indexSize);
        put64(part.out);
        put32(static_cast<uint32_t>(nameAt));
        put32(0);
        nameAt += part.stored.size() + 1;
    }
    for (const Part& part : parts)
    {
        index.insert(index.end(), part.stored.begin(), part.stored.end());
        index.push_back(0);
    }

    if (std::fwrite(index.data(), 1, index.size(), out) != index.size())
    {
        std::fclose(out);
        std::fclose(in);
        result.error = "cannot write the package index";
        return result;
    }

    uint64_t done  = index.size();
    uint64_t total = place;
    for (const Part& part : parts)
        total += 0;

    for (const Part& part : parts)
    {
        if (progress)
            progress((part.compressed ? "Taking apart " : "Copying ") + part.name);

        if (std::fseek(out, static_cast<long>(part.dest), SEEK_SET) != 0)
        {
            std::fclose(out);
            std::fclose(in);
            result.error = "cannot place " + part.name;
            return result;
        }

        if (!part.compressed)
        {
            std::vector<unsigned char> buffer(static_cast<size_t>(1) << 20);
            uint64_t left = part.out;
            uint64_t from = part.src;
            while (left > 0)
            {
                const size_t take = static_cast<size_t>(std::min<uint64_t>(left, buffer.size()));
                if (!source(from, take, buffer, result.error) ||
                    std::fwrite(buffer.data(), 1, take, out) != take)
                {
                    std::fclose(out);
                    std::fclose(in);
                    result.error = "could not copy " + part.name;
                    return result;
                }
                from += take;
                left -= take;
                done += take;
            }
            if (fraction && total)
                fraction(static_cast<float>(done) / static_cast<float>(total));
            continue;
        }

        const uint64_t base = part.src;
        relay::ncz::ByteSource where = [&source, base](uint64_t at, size_t length, std::vector<unsigned char>& bytes, std::string& error)
        {
            return source(base + at, length, bytes, error);
        };

        relay::ncz::ByteSink sink = [out, &done, fraction, total](const unsigned char* data, size_t length, std::string& error)
        {
            if (std::fwrite(data, 1, length, out) != length)
            {
                error = "the card would not take the content";
                return false;
            }
            done += length;
            if (fraction && total)
                fraction(static_cast<float>(done) / static_cast<float>(total));
            return true;
        };

        relay::ncz::Streamed made = relay::ncz::unpack(part.plan, where, sink);
        if (!made.ok)
        {
            std::fclose(out);
            std::fclose(in);
            result.error = part.name + ": " + made.error;
            return result;
        }

        // The format's own check: the digest has to start with the name
        std::string stem = part.name.substr(0, part.name.size() - 4);
        for (char& c : stem)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (made.hash.compare(0, 32, stem) != 0)
            result.verified = false;
    }

    std::fclose(out);
    std::fclose(in);

    result.ok    = true;
    result.path  = outPath;
    result.bytes = place;
    return result;
}

std::vector<Package> scan(const std::string& folder)
{
    std::vector<Package> packages;
    for (const files::Entry& entry : files::list(folder))
    {
        if (entry.directory)
            continue;
        if (!sources::isPackage(entry.name))
            continue;
        packages.push_back(inspect(entry.path));
    }
    return packages;
}

} // namespace relay::package

namespace relay::dbi
{

std::string defaultPath()
{
    return Config::get().dbiPath.empty() ? std::string("sdmc:/switch/dbi.nro") : Config::get().dbiPath;
}

namespace
{

bool namedDbi(const std::string& name, std::string& out)
{
    std::string lower;
    for (char c : name)
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower != "dbi.nro")
        return false;
    out = name;
    return true;
}

} // namespace

std::string find()
{
    std::string configured = Config::get().dbiPath;
    if (!configured.empty() && files::exists(configured))
        return configured;

    // Where DBI is put, and where hbmenu's own app folders keep it
    static const char* const places[] = {
        "sdmc:/switch/DBI.nro",
        "sdmc:/switch/dbi.nro",
        "sdmc:/switch/DBI/DBI.nro",
        "sdmc:/switch/DBI/dbi.nro",
        "sdmc:/switch/apps/DBI/DBI.nro",
        "sdmc:/switch/apps/DBI/dbi.nro",
        "sdmc:/DBI.nro",
        "sdmc:/dbi.nro",
    };
    for (const char* place : places)
        if (files::exists(place))
            return place;

    // Any folder under switch/ or switch/apps/ that holds one
    for (const std::string& folder : { std::string("sdmc:/switch"), std::string("sdmc:/switch/apps") })
    {
        for (const files::Entry& entry : files::list(folder))
        {
            std::string name;
            if (!entry.directory && namedDbi(entry.name, name))
                return entry.path;
            if (!entry.directory)
                continue;
            for (const files::Entry& inside : files::list(entry.path))
            {
                std::string inner;
                if (!inside.directory && namedDbi(inside.name, inner))
                    return inside.path;
            }
        }
    }
    return "";
}

std::vector<Location> locations()
{
    std::vector<Location> found;

    // DBI keeps one of these per build, and the console may have several:
    // /switch/DBI, /switch/DBI_EN, /switch/DBI_RU, or beside dbi.nro
    std::vector<std::string> files = {
        "sdmc:/switch/DBI/dbi.locations",
        "sdmc:/switch/dbi.locations",
    };
    for (const std::string& folder : { std::string("sdmc:/switch"), std::string("sdmc:/") })
    {
        for (const files::Entry& entry : files::list(folder))
        {
            if (!entry.directory)
                continue;
            std::string candidate = paths::join(entry.path, "dbi.locations");
            if (files::exists(candidate))
                files.push_back(candidate);
        }
    }

    // The desktop preview has none of those: it reads one beside its data
    files.push_back(paths::join(paths::appDir(), "dbi.locations"));

    for (const std::string& file : files)
    {
        std::string text;
        if (!files::readFile(file, text) || text.empty())
            continue;

        // DBI writes INI: a [Location_N] section with Name, Type and URL, and
        // settings elsewhere in the same shape are skipped because they name
        // no server
        Location location;
        auto flush = [&found, &location]()
        {
            if (location.url.empty())
                return;
            if (location.url.compare(0, 7, "http://") != 0 && location.url.compare(0, 8, "https://") != 0)
                return; // github:, sdmc:, mtp: — not something Relay NX can read
            if (location.name.empty())
                location.name = http::host(location.url);
            found.push_back(location);
            location = Location();
        };

        size_t at = 0;
        while (at <= text.size())
        {
            size_t lineEnd = text.find_first_of("\r\n", at);
            std::string line = lineEnd == std::string::npos ? text.substr(at) : text.substr(at, lineEnd - at);
            at = lineEnd == std::string::npos ? text.size() + 1 : lineEnd + 1;

            while (!line.empty() && (line.front() == ' ' || line.front() == '\t'))
                line.erase(line.begin());
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r'))
                line.pop_back();
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;

            if (line[0] == '[')
            {
                flush();
                continue;
            }

            size_t equals = line.find('=');
            if (equals == std::string::npos)
                continue;
            std::string key   = line.substr(0, equals);
            std::string value = line.substr(equals + 1);
            while (!value.empty() && value.front() == ' ')
                value.erase(value.begin());
            while (!value.empty() && value.back() == ' ')
                value.pop_back();

            std::string lower;
            for (char c : key)
                lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower == "name")
                location.name = value;
            else if (lower == "url")
                location.url = value;
            else if (lower == "type")
                location.type = value;
        }
        flush();
    }

    // DBI also remembers the last server it browsed, and for a repo that is
    // the paired address: /pair/<code> — the one that actually lists
    std::vector<std::string> configs = { "sdmc:/switch/dbi.config", "sdmc:/switch/DBI/dbi.config",
        paths::join(paths::appDir(), "dbi.config") };
    for (const std::string& folder : { std::string("sdmc:/switch"), std::string("sdmc:/") })
    {
        for (const files::Entry& entry : files::list(folder))
            if (entry.directory && files::exists(paths::join(entry.path, "dbi.config")))
                configs.push_back(paths::join(entry.path, "dbi.config"));
    }

    for (const std::string& config : configs)
    {
        std::string text;
        if (!files::readFile(config, text) || text.empty() || text.size() > 512 * 1024)
            continue;

        size_t at = 0;
        while (at < text.size())
        {
            size_t end = text.find_first_of("\r\n", at);
            std::string line = end == std::string::npos ? text.substr(at) : text.substr(at, end - at);
            at = end == std::string::npos ? text.size() + 1 : end + 1;

            std::string lower;
            for (char c : line)
                lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower.compare(0, 16, "last server url=") != 0)
                continue;

            std::string url = line.substr(16);
            while (!url.empty() && (url.front() == ' ' || url.front() == '\t'))
                url.erase(url.begin());
            while (!url.empty() && (url.back() == ' ' || url.back() == '\r' || url.back() == '\t'))
                url.pop_back();
            if (url.compare(0, 8, "https://") != 0 && url.compare(0, 7, "http://") != 0)
                continue;

            Location location;
            location.name = "notUltraNX (paired)";
            while (!url.empty() && url.back() == '/')
                url.pop_back();
            location.url  = url + "/";
            location.type = "ApacheHTTP";
            found.push_back(location);
        }
    }

    // The same server twice (one file per DBI build) is still one source
    std::vector<Location> unique;
    for (const Location& location : found)
    {
        bool known = false;
        for (const Location& kept : unique)
            known |= kept.url == location.url;
        if (!known)
            unique.push_back(location);
    }
    return unique;
}

Handoff chainload(const std::string& nroPath, const std::string& argument)
{
    Handoff handoff;
    std::string target = nroPath.empty() ? find() : nroPath;
    if (target.empty())
    {
        handoff.error = "DBI is not on the card: put dbi.nro in /switch/";
        return handoff;
    }
    if (!files::exists(target))
    {
        handoff.error = "no dbi.nro at " + paths::display(target);
        return handoff;
    }

#ifdef __SWITCH__
    if (!envHasNextLoad())
    {
        handoff.error = "the loader cannot hand off (run Relay NX from hbmenu)";
        return handoff;
    }

    // hbmenu hands over a path from the card's root, without "sdmc:": the
    // loader does not take a drive prefix, and crashes on one
    std::string next = target;
    if (next.compare(0, 6, "sdmc:/") == 0)
        next = next.substr(5);
    std::string args = argument.empty() ? next : argument;
    if (R_FAILED(envSetNextLoad(next.c_str(), args.c_str())))
    {
        handoff.error = "the loader refused the hand-off";
        return handoff;
    }
    handoff.ok = true;
    return handoff;
#else
    handoff.error = "handing off needs a Switch";
    return handoff;
#endif
}

} // namespace relay::dbi
