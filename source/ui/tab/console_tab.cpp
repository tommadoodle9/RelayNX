// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the console's own state, and the two checks worth having

#include "ui/tab/console_tab.hpp"

#include <sstream>

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/install.hpp"
#include "core/json.hpp"
#include "core/saves.hpp"
#include "core/sources.hpp"
#include "core/titles.hpp"

#include <aurore/cadran/ui/live_prefs.hpp>
#include <aurore/cadran/ui/prefs.hpp>

#include <cstdlib>

namespace relay::ui
{

namespace
{

constexpr int CHECK_ROW   = 0;
constexpr int VERIFY_ROW  = 1;
constexpr int UPDATES_ROW = 2;
constexpr int UPDATER_ROW = 3;
constexpr int CRASH_ROW   = 4;
constexpr int REFILE_ROW  = 5;

} // namespace

ConsoleTab::ConsoleTab()
{
    this->header = new PageHeader("Console", "");
    this->addView(this->header);

    this->list = makeList(&this->source);
    this->addView(this->list);
    this->setDefaultFocusedIndex(1); // the rows, before the heading

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->reload();
}

void ConsoleTab::reload()
{
    this->header->setDetail("Updates, repairs, and what this console is");
    this->source.clear();

    const auto add = [this](int section, const char* glyph, const std::string& title, const std::string& detail,
                         int payload, const std::string& badge = "")
    {
        Row row;
        row.glyph   = glyph;
        row.title   = title;
        row.detail  = detail;
        row.badge   = badge;
        row.payload = payload;
        row.opens   = payload >= 0;
        this->source.add(section, row);
    };

    const int health = this->source.addSection("Keep it healthy");
    add(health, "refresh", "Find updates", "Looks for newer versions of the games you have", UPDATES_ROW);
    add(health, "tools", "Fix “update required”", "For games that have their update and still ask for it", REFILE_ROW);
    add(health, "shield", "Check for problems", "Finds broken tiles and repairs the ones it can", CHECK_ROW);
    add(health, "check", "Verify every game", "Makes sure no game is missing any of its files", VERIFY_ROW);

    // "Firmware 1.2.3", "Free on the card: 12 GB"…, one fact a line
    const int about = this->source.addSection("This console");
    std::istringstream facts(relay::install::consoleSummary());
    for (std::string line; std::getline(facts, line);)
    {
        if (line.empty())
            continue;
        const size_t colon = line.find(": ");
        const size_t split = colon == std::string::npos ? line.find(' ') : colon;
        if (split == std::string::npos)
            continue;
        const std::string name = line.substr(0, split);
        add(about, name == "Firmware" ? "chip" : name == "Network" ? "globe" : name == "Filesystem" ? "file" : "save", name, "",
            -1, line.substr(split + (colon == std::string::npos ? 1 : 2)));
    }

    const int app = this->source.addSection("Relay NX");
    add(app, "download", "Update Relay NX", "Fetches the newest release and swaps it in", UPDATER_ROW, RELAYNX_VERSION);
    add(app, "alert", "Recent crashes", "What the console wrote down when something stopped", CRASH_ROW);

    this->list->reloadData();
}

void ConsoleTab::choose(const Row& row)
{
    if (this->busy)
    {
        toast("Still working on the last thing you asked for");
        return;
    }
    switch (row.payload)
    {
        case CHECK_ROW:
            this->check();
            return;
        case REFILE_ROW:
            this->refile();
            return;
        case VERIFY_ROW:
            this->verify();
            return;
        case UPDATES_ROW:
            this->findUpdates();
            return;
        case UPDATER_ROW:
            this->checkForUpdate();
            return;
        case CRASH_ROW:
        {
            const std::string report = relay::install::crashReports();
            notify("Recent crashes", report.empty() ? "Nothing has crashed lately." : report);
            return;
        }
        default:
            return;
    }
}

void ConsoleTab::refile()
{
    this->busy = true;
    this->header->setDetail("Looking at how each game is registered…");

    aurore::async([this]()
        {
        std::string report;
        const int fixed = relay::install::refileUpdates(report);
        relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "refile.txt"), report);

        aurore::sync([this, fixed]()
            {
            this->busy = false;
            notify(fixed ? "Fixed " + std::to_string(fixed) + (fixed == 1 ? " game" : " games")
                         : "Every game has its update registered",
                "Restart the console, then try the game again. What was found is in refile.txt in the logs.");
            this->reload(); }); });
}

void ConsoleTab::check()
{
    this->busy = true;
    this->header->setDetail("Looking at what the console holds…");

    aurore::async([this]()
        {
        int problems = 0;
        const std::string report = relay::install::checkConsole(problems);

        aurore::sync([this, report, problems]()
            {
            this->busy = false;
            notify(problems ? "Found " + std::to_string(problems) + " problem(s)" : "Nothing wrong", report);
            this->reload();
            });
        });
}

void ConsoleTab::findUpdates()
{
    this->busy = true;
    this->header->setDetail("Asking the catalogue what is newer…");

    aurore::async([this]()
        {
        const std::vector<titles::Title> installed = relay::titles::applications();

        std::vector<relay::sources::Item> wanted;
        std::string error;

        for (const relay::Source& source : relay::Config::get().sources)
        {
            relay::sources::Catalog catalog = relay::sources::catalogue(source, false);
            if (!catalog.error.empty() && catalog.items.empty())
            {
                error = catalog.error;
                continue;
            }

            for (const relay::sources::Item& item : catalog.items)
            {
                if (item.titleId.empty())
                    continue;

                const bool update = item.title.find("update") != std::string::npos ||
                                    item.filename.find("update") != std::string::npos;
                if (!update)
                    continue;

                for (const titles::Title& title : installed)
                    if (title.hex() == item.titleId && title.here)
                    {
                        wanted.push_back(item);
                        break;
                    }
            }
        }

        aurore::sync([this, wanted, error]()
            {
            this->busy = false;
            this->reload();

            // What the check found, for the library to colour: the titles
            // with something newer waiting, one id a line
            {
                std::string waiting;
                for (const relay::sources::Item& item : wanted)
                    waiting += item.titleId + "\n";
                relay::files::writeFile(relay::paths::join(relay::paths::cacheDir(), "updates.tsv"), waiting);
            }

            if (wanted.empty())
            {
                notify("Nothing newer",
                    error.empty() ? "No title on this console has an update waiting in the catalogue."
                                  : "The catalogue could not be read: " + error);
                return;
            }

            std::string list;
            for (size_t i = 0; i < wanted.size() && i < 12; i++)
                list += "  " + wanted[i].title + "\n";
            if (wanted.size() > 12)
                list += "  and " + std::to_string(wanted.size() - 12) + " more\n";

            confirm("Updates waiting",
                list + "\nInstall all of them? Each one is installed as it arrives, and skipped if its "
                       "contents are already on the card.",
                "Install all", [wanted]()
                {
                installSet("Updates", wanted, [](const std::vector<relay::sources::Item>& left)
                    {
                    // What the library still colours as waiting
                    std::string waiting;
                    for (const relay::sources::Item& item : left)
                        waiting += item.titleId + "\n";
                    relay::files::writeFile(relay::paths::join(relay::paths::cacheDir(), "updates.tsv"), waiting); });
                });
            });
        });
}

void ConsoleTab::checkForUpdate()
{
    this->busy = true;
    this->header->setDetail("Asking GitHub for the newest Relay NX…");

    aurore::async([this]()
        {
        // The app's own releases: the newest tag, and the .nro attached to it
        relay::http::Response got = relay::http::get(
            "https://api.github.com/repos/tommadoodle9/RelayNX/releases/latest", 25);

        std::string tag, url, error;
        uint64_t size = 0;

        relay::json::Value root;
        if (relay::json::parse(got.body, root, &error) && root.isObject())
        {
            if (const relay::json::Value* named = root.find("tag_name"); named && named->isString())
                tag = named->asString();

            if (const relay::json::Value* assets = root.find("assets"); assets && assets->isArray())
                for (const relay::json::Value& asset : assets->asArray())
                {
                    const relay::json::Value* name = asset.find("name");
                    if (!name || !name->isString() || name->asString() != "relaynx.nro")
                        continue;
                    if (const relay::json::Value* link = asset.find("browser_download_url"); link && link->isString())
                        url = link->asString();
                    if (const relay::json::Value* bytes = asset.find("size"); bytes)
                        size = static_cast<uint64_t>(bytes->asInt(0));
                }
        }

        aurore::sync([this, tag, url, size, error]()
            {
            this->busy = false;
            this->reload();

            if (url.empty())
            {
                notify("No answer from GitHub",
                    error.empty() ? "The releases page answered without a Relay NX package."
                                  : "The releases page could not be read: " + error);
                return;
            }

            std::string newest = tag;
            if (!newest.empty() && (newest[0] == 'v' || newest[0] == 'V'))
                newest = newest.substr(1);

            if (newest == RELAYNX_VERSION)
            {
                notify("Up to date", "This is Relay NX " RELAYNX_VERSION ", the newest there is.");
                return;
            }

            confirm("Relay NX " + tag + " is out",
                "This copy is " RELAYNX_VERSION ", GitHub has " + tag + " (" + relay::files::human(size) +
                    ").\n\nDownload it and replace this one? The app keeps running until you quit it.",
                "Update", [url]()
                {
                    auto* working = ui::working("Updating Relay NX");
                    aurore::async([url, working]()
                        {
                        const std::string beside = relay::paths::join(relay::paths::parent(relay::paths::appDir()),
                            "relaynx.nro");
                        const std::string fresh = beside + ".new";

                        std::atomic<bool> never(false);
                        relay::http::Download got = relay::http::download(url, fresh,
                            [working](const relay::http::Progress& state)
                            {
                                if (state.total > 0)
                                    aurore::sync([working, state]()
                                        {
                                        working->setText("Downloading " + relay::files::human(state.done) + " of " +
                                                         relay::files::human(state.total));
                                        });
                            },
                            &never);

                        bool placed = false;
                        if (got.ok() && relay::files::size(fresh) > 0)
                        {
                            // The running copy is in memory: the file on the card
                            // can be replaced under it, and the next start reads
                            // the new one
                            relay::files::remove(beside);
                            placed = relay::files::moveFile(fresh, beside);
                        }
                        else
                            relay::files::remove(fresh);

                        aurore::sync([working, placed, got, fresh]()
                            {
                            working->close();
                            if (placed)
                                notify("Updated", "Relay NX is replaced. Quit it and start it again to run the new "
                                                  "version.");
                            else
                                notify("Could not update",
                                    got.error.empty() ? "The new file could not be put in place."
                                                      : got.error);
                            });
                        });
                });
            });
        });
}

void ConsoleTab::verify()
{
    this->busy = true;
    this->header->setDetail("Reading every title back…");

    aurore::async([this]()
        {
        int problems = 0;
        const std::string report = relay::install::verifyConsole(problems);

        aurore::sync([this, report, problems]()
            {
            this->busy = false;
            notify(problems ? "Some titles are not whole" : "Every title is whole", report);
            this->reload();
            });
        });
}

} // namespace relay::ui
