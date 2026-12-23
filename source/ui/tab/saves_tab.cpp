// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — saves: what the console has, what the card holds

#include "ui/tab/saves_tab.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/titles.hpp"

namespace relay::ui
{

namespace
{

constexpr int CONSOLE_SAVE = 0;
constexpr int CARD_BACKUP  = 1;

} // namespace

SavesTab::SavesTab()
{
    this->addView(pageHeader("Saves", "What the console holds, and what the card has kept"));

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

void SavesTab::reload()
{
    if (this->busy)
        return;
    this->busy = true;
    this->status->setText("Reading save data…");

    auto alive = this->token();
    aurore::async([this, alive]()
        {
        std::vector<saves::Save> console;
        std::vector<saves::Backup> card;
        try
        {
            console = saves::list();
            card    = saves::backups();
        }
        catch (const std::exception& error)
        {
            aurore::Logger::error("reading save data failed: {}", error.what());
            aurore::sync([error = std::string(error.what())]()
                { aurore::Application::crash("Save data could not be read.\n\n" + error); });
            return;
        }
        aurore::sync([this, alive, console = std::move(console), card = std::move(card)]()
            {
            if (!*alive)
                return; // the tab was left while the saves were being read
            this->busy      = false;
            this->onConsole = console;
            this->onCard    = card;

            this->source.clear();

            int backups = this->source.addSection("Backups on the card");
            if (this->onCard.empty())
            {
                Row empty;
                empty.title  = "No backups yet";
                empty.detail = "Pick a save below to copy it here";
                empty.payload = -1;
                this->source.add(backups, empty);
            }
            for (size_t i = 0; i < this->onCard.size(); i++)
            {
                const saves::Backup& backup = this->onCard[i];
                Row row;
                row.title   = titles::nameOf(std::strtoull(backup.titleId.c_str(), nullptr, 16));
                row.detail  = backup.when.empty() ? backup.titleId : backup.when;
                row.badge   = files::human(backup.size);
                row.payload = CARD_BACKUP * 100000 + static_cast<int>(i);
                row.opens   = true;
                this->source.add(backups, row);
            }

            int consoleSection = this->source.addSection("This console");
            if (this->onConsole.empty())
            {
                Row empty;
                empty.title   = "No save data found";
                empty.detail  = "Run a game at least once";
                empty.payload = -1;
                this->source.add(consoleSection, empty);
            }
            for (size_t i = 0; i < this->onConsole.size(); i++)
            {
                const saves::Save& save = this->onConsole[i];
                Row row;
                row.title   = save.name;
                row.badge   = files::human(save.size);
                row.payload = CONSOLE_SAVE * 100000 + static_cast<int>(i);
                row.opens   = true;
                this->source.add(consoleSection, row);
            }

            this->status->setText("Relay NX   ·   " + std::to_string(this->onConsole.size()) + " saves   ·   " +
                                  std::to_string(this->onCard.size()) + " backups");
            this->list->reloadData(); });
    });
}

void SavesTab::choose(const Row& row)
{
    if (row.payload < 0)
        return;

    int kind  = row.payload / 100000;
    int index = row.payload % 100000;

    if (kind == CONSOLE_SAVE && static_cast<size_t>(index) < this->onConsole.size())
    {
        const saves::Save save = this->onConsole[static_cast<size_t>(index)];
        confirm(save.name, "Copy this save to the card?\n" + files::human(save.size), "Back up", [this, save]()
            {
                auto* dialog = working("Backing up " + save.name);
                aurore::async([this, save, dialog]()
                    {
                    std::string error;
                    bool ok = saves::backup(save, error, [dialog](const std::string& line)
                        { aurore::sync([dialog, line]() { dialog->setText(line); }); });
                    aurore::sync([this, dialog, ok, error]()
                        {
                        dialog->close();
                        if (!ok)
                            notify("Backup failed", error);
                        this->reload(); });
                });
            });
        return;
    }

    if (kind == CARD_BACKUP && static_cast<size_t>(index) < this->onCard.size())
    {
        const saves::Backup backup = this->onCard[static_cast<size_t>(index)];
        confirm("Restore this backup?",
            "Everything this application has saved on the console is replaced by the copy on the card.",
            "Restore", [this, backup]()
            {
                auto* dialog = working("Restoring the backup");
                aurore::async([this, backup, dialog]()
                    {
                    std::string error;
                    bool ok = saves::restore(backup, error, [dialog](const std::string& line)
                        { aurore::sync([dialog, line]() { dialog->setText(line); }); });
                    aurore::sync([this, dialog, ok, error]()
                        {
                        dialog->close();
                        if (!ok)
                            notify("Restore failed", error);
                        this->reload(); });
                });
            });
    }
}

} // namespace relay::ui
