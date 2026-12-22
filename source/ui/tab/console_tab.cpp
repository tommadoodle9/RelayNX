// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the console's own state, and the two checks worth having

#include "ui/tab/console_tab.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/install.hpp"
#include "core/saves.hpp"
#include "core/sources.hpp"
#include "core/titles.hpp"

#include <cstdlib>

namespace relay::ui
{

namespace
{

constexpr int CHECK_ROW   = 0;
constexpr int VERIFY_ROW  = 1;
constexpr int UPDATES_ROW = 2;

} // namespace

ConsoleTab::ConsoleTab()
{
    this->status = new aurore::Label();
    this->status->setFontSize(20);
    this->status->setMarginLeft(24);
    this->status->setMarginTop(12);
    this->status->setMarginBottom(8);
    this->addView(this->status);

    this->list = makeList(&this->source);
    this->addView(this->list);

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->reload();
}

void ConsoleTab::reload()
{
    this->status->setText(relay::install::consoleSummary());

    this->source.clear();
    const int health = this->source.addSection("Health");

    Row check;
    check.title  = "Check this console";
    check.detail = "Tiles with nothing behind them, and titles whose contents have gone missing";
    check.payload = CHECK_ROW;
    this->source.add(health, check);

    Row verify;
    verify.title  = "Verify installed titles";
    verify.detail = "Reads every title's contents back and names the ones that are not there";
    verify.payload = VERIFY_ROW;
    this->source.add(health, verify);

    Row updates;
    updates.title  = "Find updates";
    updates.detail = "Asks the catalogue which of the titles on this console have a newer version";
    updates.payload = UPDATES_ROW;
    this->source.add(health, updates);

    if (this->list)
        this->list->reloadData();
}

void ConsoleTab::choose(const Row& row)
{
    if (this->busy)
        return;

    if (row.payload == CHECK_ROW)
        this->check();
    else if (row.payload == VERIFY_ROW)
        this->verify();
    else if (row.payload == UPDATES_ROW)
        this->findUpdates();
}

void ConsoleTab::check()
{
    this->busy = true;
    this->status->setText("Looking at what the console holds…");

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
    this->status->setText("Asking the catalogue what is newer…");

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
                    auto* working = ui::working("Installing updates");
                    aurore::async([wanted, working]()
                        {
                        int done = 0, failed = 0;
                        std::string trail;

                        for (const relay::sources::Item& item : wanted)
                        {
                            aurore::sync([working, item]()
                                { working->setText("Installing " + item.title); });

                            relay::install::Installed made = relay::install::installFromUrl(item.url, {},
                                [working](const std::string& line)
                                {
                                    aurore::sync([working, line]()
                                        { working->setText(line); });
                                },
                                true, {});

                            trail += item.title + ": " + (made.ok ? "ok" : made.error) + "\n";
                            if (made.ok)
                                done++;
                            else
                                failed++;
                        }

                        relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "updates.txt"), trail);

                        aurore::sync([working, done, failed, trail]()
                            {
                            working->close();
                            notify(std::to_string(done) + " update(s) installed",
                                failed ? std::to_string(failed) + " did not go in:\n\n" + trail : trail);
                            });
                        });
                });
            });
        });
}

void ConsoleTab::verify()
{
    this->busy = true;
    this->status->setText("Reading every title back…");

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
