// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the file operations the tabs share

#include "core/files.hpp"

#include "core/config.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace relay::files
{

std::vector<Entry> list(const std::string& dir)
{
    std::vector<Entry> entries;
    DIR* handle = opendir(dir.c_str());
    if (!handle)
        return entries;

    while (struct dirent* item = readdir(handle))
    {
        std::string name = item->d_name;
        if (name == "." || name == "..")
            continue;

        Entry entry;
        entry.name = name;
        entry.path = paths::join(dir, name);

        struct stat info;
        if (stat(entry.path.c_str(), &info) == 0)
        {
            entry.directory = S_ISDIR(info.st_mode);
            entry.size      = entry.directory ? 0 : static_cast<uint64_t>(info.st_size);
            entry.modified  = static_cast<uint64_t>(info.st_mtime);
        }
        entries.push_back(entry);
    }
    closedir(handle);

    std::sort(entries.begin(), entries.end(),
        [](const Entry& left, const Entry& right)
        {
            if (left.directory != right.directory)
                return left.directory;
            std::string a = left.name, b = right.name;
            for (char& c : a)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (char& c : b)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return a < b;
        });
    return entries;
}

bool makeDirs(const std::string& dir)
{
    if (dir.empty())
        return false;

    std::string current;
    size_t start = 0;
    // "sdmc:/a/b": the drive stays whole, the rest is made one folder at a time
    size_t colon = dir.find(':');
    if (colon != std::string::npos)
    {
        current = dir.substr(0, colon + 1);
        start   = colon + 1;
    }

    while (start <= dir.size())
    {
        size_t slash = dir.find('/', start);
        std::string part = slash == std::string::npos ? dir.substr(start) : dir.substr(start, slash - start);
        if (!part.empty())
        {
            current = current.empty() ? part : current + "/" + part;
            if (mkdir(current.c_str(), 0777) != 0 && errno != EEXIST)
                return false;
        }
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return true;
}

bool exists(const std::string& path)
{
    struct stat info;
    return stat(path.c_str(), &info) == 0;
}

bool isDirectory(const std::string& path)
{
    struct stat info;
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

uint64_t size(const std::string& path)
{
    struct stat info;
    if (stat(path.c_str(), &info) != 0 || S_ISDIR(info.st_mode))
        return 0;
    return static_cast<uint64_t>(info.st_size);
}

uint64_t modified(const std::string& path)
{
    struct stat info;
    if (stat(path.c_str(), &info) != 0)
        return 0;
    return static_cast<uint64_t>(info.st_mtime);
}

bool readFile(const std::string& path, std::string& out)
{
    out.clear();
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    char buffer[16384];
    size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
        out.append(buffer, read);
    std::fclose(file);
    return true;
}

bool moveFile(const std::string& from, const std::string& to)
{
    if (!exists(from) || exists(to))
        return false;
    return std::rename(from.c_str(), to.c_str()) == 0;
}

bool writeFile(const std::string& path, const std::string& data)
{
    makeDirs(paths::parent(path));
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    std::fclose(file);
    return ok;
}

bool copyFile(const std::string& from, const std::string& to, const std::function<void(uint64_t, uint64_t)>& progress)
{
    makeDirs(paths::parent(to));

    FILE* input = std::fopen(from.c_str(), "rb");
    if (!input)
        return false;
    FILE* output = std::fopen(to.c_str(), "wb");
    if (!output)
    {
        std::fclose(input);
        return false;
    }

    uint64_t total    = size(from);
    uint64_t written  = 0;
    std::vector<char> buffer(1024 * 64);
    bool ok = true;
    while (true)
    {
        size_t read = std::fread(buffer.data(), 1, buffer.size(), input);
        if (read == 0)
            break;
        if (std::fwrite(buffer.data(), 1, read, output) != read)
        {
            ok = false;
            break;
        }
        written += read;
        if (progress)
            progress(written, total);
    }

    std::fclose(input);
    std::fclose(output);
    if (!ok)
        ::remove(to.c_str());
    return ok;
}

bool remove(const std::string& path)
{
    struct stat info;
    if (stat(path.c_str(), &info) != 0)
        return false;

    if (!S_ISDIR(info.st_mode))
        return ::remove(path.c_str()) == 0;

    for (const Entry& entry : list(path))
        remove(entry.path);
    return rmdir(path.c_str()) == 0;
}

uint64_t totalSize(const std::string& path)
{
    struct stat info;
    if (stat(path.c_str(), &info) != 0)
        return 0;
    if (!S_ISDIR(info.st_mode))
        return static_cast<uint64_t>(info.st_size);

    uint64_t total = 0;
    for (const Entry& entry : list(path))
        total += totalSize(entry.path);
    return total;
}

std::string safeName(const std::string& name)
{
    std::string out;
    for (char c : name)
    {
        unsigned char byte = static_cast<unsigned char>(c);
        bool illegal = c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                       c == '>' || c == '|' || byte < 0x20 || byte == 0x7F;
        out += illegal ? '-' : c;
    }

    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    while (!out.empty() && out.front() == ' ')
        out.erase(out.begin());
    if (out.empty())
        out = "package";

    // A FAT name is 255 bytes: keep the extension, cut the middle out
    if (out.size() > 180)
    {
        size_t dot      = out.find_last_of('.');
        std::string ext = dot != std::string::npos && out.size() - dot <= 12 ? out.substr(dot) : "";
        out.resize(180 - ext.size());
        out += ext;
    }
    return out;
}

bool canHold(const std::string& folder, uint64_t size)
{
    makeDirs(folder);
    const std::string probe = paths::join(folder, ".relaynx-size-probe");
    FILE* file              = std::fopen(probe.c_str(), "wb");
    if (!file)
        return false;

    // A FAT32 volume refuses the length outright; exFAT records it without
    // writing a byte
    const bool fits = ftruncate(fileno(file), static_cast<off_t>(size)) == 0;
    std::fclose(file);
    ::remove(probe.c_str());
    return fits;
}

uint64_t freeSpace(const std::string& path)
{
    struct statvfs info;
    if (statvfs(path.c_str(), &info) != 0)
        return 0;
    return static_cast<uint64_t>(info.f_bavail) * static_cast<uint64_t>(info.f_frsize);
}

std::string human(uint64_t bytes)
{
    static const char* units[] = { "B", "KB", "MB", "GB", "TB" };
    double value = static_cast<double>(bytes);
    size_t unit  = 0;
    while (value >= 1024.0 && unit + 1 < 5)
    {
        value /= 1024.0;
        unit++;
    }
    char buffer[32];
    if (unit == 0)
        std::snprintf(buffer, sizeof(buffer), "%llu B", static_cast<unsigned long long>(bytes));
    else
        std::snprintf(buffer, sizeof(buffer), "%.1f %s", value, units[unit]);
    return buffer;
}

std::string humanRate(double bytesPerSecond)
{
    if (bytesPerSecond <= 0.0)
        return "";
    return human(static_cast<uint64_t>(bytesPerSecond)) + "/s";
}

} // namespace relay::files
