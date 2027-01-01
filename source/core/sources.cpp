// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — source adapters: how a server's listing becomes a list of
// packages (docs/sources.md)

#include "core/sources.hpp"

#include "core/config.hpp"
#include "core/console.hpp"
#include "core/covers.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/json.hpp"
#include "core/titles.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <set>

namespace relay::sources
{

namespace
{

std::string lower(std::string text)
{
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// The source as it is asked: with the console's own device header when the
/// source carries no account's token. A site that knows consoles by serial
/// and device id refuses everything else with a 401, and the whole-catalogue
/// read went out without it while single pages carried it.
Source withIdentity(Source source)
{
    bool authorized = false;
    for (const std::string& header : source.headers)
        authorized |= header.compare(0, 14, "Authorization:") == 0;

    if (!authorized)
        if (const std::string device = relay::console::deviceHeaderFor(relay::http::host(source.url)); !device.empty())
            source.headers.push_back(device);
    return source;
}

std::string decodeUrl(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); i++)
    {
        if (text[i] == '%' && i + 2 < text.size())
        {
            auto hex = [](char c) -> int
            {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                return -1;
            };
            int high = hex(text[i + 1]);
            int low  = hex(text[i + 2]);
            if (high >= 0 && low >= 0)
            {
                out += static_cast<char>((high << 4) | low);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

std::string encodeQuery(const std::string& text)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~')
            out += static_cast<char>(c);
        else
        {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0x0F];
        }
    }
    return out;
}

std::string decodeEntities(std::string text)
{
    struct Entity
    {
        const char* code;
        const char* text;
    };
    static const Entity entities[] = {
        { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&#39;", "'" }, { "&apos;", "'" },
    };
    for (const Entity& entity : entities)
    {
        size_t at = 0;
        while ((at = text.find(entity.code, at)) != std::string::npos)
        {
            text.replace(at, std::strlen(entity.code), entity.text);
            at += std::strlen(entity.text);
        }
    }
    return text;
}

Item makeItem(const std::string& base, const std::string& link, const std::string& title, uint64_t size,
    const std::string& version = "")
{
    Item item;
    item.url      = http::resolve(base, decodeEntities(decodeUrl(link)));
    item.title    = title.empty() ? relay::paths::filename(item.url) : title;
    item.filename = relay::paths::filename(item.url);
    item.size     = size;
    item.version  = version;
    return item;
}

// <base>/catalog.json, or the URL itself when it already names a file
// A repository's releases, as DBI lists firmware: every file a release carries,
// newest first. `github:owner/repo` is what the source says; the API is asked.
// A shop built on the common tools: Tinfoil's custom index is a list of files
// and directories, and DBI's is a plain list of URLs. Both are read here, so a
// server that speaks either works without a new adapter.
Catalog readShopIndex(const Source& source)
{
    Catalog catalog;
    catalog.sourceName = source.name;
    catalog.adapter    = "shop index";

    http::Response response = http::get(source.url, source.headers, 25);
    if (!response.ok())
    {
        catalog.error = response.error.empty()
                            ? http::host(source.url) + " answered " + std::to_string(response.status)
                            : response.error;
        return catalog;
    }

    struct Page
    {
        std::string url;
        uint64_t size = 0;
    };
    std::vector<Page> pages;

    json::Value root;
    std::string error;
    if (json::parse(response.body, root, &error) && root.isObject())
    {
        // Tinfoil: files may be strings or {url, size}, directories are walked
        // once — enough for the layout every one of these servers uses
        for (const char* key : { "files", "directories" })
        {
            const json::Value* list = root.find(key);
            if (!list || !list->isArray())
                continue;
            for (const json::Value& entry : list->asArray())
            {
                if (entry.isString())
                    pages.push_back({ entry.asString(), 0 });
                else if (const json::Value* url = entry.find("url"); url && url->isString())
                {
                    const json::Value* size = entry.find("size");
                    pages.push_back({ url->asString(), size ? static_cast<uint64_t>(size->asInt(0)) : 0 });
                }
            }
        }
    }
    else if (!response.body.empty() && response.body[0] != '{' && response.body[0] != '[')
    {
        // DBI: one URL a line, sometimes with the size after it. A body that
        // is JSON is somebody else's index, not this one
        size_t at = 0;
        while (at < response.body.size())
        {
            size_t end = response.body.find('\n', at);
            if (end == std::string::npos)
                end = response.body.size();
            std::string line = response.body.substr(at, end - at);
            at               = end + 1;
            const size_t href = line.find("://");
            if (href == std::string::npos)
                continue;
            const size_t start = line.find_last_of(" \t\"'<", href);
            std::string url    = line.substr(start == std::string::npos ? 0 : start + 1);
            while (!url.empty() && (url.back() == '"' || url.back() == '\'' || url.back() == '>' || url.back() == '\r'))
                url.pop_back();
            if (!url.empty())
                pages.push_back({ url, 0 });
        }
    }

    // Where a relative entry is relative to: the index's own directory
    std::string base = source.url;
    const size_t scheme = base.find("://");
    if (scheme != std::string::npos)
    {
        const size_t last = base.find_last_of('/');
        base = last > scheme + 2 ? base.substr(0, last + 1) : base + "/";
    }

    for (const Page& page : pages)
    {
        const std::string& entry = page.url;
        // A custom index puts the display name after a '#', and its files are
        // often relative to the index itself
        std::string url   = entry;
        std::string label = url.substr(url.find_last_of('/') + 1);
        const size_t hash = url.find('#');
        if (hash != std::string::npos)
        {
            label = decodeUrl(url.substr(hash + 1));
            url   = url.substr(0, hash);
        }
        else
        {
            label = decodeUrl(label);
        }

        if (url.compare(0, 4, "http") != 0)
            url = base + (url.empty() || url[0] != '/' ? url : url.substr(1));

        // A directory the index names is asked once and its files kept
        if (!url.empty() && url.back() == '/')
        {
            http::Response listing = http::get(url, source.headers, 25);
            if (!listing.ok())
                continue;

            size_t at = 0;
            while (at < listing.body.size())
            {
                size_t end = listing.body.find('\n', at);
                if (end == std::string::npos)
                    end = listing.body.size();
                std::string line = listing.body.substr(at, end - at);
                at               = end + 1;

                const size_t href = line.find("href=\"");
                if (href == std::string::npos)
                    continue;
                const size_t name_at = href + 6;
                const size_t close   = line.find('"', name_at);
                if (close == std::string::npos)
                    continue;

                const std::string name = line.substr(name_at, close - name_at);
                if (name.empty() || name[0] == '?' || name.find('.') == std::string::npos)
                    continue;

                Item item;
                item.title    = name;
                item.filename = name;
                item.url      = url + name;
                catalog.items.push_back(std::move(item));
            }
            continue;
        }

        Item item;
        item.url      = url;
        item.size     = page.size;
        item.filename = label.empty() ? url.substr(url.find_last_of('/') + 1) : label;

        // The name a shop writes is "Game Name [title id][region][v123]": the
        // title is what comes before the first bracket, and the tags after it
        // are read for the badge rather than shown as part of the name
        std::string shown = item.filename;
        const size_t bracket = shown.find(" [");
        if (bracket != std::string::npos)
        {
            const std::string tags = shown.substr(bracket);
            shown.resize(bracket);
            const size_t version   = tags.find("[v");
            if (version != std::string::npos)
            {
                const size_t close = tags.find(']', version);
                if (close != std::string::npos)
                    item.version = tags.substr(version + 1, close - version - 1);
            }
        }
        if (shown.empty())
            shown = item.filename;
        item.title = shown;
        catalog.items.push_back(std::move(item));
    }

    if (catalog.items.empty())
        catalog.error = "this index lists no files";
    catalog.titles = static_cast<int>(catalog.items.size());
    return catalog;
}

Catalog readGithubReleases(const Source& source)
{
    Catalog catalog;
    catalog.sourceName = source.name;
    catalog.adapter    = "github releases";

    std::string where = source.url;
    if (where.compare(0, 7, "github:") == 0)
        where = "https://api.github.com/repos/" + where.substr(7) + "/releases";
    if (where.find("/releases") == std::string::npos)
        where += "/releases";

    http::Response response = http::get(where, source.headers, 30, "RelayNX");
    if (!response.ok())
    {
        catalog.error = response.error.empty()
                            ? http::host(where) + " answered " + std::to_string(response.status)
                            : response.error;
        return catalog;
    }

    json::Value root;
    std::string error;
    if (!json::parse(response.body, root, &error) || !root.isArray())
    {
        catalog.error = "this is not a release list: " + error;
        return catalog;
    }

    for (const json::Value& release : root.asArray())
    {
        if (!release.isObject())
            continue;

        const json::Value* tagValue = release.find("tag_name");
        const std::string tag       = tagValue && tagValue->isString() ? tagValue->asString() : "";
        const json::Value* assets = release.find("assets");
        if (!assets || !assets->isArray())
            continue;

        for (const json::Value& asset : assets->asArray())
        {
            const json::Value* url  = asset.find("browser_download_url");
            const json::Value* name = asset.find("name");
            if (!url || !url->isString() || !name || !name->isString())
                continue;

            Item item;
            const std::string file = name->asString();
            item.title             = tag.empty() ? file : file + "  " + tag;
            item.filename          = file;
            item.url      = url->asString();
            item.version  = tag;
            if (const json::Value* size = asset.find("size"))
                item.size = static_cast<uint64_t>(size->asInt(0));
            catalog.items.push_back(std::move(item));
        }
        catalog.titles++;
    }

    if (catalog.items.empty())
        catalog.error = "this release carries no files";
    return catalog;
}

Catalog readIndexJson(const Source& source)
{
    Catalog catalog;
    catalog.sourceName = source.name;
    catalog.adapter    = "index-json";

    std::string url = source.url;
    if (url.size() < 5 || lower(url.substr(url.size() - 5)) != ".json")
    {
        std::string base = url;
        if (!base.empty() && base.back() != '/')
            base += "/";
        url = base + "catalog.json";
    }

    http::Response response = http::get(url, source.headers, 20);
    if (!response.ok())
    {
        if (response.status == 401 || response.status == 403)
            catalog.error = http::host(source.url) + " answered " + std::to_string(response.status) +
                ": this server wants a token. Give the source an Authorization header.";
        else
            catalog.error = response.error.empty() ? "no catalog.json on " + http::host(source.url) : response.error;
        return catalog;
    }

    json::Value root;
    std::string error;
    if (!json::parse(response.body, root, &error))
    {
        catalog.error = "catalog.json is not JSON: " + error;
        return catalog;
    }

    const json::Value* list = nullptr;
    if (root.isArray())
        list = &root;
    else if (const json::Value* items = root.find("items"))
        list = items;

    if (!list || !list->isArray())
    {
        catalog.error = "catalog.json has no items";
        return catalog;
    }

    for (const json::Value& entry : list->asArray())
    {
        if (!entry.isObject())
            continue;
        const json::Value* link = entry.find("url");
        if (!link || !link->isString() || link->asString().empty())
            continue;

        const json::Value* title   = entry.find("title");
        const json::Value* name    = entry.find("name");
        const json::Value* size    = entry.find("size");
        const json::Value* version = entry.find("version");

        std::string label;
        if (title && title->isString())
            label = title->asString();
        else if (name && name->isString())
            label = name->asString();

        Item item = makeItem(response.url.empty() ? url : response.url, link->asString(), label,
            size ? static_cast<uint64_t>(size->asInt(0)) : 0,
            version && version->isString() ? version->asString() : "");
        if (isPackage(item.filename) || !label.empty())
            catalog.items.push_back(std::move(item));
    }

    if (catalog.items.empty())
        catalog.error = "catalog.json lists no packages";
    return catalog;
}

namespace
{

/// Every package URL found in `body`, relative to `base`: anchors first, then
/// any quoted string that names a package — an inline JSON payload, a script
/// that carries its list in the page, a plain-text index.
void collectLinks(const std::string& base, const std::string& body, std::vector<Item>& into)
{
    size_t at = 0;
    while ((at = body.find("href", at)) != std::string::npos)
    {
        size_t quote = body.find_first_of("\"'", at);
        if (quote == std::string::npos)
            break;
        char endChar = body[quote];
        size_t close = body.find(endChar, quote + 1);
        if (close == std::string::npos)
            break;

        std::string link = body.substr(quote + 1, close - quote - 1);
        at = close + 1;
        if (link.empty() || link[0] == '#')
            continue;
        if (isPackage(relay::paths::filename(decodeUrl(link))))
            into.push_back(makeItem(base, link, "", 0));
    }

    // The same, for a body whose list is data rather than markup
    at = 0;
    while (at < body.size())
    {
        char quote = body[at];
        if (quote != '"' && quote != '\'')
        {
            at++;
            continue;
        }
        size_t close = body.find(quote, at + 1);
        if (close == std::string::npos)
            break;

        std::string text = body.substr(at + 1, close - at - 1);
        at = close + 1;
        if (text.size() < 5 || text.size() > 1024)
            continue;

        // JSON escapes a slash: "https:\/\/host\/a.nsp"
        std::string unescaped;
        for (size_t i = 0; i < text.size(); i++)
        {
            if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '/')
                continue;
            unescaped += text[i];
        }

        if (!isPackage(relay::paths::filename(decodeUrl(unescaped))))
            continue;
        if (unescaped.find(' ') != std::string::npos && unescaped.find('/') == std::string::npos)
            continue; // a sentence that happens to end in .nsp
        into.push_back(makeItem(base, unescaped, "", 0));
    }

    std::sort(into.begin(), into.end(), [](const Item& left, const Item& right)
        { return lower(left.url) < lower(right.url); });
    into.erase(std::unique(into.begin(), into.end(), [](const Item& left, const Item& right)
                   { return left.url == right.url; }),
        into.end());
}

} // namespace

// A game's own page on the site: the base and its update, with whatever the
// page says they are. DBI takes these addresses, so Relay NX does too.
Catalog readGamePage(const Source& source)
{
    Catalog catalog;
    catalog.sourceName = source.name;
    catalog.adapter    = "game page";

    http::Response response = http::get(source.url, source.headers, 25);
    if (!response.ok())
    {
        catalog.error = response.error.empty() ? "no answer from " + http::host(source.url) : response.error;
        return catalog;
    }

    // The name, for a list that says something other than a title id
    std::string name;
    size_t title_at = response.body.find("<title>");
    if (title_at != std::string::npos)
    {
        size_t close = response.body.find("</title>", title_at);
        if (close != std::string::npos)
        {
            name = response.body.substr(title_at + 7, close - title_at - 7);
            // "Game · notUltraNX"
            size_t dash = name.find(" \xc2\xb7 ");
            if (dash != std::string::npos)
                name.resize(dash);
            while (!name.empty() && name.front() == ' ')
                name.erase(name.begin());
        }
    }
    if (name.empty())
        name = relay::paths::filename(source.url);

    // Every download link the page offers
    size_t at = 0;
    while ((at = response.body.find("api.ultranx.ru/games/download/", at)) != std::string::npos)
    {
        size_t end = response.body.find_first_of("\"'<> ", at);
        std::string link = response.body.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at += link.size();

        const bool base    = link.size() > 5 && link.substr(link.size() - 5) == "/base";
        const bool update  = link.size() > 7 && link.substr(link.size() - 7) == "/update";
        if (!base && !update)
            continue;

        bool known = false;
        for (const Item& item : catalog.items)
            known |= item.url == "https://" + link;
        if (known)
            continue;

        Item item;
        item.url = "https://" + link;
        if (base)
        {
            item.title    = name;
            item.filename = name + ".nsp";
        }
        else
        {
            item.title    = name + " \u2014 update";
            item.filename = name + " update.nsp";
        }
        catalog.items.push_back(std::move(item));
    }

    if (!catalog.items.empty())
        catalog.titles = 1;
    else
        catalog.error = "no download links on this page";
        // What it answered instead: a source with an adapter of its own says so
        // here, and the first of its body goes to the log to be read
        if (!response.body.empty())
        {
            relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "sources.txt"),
                "unparsed answer, " + std::to_string(response.body.size()) + " bytes:\n" +
                    response.body.substr(0, 400) + "\n");
            catalog.error += ": it answered " + std::to_string(response.body.size()) + " bytes, starting \"" +
                             response.body.substr(0, 120) + "\"";
        }
    return catalog;
}

// A catalogue of games as JSON: notUltraNX's own API, where each title id
// carries its base, its update and its download routes
Catalog readUltranx(const Source& source, const Query& query)
{
    Catalog catalog;
    catalog.sourceName = source.name;
    catalog.adapter    = "ultranx";

    std::string url = source.url;
    // A source may carry a query of its own: a saved search
    std::string carried;
    if (size_t question = url.find('?'); question != std::string::npos)
    {
        carried = url.substr(question + 1);
        url     = url.substr(0, question);
    }
    while (!url.empty() && url.back() == '/')
        url.pop_back();
    if (url.size() < 6 || url.substr(url.size() - 6) != "/games")
        url += "/games";

    // The service pages and searches: limit, offset, search
    std::string ask = url + "/?limit=" + std::to_string(query.limit) + "&offset=" + std::to_string(query.offset);
    if (!carried.empty())
        ask += "&" + carried;
    if (!query.search.empty())
        ask += "&search=" + encodeQuery(query.search);

    http::Response response = http::get(ask, source.headers, 45, "Switch-DBI");
    if (!response.ok())
        response = http::get(ask, source.headers, 45);

    if (!response.ok())
    {
        if (response.status == 401 || response.status == 403)
            catalog.error = http::host(url) +
                            " answered " + std::to_string(response.status) +
                            ": it wants a linked console. Pair one on the site, then reload.";
        else
            catalog.error = response.error.empty() ? "no answer from " + http::host(url) : response.error;
        return catalog;
    }

    json::Value root;
    std::string error;
    if (!json::parse(response.body, root, &error) || !root.isObject())
    {
        catalog.error = "the catalogue is not JSON: " + (error.empty() ? std::string("unknown shape") : error);
        return catalog;
    }

    // A name is written once per language: take English, then Russian, then any
    auto text = [](const json::Value* value) -> std::string
    {
        if (!value)
            return "";
        if (value->isString())
            return value->asString();
        if (!value->isObject())
            return "";
        for (const char* key : { "en", "ru" })
            if (const json::Value* named = value->find(key))
                if (named->isString() && !named->asString().empty())
                    return named->asString();
        for (const auto& entry : value->asObject())
            if (entry.second.isString() && !entry.second.asString().empty())
                return entry.second.asString();
        return "";
    };

    const std::string origin = [&url]()
    {
        size_t scheme = url.find("://");
        size_t slash  = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
        return slash == std::string::npos ? url : url.substr(0, slash);
    }();

    for (const auto& entry : root.asObject())
    {
        const std::string& titleId = entry.first;
        const json::Value& game    = entry.second;
        if (!game.isObject())
            continue;
        catalog.titles++;

        std::string name = text(game.find("name"));
        if (name.empty())
            name = titleId;

        const json::Value* files = game.find("files");
        if (!files || !files->isObject())
            continue;

        bool base   = files->find("has_base") && files->find("has_base")->asBool();
        bool update = files->find("has_update") && files->find("has_update")->asBool();

        if (base)
        {
            Item item;
            item.title    = name;
            item.url      = origin + "/games/download/" + titleId + "/base";
            item.filename = name + ".nsp";
            if (const json::Value* size = files->find("base_size"))
                item.size = static_cast<uint64_t>(size->asInt(0));
            if (const json::Value* ext = files->find("base_extension"))
                item.filename = name + " [" + titleId + "]." + ext->asString("nsp");
            // The cover the site shows for it, if it has one
            item.titleId = titleId;
            if (const json::Value* icon = game.find("icon_url"); icon && icon->isString())
                item.art = origin + icon->asString();
            else if (const json::Value* banner = game.find("banner_url"); banner && banner->isString())
                item.art = origin + banner->asString();
            catalog.items.push_back(std::move(item));
        }

        if (update)
        {
            Item item;
            item.title = name + " — update";
            if (const json::Value* version = files->find("update_version"))
                item.version = version->asString();
            item.url      = origin + "/games/download/" + titleId + "/update";
            item.filename = name + " [" + titleId + "] update.nsp";
            if (const json::Value* size = files->find("update_size"))
                item.size = static_cast<uint64_t>(size->asInt(0));
            // An update wears its game's cover
            item.titleId = titleId;
            if (const json::Value* icon = game.find("icon_url"); icon && icon->isString())
                item.art = origin + icon->asString();
            catalog.items.push_back(std::move(item));
        }

        // Downloadable content, one row each: the site routes them through the
        // game's own id, and a game with several is asked for by index
        const json::Value* dlcs = files->find("dlcs");
        if (dlcs && dlcs->isArray())
        {
            const size_t many = dlcs->size();
            size_t index      = 0;
            for (const json::Value& dlc : dlcs->asArray())
            {
                if (!dlc.isObject())
                {
                    index++;
                    continue;
                }

                Item item;
                const json::Value* label = dlc.find("name");
                if (label && label->isString() && !label->asString().empty())
                    item.filename = label->asString();
                else
                    item.filename = name + " [" + titleId + "] dlc.nsp";

                item.title    = name + " — DLC";
                if (many > 1)
                    item.title += " " + std::to_string(index + 1);
                // Each extra has an address of its own on the site — "dlc", "dlc-<id>:<hash>"
                // — and a bare "/dlc" is not a route at all: it answers with
                // an empty body, which reads like a finished download
                const json::Value* resource = dlc.find("resource_id");
                if (resource && resource->isString() && !resource->asString().empty())
                {
                    std::string route;
                    for (char c : resource->asString())
                    {
                        if (c == ':')
                            route += "%3A";
                        else
                            route += c;
                    }
                    item.url = origin + "/games/download/" + titleId + "/" + route;
                }
                else
                    item.url = origin + "/games/download/" + titleId + "/dlc" +
                               (many > 1 ? "?index=" + std::to_string(index) : "");
                item.titleId  = titleId;
                if (const json::Value* size = dlc.find("size"))
                    item.size = static_cast<uint64_t>(size->asInt(0));
                if (const json::Value* icon = game.find("icon_url"); icon && icon->isString())
                    item.art = origin + icon->asString();
                catalog.items.push_back(std::move(item));
                index++;
            }
        }
    }

    // Remember which title id owns which cover: another source with no
    // artwork of its own borrows these
    for (const Item& item : catalog.items)
        if (!item.art.empty())
            relay::covers::rememberArt(item.titleId, item.art);

    if (catalog.items.empty())
        catalog.error = "the catalogue lists no packages";
    return catalog;
}

// The page a source answers with, and the packages in it: an anchor list, or
// the data behind a page that draws its list with script. A backend written
// for one installer is asked again as that installer when nothing is found.
Catalog readHtmlLinks(const Source& source)
{
    Catalog catalog;
    catalog.sourceName = source.name;
    catalog.adapter    = "html-links";

    struct Attempt
    {
        std::string agent; // "" for the app's own name
        std::string note;
    };
    // A backend that answers a landing page the first time and a listing once
    // its session cookie is set needs the same address asked twice, so each
    // name is tried twice before the next one
    std::vector<Attempt> attempts;
    if (!source.userAgent.empty())
        attempts = { { source.userAgent, "" }, { source.userAgent, " (second ask)" } };
    else
        attempts = { { "", "" },
            { "", " (second ask)" },
            { "Switch-DBI", " (asked as Switch-DBI)" },
            { "Switch-DBI", " (asked as Switch-DBI, second ask)" } };

    std::string lastError;
    std::string lastStatus;
    for (const Attempt& attempt : attempts)
    {
        http::Response response = http::get(source.url, source.headers, 25, attempt.agent);
        if (!response.ok())
        {
            if (response.status == 401 || response.status == 403)
            {
                const std::string why = relay::console::deviceHeaderProblem(source.url);
                catalog.error = http::host(source.url) + " answered " + std::to_string(response.status) +
                    (why.empty() ? std::string(": it wants an account's session, or a linked console")
                                 : ": the console could not identify itself — " + why);
            }
            else
                catalog.error = response.error.empty() ? "no answer from " + http::host(source.url) : response.error;
            lastError = catalog.error;
            continue;
        }

        std::string base = response.url.empty() ? source.url : response.url;
        if (!base.empty() && base.back() != '/')
            base += "/";

        collectLinks(base, response.body, catalog.items);
        if (!catalog.items.empty())
        {
            catalog.adapter += attempt.note;
            catalog.error.clear();
            return catalog;
        }

        // Nothing on the page: what it is, and where the whole answer was kept
        std::string dump = relay::paths::join(relay::paths::logsDir(), "last-page.txt");
        files::writeFile(dump,
            "GET " + source.url + "\nstatus " + std::to_string(response.status) + "\ncontent-type " +
                response.contentType + "\nlength " + std::to_string(response.body.size()) + "\n\n" + response.body);

        // A DBI repo link is a pairing address: DBI links a console with a
        // code and browses the catalog itself, so there is nothing here
        std::string probe = response.body;
        for (char& c : probe)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (probe.find("pairing code") != std::string::npos || probe.find("/pair/") != std::string::npos ||
            probe.find("dbi repo") != std::string::npos)
        {
            catalog.error = "This is a DBI repo address, not a listing: DBI pairs a console with a pairing code "
                            "and browses that catalog itself. Set the repo up in DBI once, then Sources → Reload "
                            "DBI's servers brings it here.";
            return catalog;
        }

        lastStatus = "the page answered " + std::to_string(response.status) +
                     (response.contentType.empty() ? "" : " (" + response.contentType + ")") + ", " +
                     std::to_string(response.body.size()) + " bytes, saved to " +
                     relay::paths::display(dump);
        lastError = "no packages linked on this page — " + lastStatus;
    }

    catalog.error = lastError.empty() ? "no packages linked on this page" : lastError;
    return catalog;
}

} // namespace


namespace
{

std::string field(const std::string& text)
{
    std::string out;
    for (char c : text)
        out += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    return out;
}

std::string catalogueCache()
{
    relay::files::makeDirs(relay::paths::cacheDir());
    return relay::paths::join(relay::paths::cacheDir(), "catalogue.tsv");
}

bool readCache(const std::string& path, Catalog& catalog, unsigned long long maxAge)
{
    if (!relay::files::exists(path))
        return false;

    const uint64_t when = relay::files::modified(path);
    const uint64_t now  = static_cast<uint64_t>(time(nullptr));
    if (when == 0 || (now > when && now - when > maxAge))
        return false;

    std::string text;
    if (!relay::files::readFile(path, text) || text.empty())
        return false;

    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        std::string line = end == std::string::npos ? text.substr(at) : text.substr(at, end - at);
        at = end == std::string::npos ? text.size() + 1 : end + 1;
        if (line.empty())
            continue;

        // title, file name, url, size, version, cover, title id
        std::string parts[7];
        size_t field_at = 0;
        int index       = 0;
        while (index < 7 && field_at <= line.size())
        {
            size_t tab = line.find('\t', field_at);
            parts[index++] = line.substr(field_at, tab == std::string::npos ? std::string::npos : tab - field_at);
            if (tab == std::string::npos)
                break;
            field_at = tab + 1;
        }
        if (parts[2].empty())
            continue;

        // A cache from before the artwork columns were kept is no good: the
        // whole file is dropped and read again, so covers appear
        if (parts[5].empty() && parts[6].empty())
        {
            catalog.items.clear();
            catalog.error = "the cached catalogue is out of date";
            return false;
        }

        Item item;
        item.title    = parts[0];
        item.filename = parts[1];
        item.url      = parts[2];
        item.size     = std::strtoull(parts[3].c_str(), nullptr, 10);
        item.version  = parts[4];
        item.art      = parts[5];
        item.titleId  = parts[6];
        catalog.items.push_back(std::move(item));
    }

    catalog.adapter = "ultranx (cached)";
    // Games, not packages: a base and its update are one game
    std::vector<std::string> seen;
    for (const Item& item : catalog.items)
        if (!item.titleId.empty() && std::find(seen.begin(), seen.end(), item.titleId) == seen.end())
            seen.push_back(item.titleId);
    catalog.titles = static_cast<int>(seen.empty() ? catalog.items.size() : seen.size());
    return !catalog.items.empty();
}

void writeCache(const std::string& path, const Catalog& catalog)
{
    std::string out;
    for (const Item& item : catalog.items)
        out += field(item.title) + "\t" + field(item.filename) + "\t" + item.url + "\t" +
               std::to_string(item.size) + "\t" + field(item.version) + "\t" + item.art + "\t" + item.titleId +
               "\n";
    relay::files::writeFile(path, out);
}

} // namespace

Catalog catalogue(const Source& source, bool refresh, const std::function<void(int, size_t)>& progress)
{
    Catalog all;
    all.sourceName = source.name;
    all.adapter    = "ultranx";

    const std::string cache = catalogueCache();
    if (!refresh && readCache(cache, all, 24ull * 60 * 60))
        return all;

    all.items.clear();

    // The same identity every page of it: the catalogue read skips fetch(),
    // so this is where the device header has to be added
    const Source asked = withIdentity(source);

    // The service pages by limit/offset and ignores sorting: walk every page
    const int pageSize = 500;
    int page           = 0;
    while (page < 40)
    {
        Query query;
        query.offset = page * pageSize;
        query.limit  = pageSize;

        Catalog chunk = readUltranx(asked, query);
        if (chunk.items.empty())
        {
            if (page == 0)
            {
                all.error = chunk.error.empty() ? "the catalogue answered nothing" : chunk.error;
                return all;
            }
            break;
        }

        for (Item& item : chunk.items)
            all.items.push_back(std::move(item));

        page++;
        if (progress)
            progress(page, all.items.size());

        if (chunk.titles < pageSize)
            break;
    }

    std::sort(all.items.begin(), all.items.end(), [](const Item& left, const Item& right)
        {
        std::string a = left.title, b = right.title;
        for (char& c : a)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : b)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return a < b; });

    // One entry per game, but base and update stay in pairs: the update's
    // title carries the base's name, so the sort above already keeps them
    // together
    all.titles = static_cast<int>(all.items.size());
    if (!all.items.empty())
        writeCache(cache, all);
    return all;
}

SignIn signIn(const std::string& base, const std::string& username, const std::string& password)
{
    SignIn result;

    std::string origin = base;
    while (!origin.empty() && origin.back() == '/')
        origin.pop_back();
    size_t scheme = origin.find("://");
    if (scheme != std::string::npos)
    {
        size_t slash = origin.find('/', scheme + 3);
        if (slash != std::string::npos)
            origin = origin.substr(0, slash);
    }

    // The account answers on the API host; the site itself only serves pages
    std::vector<std::string> hosts = { origin };
    const std::string site         = http::host(origin);
    for (const char* prefix : { "api.", "dbi." })
    {
        const std::string head = prefix;
        if (site.size() > head.size() && site.compare(0, head.size(), head) == 0)
        {
            hosts.insert(hosts.begin(), "https://not." + site.substr(head.size()));
            break;
        }
    }
    if (site.find("not.ultranx") != std::string::npos)
        hosts.insert(hosts.begin(), "https://api.ultranx.ru");

    const std::string body = "username=" + encodeQuery(username) + "&password=" + encodeQuery(password);

    http::Response response;
    for (const std::string& host : hosts)
    {
        response = http::postForm(host + "/auth/login", body);
        if (response.status != 404 && response.status != 405)
            break;
    }

    if (!response.ok())
    {
        result.error = response.error.empty() ? "the site answered " + std::to_string(response.status)
                                             : response.error;
        if (response.status == 401 || response.status == 403 || response.status == 422)
            result.error = "the site did not accept that username and password";
        return result;
    }

    // {"access_token": "…", "token_type": "Bearer"}
    json::Value root;
    std::string parseError;
    if (!json::parse(response.body, root, &parseError))
    {
        result.error = "the sign-in answered something other than a token";
        return result;
    }

    const json::Value* token = root.find("access_token");
    if (!token || !token->isString() || token->asString().empty())
    {
        result.error = "the sign-in answered without a token";
        return result;
    }

    const json::Value* kind = root.find("token_type");
    const std::string type  = kind && kind->isString() && !kind->asString().empty() ? kind->asString() : "Bearer";
    result.authorization    = "Authorization: " + type + " " + token->asString();
    result.ok               = true;
    return result;
}

bool isCatalogue(const Source& source)
{
    const std::string where = lower(source.url);
    return lower(source.adapter) == "ultranx" || where.find("api.ultranx") != std::string::npos ||
           (where.size() > 6 && where.substr(where.size() - 6) == "/games");
}

bool isUpdate(const Item& item)
{
    return item.title.ends_with(" — update") || item.filename.find("] update.") != std::string::npos;
}

bool isAddOn(const Item& item)
{
    return item.title.find(" — DLC") != std::string::npos || item.filename.find("[DLC") != std::string::npos;
}

std::string addOnName(const std::string& file)
{
    const size_t open  = file.find("[DLC ");
    const size_t close = open == std::string::npos ? open : file.find(']', open);
    return close == std::string::npos ? std::string() : file.substr(open + 5, close - open - 5);
}

std::vector<Item> missingParts(const std::vector<Item>& items, const std::map<uint64_t, uint32_t>& installed)
{
    std::vector<Item> missing;
    std::set<uint64_t> seen;
    const auto numberAfter = [](const std::string& text, size_t at)
    { return static_cast<uint32_t>(std::strtoul(text.c_str() + at, nullptr, 10)); };

    for (const Item& item : items)
    {
        const uint64_t game = std::strtoull(item.titleId.c_str(), nullptr, 16);
        if (game == 0 || !installed.contains(game))
            continue;

        uint64_t id      = 0;
        uint32_t version = 0;
        if (isUpdate(item))
        {
            id      = game | 0x800;
            version = item.version.size() > 1 ? numberAfter(item.version, 1) : 0;
        }
        else if (isAddOn(item))
        {
            // Filed beside a game is not always part of it: an artbook sold on
            // its own is an application with an id of its own
            id = titles::idInName(item.filename);
            if (titles::baseOf(id) != game || titles::partOf(id) != titles::Part::AddOn)
                continue;
            if (const size_t at = item.filename.find("[v"); at != std::string::npos)
                version = numberAfter(item.filename, at + 2);
        }
        else
            continue;

        const auto here = installed.find(id);
        if ((here == installed.end() || here->second < version) && seen.insert(id).second)
            missing.push_back(item);
    }

    // A game at a time, its update first: an add-on may need it
    std::stable_sort(missing.begin(), missing.end(), [](const Item& left, const Item& right)
        {
        const std::string a = lower(left.title.substr(0, left.title.find(" — ")));
        const std::string b = lower(right.title.substr(0, right.title.find(" — ")));
        return a != b ? a < b : isUpdate(left) && !isUpdate(right); });
    return missing;
}

bool isPackage(const std::string& filename)
{
    std::string ext = relay::paths::extension(filename);
    return ext == "nsp" || ext == "xci" || ext == "nsz" || ext == "xcz" || ext == "nro" || ext == "nca";
}

Catalog fetch(const Source& source, const Query& query)
{
    std::string adapter = lower(source.adapter);
    const std::string where = lower(source.url);

    // A linked console proves itself with its own serial and device id, unless
    // the source already carries an account's token: one Authorization header
    // is a request, two are a 400
    Source asked = withIdentity(source);

    // A game's page on the site: what DBI takes, and what the site's own
    // download buttons point at
    if ((adapter == "auto" || adapter == "game") && where.find("/game/") != std::string::npos)
        return readGamePage(asked);

    if (adapter == "ultranx")
        return readUltranx(asked, query);
    if (adapter == "auto" && (where.find("api.ultranx") != std::string::npos ||
                                 (where.size() > 6 && where.substr(where.size() - 6) == "/games")))
        return readUltranx(asked, query);
    if (adapter == "github" || adapter == "github-releases" || (adapter == "auto" && where.compare(0, 7, "github:") == 0))
        return readGithubReleases(asked);
    if (adapter == "tinfoil" || adapter == "shop" || adapter == "dbi-list")
        return readShopIndex(asked);
    if (adapter == "index-json")
        return readIndexJson(asked);
    if (adapter == "html-links" || adapter == "dir-index" || adapter == "html")
        return readHtmlLinks(asked);

    // auto: a shop index, then the catalog, then the page's own links
    Catalog shop = readShopIndex(asked);
    if (!shop.items.empty())
        return shop;

    // auto: the catalog first, the page's links when there is none
    Catalog catalog = readIndexJson(asked);
    if (!catalog.items.empty())
        return catalog;

    Catalog links = readHtmlLinks(asked);
    if (!links.items.empty())
        return links;

    // A missing catalog.json is expected of a plain file server: the page's
    // own answer (a 401, say) is the one worth showing
    if (links.error.empty())
        links.error = catalog.error;
    return links;
}

} // namespace relay::sources
