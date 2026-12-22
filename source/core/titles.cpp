// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the installed applications, as the library tab shows them

#include "core/titles.hpp"

#include "core/config.hpp"
#include "core/files.hpp"

#include <algorithm>
#include <cstdio>

#include <aurore/core/logger.hpp>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::titles
{

namespace
{

#ifdef __SWITCH__
std::string trim(const char* text, size_t length)
{
    size_t end = 0;
    while (end < length && text[end] != '\0')
        end++;
    while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\n'))
        end--;
    return std::string(text, end);
}

/// The size of an application's base content, from the content meta
/// database. Applications live on the console's memory or on the card.
uint64_t contentSize(uint64_t id)
{
    // The card only: the app never opens the console's own storage, for
    // reading or anything else
    for (NcmStorageId where : { NcmStorageId_SdCard })
    {
        NcmContentMetaDatabase meta;
        if (R_FAILED(ncmOpenContentMetaDatabase(&meta, where)))
            continue;

        NcmContentMetaKey key;
        uint64_t size = 0;
        if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&meta, &key, id)))
        {
            NcmContentStorage storage;
            if (R_SUCCEEDED(ncmOpenContentStorage(&storage, where)))
            {
                NcmContentInfo info;
                s32 written = 0;
                if (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&meta, &written, &info, 1, &key, 0)) && written > 0)
                {
                    s64 content = 0;
                    if (R_SUCCEEDED(ncmContentStorageGetSizeFromContentId(&storage, &content, &info.content_id)))
                        size = static_cast<uint64_t>(content);
                }
                ncmContentStorageClose(&storage);
            }
        }
        ncmContentMetaDatabaseClose(&meta);

        if (size > 0)
            return size;
    }
    return 0;
}

/// Whether this NAND holds the title's entry: the card, or the console's own
/// memory — read only, both ways. A record without one belongs to the other
/// NAND, which is what an emuMMC cloned from the console starts with.
bool installedHere(uint64_t id)
{
    for (NcmStorageId where : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser })
    {
        NcmContentMetaDatabase meta;
        if (R_FAILED(ncmOpenContentMetaDatabase(&meta, where)))
            continue;

        NcmContentMetaKey key;
        const bool found = R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&meta, &key, id));
        ncmContentMetaDatabaseClose(&meta);
        if (found)
            return true;
    }
    return false;
}

bool controlData(uint64_t id, NsApplicationControlData* data, uint64_t* size)
{
    return R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, data, sizeof(*data), size));
}
#endif

} // namespace

std::string Title::hex() const
{
    char buffer[20];
    std::snprintf(buffer, sizeof(buffer), "%016llX", static_cast<unsigned long long>(this->id));
    return buffer;
}

std::vector<Title> applications()
{
    std::vector<Title> titles;
    aurore::Logger::info("reading the application list");

#ifdef __SWITCH__
    // One page-aligned buffer for the whole listing: the console's IPC wants
    // large buffers in place, and 133 KB on the heap per call is needless
    static NsApplicationRecord records[120];
    alignas(0x1000) static NsApplicationControlData control;
    NsApplicationControlData* const data = &control;
    s32 offset = 0;

    while (true)
    {
        s32 read = 0;
        Result listed = nsListApplicationRecord(records, 120, offset, &read);
        if (R_FAILED(listed) || read <= 0)
        {
            if (R_FAILED(listed))
                aurore::Logger::warning("listing applications failed: 0x{:08X}", listed);
            break;
        }

        for (s32 i = 0; i < read; i++)
        {
            Title title;
            title.id = records[i].application_id;

            NacpLanguageEntry* entry = nullptr;
            uint64_t dataSize        = 0;
            if (controlData(title.id, data, &dataSize))
            {
                if (R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp, &entry)) && entry)
                {
                    title.name   = trim(entry->name, sizeof(entry->name));
                    title.author = trim(entry->author, sizeof(entry->author));
                }
                title.version = trim(data->nacp.display_version, sizeof(data->nacp.display_version));
            }
            if (title.name.empty())
            {
                char fallback[24];
                std::snprintf(fallback, sizeof(fallback), "%016llX", static_cast<unsigned long long>(title.id));
                title.name = fallback;
            }

            title.size     = contentSize(title.id);
            title.here     = installedHere(title.id);
            title.iconPath = cacheIcon(title.id);
            titles.push_back(std::move(title));
        }

        offset += read;
        if (read < 120)
            break;
    }
    aurore::Logger::info("{} applications found", static_cast<int>(titles.size()));

#endif

    std::sort(titles.begin(), titles.end(),
        [](const Title& left, const Title& right)
        {
            std::string a = left.name, b = right.name;
            for (char& c : a)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (char& c : b)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return a < b;
        });
    return titles;
}

std::string nameOf(uint64_t id)
{
#ifdef __SWITCH__
    alignas(0x1000) static NsApplicationControlData control;
    NsApplicationControlData* const data = &control;
    uint64_t size                        = 0;
    std::string name;
    if (controlData(id, data, &size))
    {
        NacpLanguageEntry* entry = nullptr;
        if (R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp, &entry)) && entry)
            name = trim(entry->name, sizeof(entry->name));
    }
    if (!name.empty())
        return name;
#endif
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%016llX", static_cast<unsigned long long>(id));
    return buffer;
}

std::string cacheIcon(uint64_t id)
{
    char hex[20];
    std::snprintf(hex, sizeof(hex), "%016llX", static_cast<unsigned long long>(id));
    std::string path = paths::join(paths::iconsDir(), std::string(hex) + ".jpg");
    if (files::exists(path) && files::size(path) > 0)
        return path;

#ifdef __SWITCH__
    alignas(0x1000) static NsApplicationControlData control;
    NsApplicationControlData* const data = &control;
    uint64_t size                        = 0;
    if (controlData(id, data, &size) && size > sizeof(NacpStruct))
    {
        size_t iconSize = static_cast<size_t>(size - sizeof(NacpStruct));
        // Only a whole JPEG reaches the decoder: a truncated one is worse
        // than no icon at all
        const unsigned char* icon = data->icon;
        if (iconSize > 4 && icon[0] == 0xFF && icon[1] == 0xD8 && icon[iconSize - 2] == 0xFF &&
            icon[iconSize - 1] == 0xD9)
        {
            files::writeFile(path, std::string(reinterpret_cast<const char*>(icon), iconSize));
            return path;
        }
    }
#endif
    return "";
}

bool launch(uint64_t id, std::string& error)
{
#ifdef __SWITCH__
    Result result = appletRequestLaunchApplication(id, nullptr);
    if (R_FAILED(result))
    {
        char message[64];
        std::snprintf(message, sizeof(message), "the console refused to start it (0x%08X)", result);
        error = message;
        return false;
    }
    return true;
#else
    (void)id;
    error = "starting titles needs a Switch";
    return false;
#endif
}

} // namespace relay::titles
