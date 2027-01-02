// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the configuration file and the folders beside the app

#include "core/config.hpp"

#include "core/files.hpp"
#include "core/package.hpp"
#include "core/json.hpp"

#include <cstdio>

namespace relay
{

namespace paths
{

#ifdef __SWITCH__
static const char* ROOT = "sdmc:/switch/relaynx";
#else
static const char* ROOT = "relaynx-data";
#endif

std::string appDir()
{
    return ROOT;
}

std::string configFile()
{
    return join(appDir(), "config.json");
}

std::string downloadsDir()
{
    return join(appDir(), "packages");
}

std::string keysFile()
{
    // DBI and the rest read this one; the others are where a dump can also land
    for (const char* candidate : { "sdmc:/switch/prod.keys", "sdmc:/prod.keys", "prod.keys" })
        if (relay::files::exists(candidate))
            return candidate;
    return "sdmc:/switch/prod.keys";
}

std::string savesDir()
{
    return join(appDir(), "saves");
}

std::string cacheDir()
{
    return join(appDir(), "cache");
}

std::string logsDir()
{
    return join(appDir(), "logs");
}

std::string iconsDir()
{
    return join(cacheDir(), "icons");
}

std::string tempDir()
{
    return join(cacheDir(), "temp");
}

void ensureDirs()
{
    for (const std::string& dir : { appDir(), downloadsDir(), savesDir(), cacheDir(), iconsDir(), tempDir(), logsDir() })
        relay::files::makeDirs(dir);
}

std::string join(const std::string& folder, const std::string& entry)
{
    if (folder.empty())
        return entry;
    if (folder.back() == '/')
        return folder + entry;
    return folder + "/" + entry;
}

std::string parent(const std::string& path)
{
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos)
        return "";
    if (slash == 0)
        return "/";
    return path.substr(0, slash);
}

std::string filename(const std::string& path)
{
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string extension(const std::string& path)
{
    std::string name = filename(path);
    size_t dot       = name.find_last_of('.');
    if (dot == std::string::npos)
        return "";
    std::string ext = name.substr(dot + 1);
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

std::string display(const std::string& path)
{
    return path;
}

} // namespace paths

Config& Config::get()
{
    static Config config;
    static bool loaded = false;
    if (!loaded)
    {
        loaded = true;
        config.load();
    }
    return config;
}

void Config::addDefaults()
{
    this->downloadDir = paths::downloadsDir();
    this->dbiPath      = "sdmc:/switch/dbi.nro";
    // The site's catalogue, which is what lists games: the DBI repo address
    // only answers DBI itself, so it is not offered as a source
    this->sources.push_back({ "notUltraNX catalogue", "https://api.ultranx.ru/games/", "ultranx" });

    // The other feeds worth having without hunting for a URL: firmware (the
    // same repository DBI's own list points at) and homebrew that ships its
    // releases on GitHub
    // A second catalogue, in the Tinfoil index shape most community servers
    // use: tens of thousands of packages, and no artwork of its own (covers are
    // borrowed from the one above by title id)
    this->sources.push_back({ "Sakura shop", "https://sakurashop.st/shop.json", "shop" });
    this->sources.push_back({ "Firmware", "github:THZoria/NX_Firmware", "github" });
    this->sources.push_back({ "Homebrew — JKSV", "github:J-D-K/JKSV", "github" });
    this->sources.push_back({ "Homebrew — MissionControl", "github:ndeadly/MissionControl", "github" });
    this->sources.push_back({ "Homebrew — sys-patch", "github:impeeza/sys-patch", "github" });
}

void Config::load()
{
    this->sources.clear();
    this->addDefaults();
    this->dbiPath = relay::dbi::find();

    std::string text;
    if (!files::readFile(paths::configFile(), text) || text.empty())
        return;

    json::Value root;
    std::string error;
    if (!json::parse(text, root, &error) || !root.isObject())
        return; // a broken file keeps the defaults rather than losing the app

    if (const json::Value* dir = root.find("download_dir"))
        if (dir->isString() && !dir->asString().empty())
            this->downloadDir = dir->asString();
    if (const json::Value* dbi = root.find("dbi_path"))
        if (dbi->isString() && !dbi->asString().empty())
            this->dbiPath = dbi->asString();
    if (const json::Value* pass = root.find("dbi_pass_path"))
        this->dbiPassPath = pass->asBool(this->dbiPassPath);
    if (const json::Value* density = root.find("grid_density"))
        if (density->isString() && !density->asString().empty())
            this->gridDensity = density->asString();
    if (const json::Value* keep = root.find("keep_failed"))
        this->keepFailed = keep->asBool(this->keepFailed);

    if (const json::Value* list = root.find("sources"))
    {
        if (list->isArray() && list->size() > 0)
        {
            this->sources.clear();
            for (const json::Value& item : list->asArray())
            {
                if (!item.isObject())
                    continue;
                Source source;
                const json::Value* name = item.find("name");
                const json::Value* url  = item.find("url");
                const json::Value* kind = item.find("adapter");
                if (!url || !url->isString() || url->asString().empty())
                    continue;
                source.url = url->asString();
                source.name = name && name->isString() && !name->asString().empty() ? name->asString() : source.url;
                if (kind && kind->isString() && !kind->asString().empty())
                    source.adapter = kind->asString();
                if (const json::Value* agent = item.find("user_agent"))
                    if (agent->isString())
                        source.userAgent = agent->asString();
                if (const json::Value* headers = item.find("headers"))
                {
                    for (const json::Value& header : headers->asArray())
                        if (header.isString() && !header.asString().empty())
                            source.headers.push_back(header.asString());
                }
                this->sources.push_back(source);
            }

            // The built-ins come back unless they are already there: a saved
            // list should gain new feeds, not hide them
            Config defaults;
            defaults.downloadDir = this->downloadDir;
            defaults.addDefaults();
            for (const Source& source : defaults.sources)
            {
                bool known = false;
                for (const Source& mine : this->sources)
                    known |= mine.url == source.url;
                if (!known)
                    this->sources.push_back(source);
            }
        }
    }
}

void Config::save() const
{
    paths::ensureDirs();

    json::Value root = json::Value::makeObject();
    root.set("download_dir", this->downloadDir);
    root.set("dbi_path", this->dbiPath);
    root.set("dbi_pass_path", this->dbiPassPath);
    root.set("grid_density", this->gridDensity);
    root.set("keep_failed", this->keepFailed);

    json::Value list = json::Value::makeArray();
    for (const Source& source : this->sources)
    {
        json::Value item = json::Value::makeObject();
        item.set("name", source.name);
        item.set("url", source.url);
        item.set("adapter", source.adapter);
        if (!source.userAgent.empty())
            item.set("user_agent", source.userAgent);
        if (!source.headers.empty())
        {
            json::Value headers = json::Value::makeArray();
            for (const std::string& header : source.headers)
                headers.push(header);
            item.set("headers", std::move(headers));
        }
        list.push(std::move(item));
    }
    root.set("sources", std::move(list));

    files::writeFile(paths::configFile(), root.dump());
}

} // namespace relay
