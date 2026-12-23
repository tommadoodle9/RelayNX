// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the library: the applications on the console, started from here

#include "ui/tab/library_tab.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/install.hpp"

#include <aurore/cadran/ui/cadran_kit.hpp>

#include <set>

#include <cstdio>
#include <cstring>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::ui
{

namespace
{

/// A row that is not a title
constexpr int CLEAN_ROW = -1;

/// What the console says about itself. The version line carries Atmosphère's
/// own mark: `|E` on an emuMMC boot and bare on the console's own NAND, which
/// is the only way an app can tell the two apart.
struct Platform
{
    std::string version; ///< "23.5.0"
    std::string title;   ///< "AMS 1.12.3|E"
};

Platform platform()
{
    Platform found;
#ifdef __SWITCH__
    if (R_SUCCEEDED(setsysInitialize()))
    {
        SetSysFirmwareVersion version = {};
        const Result got              = setsysGetFirmwareVersion(&version);
        setsysExit();
        if (R_SUCCEEDED(got))
        {
            found.version = std::string(version.display_version,
                strnlen(version.display_version, sizeof(version.display_version)));
            found.title = std::string(version.display_title,
                strnlen(version.display_title, sizeof(version.display_title)));
        }
    }
#endif
    if (found.version.empty())
        found.version = "unknown";
    return found;
}

/// What the console says about which NAND it booted: 0 = the console's own NAND,
/// 1 = a partition emuMMC, 2 = a file emuMMC. Atmosphère's exosphere answers
/// this itself; nothing in the stock firmware reports it.
uint64_t emummcType()
{
    uint64_t type = 0;
#ifdef __SWITCH__
    if (R_SUCCEEDED(splInitialize()))
    {
        const Result got = splGetConfig(static_cast<SplConfigItem>(65007), &type);
        splExit();
        if (R_FAILED(got))
            type = 0;
    }
#endif
    return type;
}

bool onEmuMmc()
{
    return emummcType() != 0;
}

std::string versionLine(const titles::Title& title)
{
    std::string line = "v" + title.version;
    if (title.size > 0)
        line += "   " + files::human(title.size);
    return line;
}

/// The titles the last new-version check found something newer for
std::set<std::string> waitingUpdates()
{
    std::set<std::string> ids;
    std::string text;
    if (!relay::files::readFile(relay::paths::join(relay::paths::cacheDir(), "updates.tsv"), text))
        return ids;

    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string line = text.substr(at, end - at);
        at                     = end + 1;
        if (!line.empty())
            ids.insert(line);
    }
    return ids;
}

/// What a title is, in a line and in colour: on the card and fine, something
/// newer waiting, or a record with nothing behind it
Verdict verdictOf(const titles::Title& title, const std::set<std::string>& waiting)
{
    if (!title.here)
        return { Tone::Bad, "not on this NAND" };
    if (waiting.contains(title.hex()))
        return { Tone::Warn, versionLine(title) + "   ·   update" };
    return { Tone::Ok, versionLine(title) };
}

/// A game on the home menu: its own icon, its name, and what version of it
/// is on the card and how much room it takes.
class TitleTile : public aurore::RecyclingGridItem
{
  public:
    TitleTile()
    {
        this->setAxis(aurore::Axis::COLUMN);
        this->setAlignItems(aurore::AlignItems::STRETCH);

        this->picture = new aurore::Image();
        this->picture->setScalingType(aurore::ImageScalingType::FILL);
        this->picture->setCornerRadius(aurore::dp(14));
        this->picture->setGrow(1);
        this->addView(this->picture);

        this->letter = new LetterTile();
        this->letter->setVisibility(aurore::Visibility::GONE);
        this->addView(this->letter);

        this->name = new aurore::Label();
        this->name->setFontSize(17);
        this->name->setSingleLine(true);
        this->name->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
        this->name->setMarginTop(aurore::dp(7));
        this->addView(this->name);

        this->badge = new aurore::Label();
        this->badge->setFontSize(15);
        this->badge->setSingleLine(true);
        this->badge->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
        this->badge->setThemeColor("textColor", "aurore/accent");
        this->addView(this->badge);

        // The console's focus: the cover the stick is on lifts a little and
        // wears a ring, so a grid of covers says where the next press goes
        this->setTransition("scale 140ms ease-out");
        this->setStateStyle(aurore::StyleState::FOCUS, "scale", "1.05");
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override
    {
        aurore::RecyclingGridItem::draw(vg, x, y, width, height, style, ctx);
        if (!this->isFocused())
            return;

        nvgBeginPath(vg);
        nvgRoundedRect(vg, x + aurore::dp(1), y + aurore::dp(1), width - aurore::dp(2), height - aurore::dp(2),
            aurore::dp(18));
        nvgStrokeWidth(vg, aurore::dp(3));
        nvgStrokeColor(vg, ctx->theme.getColor("aurore/accent"));
        nvgStroke(vg);
    }

    void show(const titles::Title& title, const Verdict& verdict)
    {
        this->name->setText(title.name);
        this->badge->setText(verdict.badge);
        this->badge->setThemeColor("textColor", verdict.tone == Tone::Bad  ? "relay/bad"
                                                   : verdict.tone == Tone::Warn ? "relay/warn"
                                                                                : "relay/ok");

        const bool hasIcon = !title.iconPath.empty();
        this->picture->setVisibility(hasIcon ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        this->letter->setVisibility(hasIcon ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);
        if (hasIcon)
            this->picture->setImageFromFileAsync(title.iconPath);
        else
        {
            this->picture->clear();
            this->letter->set(title.name);
        }
    }

    void prepareForReuse() override
    {
        this->picture->clear();
        this->name->setText("");
        this->badge->setText("");
    }

  private:
    aurore::Image* picture = nullptr;
    LetterTile* letter     = nullptr;
    aurore::Label* name    = nullptr;
    aurore::Label* badge   = nullptr;
};

/// What the grid shows: the applications, in the order the console lists them.
class TitleTiles : public aurore::RecyclingGridDataSource
{
  public:
    std::vector<titles::Title>* items = nullptr;
    std::vector<Verdict>* verdicts   = nullptr;
    std::function<void(size_t)> onOpen;

    size_t getItemCount() override { return this->items ? this->items->size() : 0; }

    aurore::RecyclingGridItem* cellForRow(aurore::RecyclingView* recycler, size_t index) override
    {
        auto* cell = dynamic_cast<TitleTile*>(recycler->dequeueReusableCell("relay/title-tile"));
        if (!cell || !this->items || index >= this->items->size())
            return cell;

        const Verdict none;
        const Verdict& verdict = this->verdicts && index < this->verdicts->size() ? (*this->verdicts)[index] : none;
        cell->show((*this->items)[index], verdict);
        return cell;
    }

    void onItemSelected(aurore::View*, size_t index) override
    {
        if (this->onOpen)
            this->onOpen(index);
    }
};

} // namespace

LibraryTab::LibraryTab()
{
    this->addView(pageHeader("Library", "Every application on this console"));

    this->status = new aurore::Label();
    this->status->setFontSize(20);
    this->status->setMarginLeft(24);
    this->status->setMarginTop(12);
    this->status->setMarginBottom(8);
    this->status->setText("Reading the console…");
    this->addView(this->status);

    // The two ways of looking at the same library: the covers, as the home
    // menu has them, and the list with its sections and its clean-up
    {
        auto* bar = new aurore::Box(aurore::Axis::ROW);
        bar->setGrow(0);
        bar->setJustifyContent(aurore::JustifyContent::FLEX_END);
        bar->setMarginRight(aurore::dp(20));
        bar->setMarginBottom(aurore::dp(6));

        this->density = new aurore::Button();
        this->density->setFontSize(18);
        this->density->registerClickAction([this](aurore::View*)
            {
            this->toggleDensity();
            return true; });
        bar->addView(this->density);

        this->toggle = new aurore::Button();
        this->toggle->setText("Show as rows");
        this->toggle->setFontSize(18);
        this->toggle->setMarginLeft(aurore::dp(12));
        this->toggle->registerClickAction([this](aurore::View*)
            {
            this->toggleView();
            return true; });
        cadran::kit::fit_button(this->toggle);
        bar->addView(this->toggle);
        this->addView(bar);
    }

    this->grid = new SnappingGrid();
    this->grid->setItemSpace(aurore::dp(16));
    this->grid->setPadding(aurore::dp(6), aurore::dp(20), aurore::dp(20), aurore::dp(20));
    this->grid->setGrow(1);
    this->grid->registerCell("relay/title-tile", []() -> aurore::RecyclingGridItem* { return new TitleTile(); });
    {
        auto* tiles     = new TitleTiles();
        tiles->items    = &this->items;
        tiles->verdicts = &this->verdicts;
        tiles->onOpen   = [this](size_t index) { this->choose(static_cast<int>(index)); };
        this->grid->setDataSource(tiles, true);
    }
    this->addView(this->grid);

    this->list = makeList(&this->source);
    this->addView(this->list);

    this->applyDensity();
    this->applyView();

    {
        const Platform info = platform();
        aurore::Logger::info("this NAND: version \"{}\" title \"{}\" emummc type {}",
            info.version, info.title, emummcType());
    }

    // The foot of the screen says what the keys do here, the way the console
    // does: two ways of looking at the library, and how tightly it sits
    this->registerAction("Rows or covers", aurore::BUTTON_X, [this](aurore::View*)
        {
        this->toggleView();
        return true; });

    this->registerAction("Tighter or roomier", aurore::BUTTON_Y, [this](aurore::View*)
        {
        this->toggleDensity();
        return true; });

    this->source.onSelect = [this](const Row& row)
    {
        if (row.payload == CLEAN_ROW)
            this->clean();
        else
            this->choose(row.payload);
    };

    this->reload();
}

void LibraryTab::reload()
{
    if (this->loading)
        return;
    this->loading = true;

    auto alive = this->token();
    aurore::async([this, alive]()
        {
        std::vector<titles::Title> found;
        try
        {
            found = titles::applications();
        }
        catch (const std::exception& error)
        {
            aurore::Logger::error("reading the library failed: {}", error.what());
            aurore::sync([error = std::string(error.what())]()
                { aurore::Application::crash("The library could not be read.\n\n" + error); });
            return;
        }
        aurore::sync([this, alive, found = std::move(found)]()
            {
            if (!*alive)
                return; // the tab was left while the console was being read
            this->loading = false;
            this->items   = found;
            this->source.clear();

            const std::set<std::string> waiting = waitingUpdates();
            this->verdicts.clear();
            this->verdicts.reserve(this->items.size());
            for (const titles::Title& title : this->items)
                this->verdicts.push_back(verdictOf(title, waiting));

            if (this->items.empty())
            {
                this->status->setText("No applications on the console");
                this->list->reloadData();
                this->grid->reloadData();
                return;
            }

            int tools = this->source.addSection("This NAND");
            Row sweep;
            sweep.title   = "Clean this NAND";
            sweep.detail  = "Removes every title here, with its files, in one go";
            sweep.payload = CLEAN_ROW;
            sweep.opens   = true;
            this->source.add(tools, sweep);

            // Two sections wherever the emuMMC arrived with the other NAND's
            // records: what this NAND holds, and what only the other one does
            size_t here = 0;
            for (const titles::Title& title : this->items)
                if (title.here)
                    here++;

            if (here == this->items.size())
            {
                uint64_t used = 0;
                for (const titles::Title& title : this->items)
                    if (title.here)
                        used += title.size;
                const uint64_t freeBytes = relay::files::freeSpace(
                    relay::paths::parent(relay::paths::downloadsDir()));

                int section = this->source.addSection(
                    std::to_string(here) + (here == 1 ? " application" : " applications") + "   " +
                    relay::files::human(used) + " on the card   " + relay::files::human(freeBytes) + " free");
                for (size_t i = 0; i < this->items.size(); i++)
                    this->addRow(section, i);
            }
            else
            {
                int mine = this->source.addSection("Installed on this NAND  ·  " + std::to_string(here));
                for (size_t i = 0; i < this->items.size(); i++)
                    if (this->items[i].here)
                        this->addRow(mine, i);

                const size_t other = this->items.size() - here;
                int theirs = this->source.addSection("From the other NAND  ·  " + std::to_string(other));
                for (size_t i = 0; i < this->items.size(); i++)
                    if (!this->items[i].here)
                        this->addRow(theirs, i);
            }

            this->status->setText("Relay NX   ·   " + std::to_string(this->items.size()) + " applications");
            this->list->reloadData();
            this->grid->reloadData(); });
    });
}

void LibraryTab::clean()
{
    const Platform info = platform();
    const uint64_t kind = emummcType();

    // The console's own NAND is not something to clean by accident, so this
    // refuses unless the console itself says it booted an emuMMC
    if (kind == 0)
    {
        notify("This is not the emuMMC",
            "Relay NX will not clean the console's own NAND. This boot reports firmware " + info.version +
                ", and Atmosphère says no emuMMC is active.");
        return;
    }

    confirm("Clean this NAND?",
        "This is an emuMMC boot (" + info.version + ", " +
            (kind == 1 ? "partition" : "file") + " emuMMC).\n\n"
        "Every title it knows about is removed: record, entry and files, from the card and from "
        "the emuMMC's own memory. The console's NAND keeps its games and saves.",
        "Clean", [this]()
        {
            auto* working = ui::working("Cleaning this NAND…");
            aurore::async([this, working]()
                {
                install::Removed gone = install::removeAll(
                    [working](const std::string& line)
                    { aurore::sync([working, line]() { working->setText(line); }); },
                    true);

                aurore::sync([this, working, gone]()
                    {
                    working->close();
                    files::writeFile(paths::join(paths::logsDir(), "remove.txt"), gone.steps);
                    notify(gone.ok ? "NAND cleaned" : "Clean stopped early",
                        gone.ok ? std::to_string(gone.contents) + " content files deleted"
                                : gone.error);
                    this->reload(); });
                });
        });
}

void LibraryTab::applyView()
{
    if (!this->grid || !this->list)
        return;

    this->grid->setVisibility(this->covers ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
    this->list->setVisibility(this->covers ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);

    if (this->toggle)
    {
        this->toggle->setText(this->covers ? "Show as rows" : "Show as covers");
        cadran::kit::fit_button(this->toggle);
    }
}

void LibraryTab::applyDensity()
{
    if (!this->grid)
        return;

    const bool compact = Config::get().gridDensity == "compact";
    this->grid->setSpanCount(compact ? 7 : 5);
    this->grid->setItemHeight(aurore::dp(compact ? 172 : 228));
    if (auto* snapping = dynamic_cast<SnappingGrid*>(this->grid))
        snapping->setRowStep(aurore::dp(compact ? 188 : 244));

    if (this->density)
    {
        this->density->setText(compact ? "Roomier" : "Tighter");
        cadran::kit::fit_button(this->density);
    }
}

void LibraryTab::toggleDensity()
{
    Config& config      = Config::get();
    config.gridDensity  = config.gridDensity == "compact" ? "comfortable" : "compact";
    config.save();
    this->applyDensity();

    aurore::Application::giveFocus(static_cast<aurore::View*>(this->density));
}

void LibraryTab::toggleView()
{
    this->covers = !this->covers;
    this->applyView();

    // The view that was just shown takes the focus, so the way back is not a
    // stick's worth of presses away
    aurore::Application::giveFocus(this->covers ? static_cast<aurore::View*>(this->grid)
                                                : static_cast<aurore::View*>(this->list));
}

void LibraryTab::addRow(int section, size_t index)
{
    const titles::Title& title = this->items[index];
    const Verdict verdict = index < this->verdicts.size() ? this->verdicts[index] : Verdict{};
    Row row;
    row.title   = title.name;
    row.detail  = title.author;
    row.badge   = verdict.badge;
    row.tone    = verdict.tone;
    row.payload = static_cast<int>(index);
    row.icon    = title.iconPath.empty() ? "" : title.iconPath;
    row.opens   = true;
    this->source.add(section, row);
}

void LibraryTab::choose(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= this->items.size())
        return;

    const titles::Title title = this->items[static_cast<size_t>(index)];

    // Two buttons: start it, or take it back out of the console. Removal is
    // here, next to the thing being removed, on purpose.
    auto* dialog = new aurore::Dialog(title.name + "\n\nTitle id " + title.hex() + "   ·   Version " +
                                      title.version);
    dialog->addButton("Start", [title]()
        {
            std::string error;
            if (!titles::launch(title.id, error))
                notify("Cannot start " + title.name, error); });
    dialog->addButton("Inspect", [this, title]()
        {
            // The console's own entry, written out in the shape an install
            // builds, so the two can be compared without touching either
            std::string report = install::describeEntry(title.id);
            files::writeFile(paths::join(paths::logsDir(), "entry-" + title.hex() + ".txt"),
                title.name + "\nTitle id " + title.hex() + "\n\n" + report);
            notify("Entry written to logs", "entry-" + title.hex() + ".txt"); });
    dialog->addButton("Remove", [this, title]()
        {
            confirm("Remove " + title.name + "?",
                title.here ? "Its record, its entry and its contents are deleted from the card. "
                             "Saves are kept."
                           : "This NAND has no content for it — the record was left by the other "
                             "NAND's install. Its record is dropped here; the other NAND is untouched.",
                "Remove", [this, title]()
                {
                    auto* working = ui::working("Removing " + title.name);
                    aurore::async([this, title, working]()
                        {
                        install::Removed gone = install::remove(title.id,
                            [working](const std::string& line)
                            { aurore::sync([working, line]() { working->setText(line); }); });

                        aurore::sync([this, working, gone, title]()
                            {
                            working->close();
                            files::writeFile(paths::join(paths::logsDir(), "remove.txt"),
                                title.name + "\n" + gone.steps);
                            if (!gone.ok)
                                notify("Could not remove " + title.name, gone.error);
                            this->reload(); });
                        });
                }); });
    dialog->open();
}

} // namespace relay::ui
