// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — a title's cover, fetched once and kept as a thumbnail.

#include "core/covers.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/http.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#include <webp/decode.h>

namespace relay::covers
{

namespace
{

std::string folder()
{
    return relay::paths::join(relay::paths::cacheDir(), "covers");
}

bool endswith(const std::string& text, const char* tail)
{
    const size_t length = std::strlen(tail);
    return text.size() >= length && text.compare(text.size() - length, length, tail) == 0;
}

} // namespace

std::string pathFor(const std::string& titleId)
{
    return relay::paths::join(folder(), titleId + ".rgba");
}

bool ready(const std::string& titleId)
{
    return relay::files::exists(pathFor(titleId));
}

namespace
{

std::map<std::string, std::string> known;
bool loaded = false;

std::string mapFile()
{
    return relay::paths::join(relay::paths::cacheDir(), "art.tsv");
}

void loadMap()
{
    if (loaded)
        return;
    loaded = true;

    std::string text;
    if (!relay::files::readFile(mapFile(), text))
        return;

    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string line = text.substr(at, end - at);
        at                     = end + 1;

        const size_t tab = line.find('\t');
        if (tab == std::string::npos)
            continue;
        known[line.substr(0, tab)] = line.substr(tab + 1);
    }
}

} // namespace

std::string artFor(const std::string& titleId)
{
    loadMap();
    const auto found = known.find(titleId);
    return found == known.end() ? std::string() : found->second;
}

void rememberArt(const std::string& titleId, const std::string& url)
{
    if (titleId.empty() || url.empty())
        return;
    loadMap();
    if (known.insert_or_assign(titleId, url).second)
    {
        std::string text;
        for (const auto& entry : known)
            text += entry.first + "\t" + entry.second + "\n";
        relay::files::writeFile(mapFile(), text);
    }
}

bool thumbnails(const std::vector<unsigned char>& webp, std::vector<unsigned char>& pixels)
{
    // Scaled by the decoder itself: the console is small and a 1024-pixel
    // picture scaled by hand is a megabyte of work per cover
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config))
        return false;

    config.output.colorspace        = MODE_RGBA;
    config.options.use_scaling      = 1;
    config.options.scaled_width     = SIZE;
    config.options.scaled_height    = SIZE;
    config.options.no_fancy_upsampling = 1;

    if (WebPDecode(webp.data(), webp.size(), &config) != VP8_STATUS_OK)
        return false;

    const uint8_t* source = config.output.u.RGBA.rgba;
    const int stride      = config.output.u.RGBA.stride;

    pixels.assign(static_cast<size_t>(SIZE) * SIZE * 4, 0);
    for (int y = 0; y < SIZE && y < config.output.height; y++)
        std::memcpy(pixels.data() + static_cast<size_t>(y) * SIZE * 4, source + static_cast<size_t>(y) * stride,
            static_cast<size_t>(SIZE) * 4);

    WebPFreeDecBuffer(&config.output);
    return true;
}

void importFolder()
{
    const std::string incoming = relay::paths::join(relay::paths::cacheDir(), "covers-import");
    if (!relay::files::exists(incoming))
        return;

    relay::files::makeDirs(folder());

    for (const relay::files::Entry& entry : relay::files::list(incoming))
    {
        if (entry.directory)
            continue;
        const std::string to   = relay::paths::join(folder(), entry.name);
        const std::string from = relay::paths::join(incoming, entry.name);
        if (!relay::files::exists(to))
            relay::files::copyFile(from, to);
        relay::files::remove(from);
    }
}

namespace
{

/// A cover bundled with the app: the same picture the site serves, decoded
/// small and carried in the .nro, so a fresh card has artwork at once.
bool fromBundle(const std::string& titleId, std::vector<unsigned char>& pixels)
{
#ifdef __SWITCH__
    const std::string bundled = "romfs:/covers/" + titleId + ".webp";
    if (!relay::files::exists(bundled))
        return false;

    std::string bytes;
    if (!relay::files::readFile(bundled, bytes) || bytes.size() < 100)
        return false;

    std::vector<unsigned char> picture(bytes.begin(), bytes.end());
    return thumbnails(picture, pixels);
#else
    (void)titleId;
    (void)pixels;
    return false;
#endif
}

} // namespace

bool load(const std::string& titleId, const std::string& url, std::vector<unsigned char>& pixels)
{
    if (ready(titleId))
        return read(titleId, pixels);

    // Bundled covers are decoded on the spot rather than copied to the card:
    // 256 KB of pixels per title is half a gigabyte of cache for pictures the
    // .nro already carries
    if (fromBundle(titleId, pixels))
        return true;

    if (url.empty())
        return false;

    relay::files::makeDirs(folder());

    const std::string picture = relay::paths::join(folder(), titleId + ".webp");
    http::Download fetched = http::download(url, picture, {}, nullptr, {});
    if (!fetched.ok())
    {
        relay::files::remove(picture);
        return false;
    }

    std::vector<unsigned char> bytes(static_cast<size_t>(fetched.bytes));
    FILE* file = std::fopen(picture.c_str(), "rb");
    if (!file)
        return false;
    bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
    std::fclose(file);

    const bool decoded = thumbnails(bytes, pixels);
    relay::files::remove(picture);
    if (!decoded)
        return false;

    FILE* out = std::fopen(pathFor(titleId).c_str(), "wb");
    if (!out)
        return true; // drawn this time, kept next time
    std::fwrite(pixels.data(), 1, pixels.size(), out);
    std::fclose(out);
    return true;
}

bool read(const std::string& titleId, std::vector<unsigned char>& pixels)
{
    FILE* file = std::fopen(pathFor(titleId).c_str(), "rb");
    if (!file)
        return false;

    pixels.resize(static_cast<size_t>(SIZE) * SIZE * 4);
    const size_t read = std::fread(pixels.data(), 1, pixels.size(), file);
    std::fclose(file);
    return read == pixels.size();
}

} // namespace relay::covers
