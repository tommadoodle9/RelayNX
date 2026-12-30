// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — install: the packages on the card, and the hand-off that
// installs them

#include "ui/tab/install_tab.hpp"

#include "core/backlog.hpp"
#include "core/config.hpp"
#include "core/package.hpp"
#include "core/recent.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "app.hpp"

#include "core/covers.hpp"
#include "core/install.hpp"
#include "core/job.hpp"
#include "core/ncz.hpp"
#include "core/sources.hpp"
#include "core/titles.hpp"
#include "ui/tab/sources_tab.hpp"

#include <aurore/cadran/ui/cadran_kit.hpp>
#include <aurore/cadran/ui/ui.hpp>

#include <algorithm>
#include <cstdio>

namespace relay::ui
{

namespace kit = cadran::kit;

namespace
{

constexpr int ROW_PACKAGE = 1;
constexpr int ROW_LINK    = 2;
constexpr int ROW_DBI     = 3;
constexpr int ROW_INSPECT = 5;
constexpr int ROW_CONVERT = 6;
constexpr int ROW_BACKLOG = 8;
constexpr int ROW_RECENT  = 9;

// What a package can carry, in the content manager's own numbering (libnx's
// NcmContentMetaType, which is what install.cpp reads)
constexpr uint8_t KIND_GAME   = 0x80;
constexpr uint8_t KIND_UPDATE = 0x81;
constexpr uint8_t KIND_ADD_ON = 0x82;

/// An update's number as people count them: the console keeps it in the top
/// half of the version, one more for each update a game had. It is not the
/// "1.0.3" the home menu shows, and nothing in a package says which is which
std::string updateNumber(uint32_t version)
{
    return "Update " + std::to_string(version >> 16);
}

/// What a package says it is, from the id in its name: enough for a line in
/// a list, without opening the file
std::string kindOf(uint64_t id)
{
    switch (titles::partOf(id))
    {
        case titles::Part::Update:
            return "Update";
        case titles::Part::AddOn:
            return "Add-on";
        case titles::Part::Game:
            break;
    }
    return id == 0 ? "Package" : "Game";
}

std::string packageLine(const package::Package& item)
{
    std::string line = kindOf(titles::idInName(item.name)) + "  ·  " + files::human(item.size);
    if (relay::paths::extension(item.path) == "nsz")
        line += "  ·  compressed";
    return line;
}

/// The id covers and icons are kept under: the game's, whatever part of it
/// the file is
std::string coverIdOf(const std::string& file)
{
    const uint64_t id = titles::idInName(file);
    return id == 0 ? std::string() : titles::hexOf(titles::baseOf(id));
}

/// What a package is called on the card, without its tags and extension.
std::string titleOf(const package::Package& item)
{
    const std::string name = recent::nameOfFile(item.name);
    return name.empty() ? item.name : name;
}

/// What a package carries, read the plain way when the package brings a
/// plain content meta and out of its own content meta archive when it does
/// not. Blocking: run it off the frame.
install::Meta readMetaOf(const std::string& path)
{
    install::Meta meta = install::readMeta(path);
    if (!meta.ok)
        meta = install::readMetaFromCnmt(path, relay::paths::keysFile());
    return meta;
}

/// A package's own page: the cover beside what it is, what can be done with
/// it right under that, and what the console already holds below.
class PackagePage : public aurore::Box
{
  public:
    PackagePage(package::Package item, std::vector<package::Package> beside,
        std::function<void(const std::string&, std::function<void()>)> install,
        std::function<void(const std::string&)> handOff, std::function<void()> refresh)
        : item(std::move(item)), beside(std::move(beside)), install(std::move(install)),
          handOff(std::move(handOff)), refresh(std::move(refresh))
    {
        this->setAxis(aurore::Axis::ROW);
        this->setGrow(1);
        this->setAlignItems(aurore::AlignItems::FLEX_START);
        this->setPadding(aurore::dp(36), aurore::dp(64), aurore::dp(24), aurore::dp(64));

        this->cover = new CoverArt(20.0f);
        this->cover->setWidth(aurore::dp(300));
        this->cover->setHeight(aurore::dp(300));
        this->cover->setShrink(0);
        this->cover->setMarginRight(aurore::dp(44));
        this->cover->showTitle(coverIdOf(this->item.name), titleOf(this->item));
        this->addView(this->cover);

        auto* about = new aurore::Box(aurore::Axis::COLUMN);
        about->setGrow(1);
        about->setWidth(0);

        this->title = kit::display(titleOf(this->item), 34);
        about->addView(this->title);

        this->facts = kit::label(packageLine(this->item), 18, "cadran/text2");
        this->facts->setMarginTop(aurore::dp(8));
        about->addView(this->facts);

        auto* actions = new aurore::Box(aurore::Axis::ROW);
        actions->setGap(aurore::dp(12));
        actions->setMarginTop(aurore::dp(26));
        actions->addView(new Pill("download", "Install", [this]() { this->putIn(); }, true));
        actions->addView(new Pill("list", "More", [this]() { this->more(); }));
        actions->addView(new Pill("trash", "Delete", [this]() { this->remove(); }));
        about->addView(actions);

        aurore::Box* card = kit::card(false, false);
        card->setMarginTop(aurore::dp(28));
        card->setGap(aurore::dp(10));
        this->state = kit::label("Reading the package…", 17, "cadran/text");
        this->state->setLineHeight(1.5f);
        card->addView(this->state);
        this->where = kit::label(relay::paths::display(this->item.path), 14, "cadran/text3");
        card->addView(this->where);
        about->addView(card);

        this->addView(about);
        this->read();
    }

    ~PackagePage() override { *this->alive = false; }

  private:
    void read()
    {
        aurore::async([this, alive = this->alive, path = this->item.path, beside = this->beside]()
            {
            const install::Meta meta                 = readMetaOf(path);
            const std::vector<titles::Title> library = titles::applications();

            // What waits beside it on the card, by the ids in the names
            int updates = 0;
            int addOns  = 0;
            for (const package::Package& other : beside)
            {
                const uint64_t id = titles::idInName(other.name);
                if (!meta.ok || other.path == path || id == 0 || titles::baseOf(id) != titles::baseOf(meta.id))
                    continue;
                updates += titles::partOf(id) == titles::Part::Update;
                addOns += titles::partOf(id) == titles::Part::AddOn;
            }

            aurore::sync([this, alive, meta, library, updates, addOns]()
                {
                if (*alive)
                    this->show(meta, library, updates, addOns); }); });
    }

    void show(const install::Meta& meta, const std::vector<titles::Title>& library, int updates, int addOns)
    {
        if (!meta.ok)
        {
            this->state->setText("Relay NX cannot tell what this package holds, so installing it is not "
                                 "likely to work.\nThe reason: " + meta.error + ".");
            return;
        }

        const uint64_t game       = titles::baseOf(meta.id);
        const titles::Title* here = nullptr;
        for (const titles::Title& title : library)
            if (title.id == game && title.here)
                here = &title;

        if (here)
            this->title->setText(here->name);
        this->cover->showTitle(titles::hexOf(game), here ? here->name : titleOf(this->item));

        const bool isGame = meta.type == KIND_GAME;
        this->facts->setText((meta.type == KIND_UPDATE   ? updateNumber(meta.version)
                                 : meta.type == KIND_ADD_ON ? std::string("Add-on")
                                                            : std::string("Game")) +
                             "  ·  " + files::human(this->item.size));

        std::string said;
        const auto say = [&said](const std::string& line) { said += (said.empty() ? "" : "\n") + line; };

        if (here)
            say("The game is on this console" +
                (here->version.empty() ? std::string(".") : ", at version " + here->version + "."));
        else
            say(isGame ? "This game is not on the console yet."
                       : "The game itself is not on this console. Install that first.");

        if (isGame && updates > 0)
            say(addOns > 0 ? "An update and " + std::to_string(addOns) + (addOns == 1 ? " add-on" : " add-ons") +
                                 " for it are on the card too."
                           : "An update for it is on the card too.");
        else if (isGame && addOns > 0)
            say(std::to_string(addOns) + (addOns == 1 ? " add-on for it is" : " add-ons for it are") +
                " on the card too.");
        this->state->setText(said);
    }

    void putIn()
    {
        this->install(this->item.path, [this, alive = this->alive]()
            {
            if (*alive)
                this->dismiss(); });
    }

    void more()
    {
        const std::string path = this->item.path;
        ::ui::pick_actions(titleOf(this->item),
            { ::ui::Choice("Open in DBI", [this, alive = this->alive, path]()
                  {
                  if (*alive)
                      this->handOff(path); },
                  "upload"),
                ::ui::Choice("Save its details to the logs", [path]()
                    {
                    auto* reading = working("Reading the package…");
                    aurore::async([path, reading]()
                        {
                        const std::string report = install::describeMeta(path);
                        aurore::sync([path, reading, report]()
                            {
                            reading->close();
                            files::writeFile(paths::join(paths::logsDir(), "meta.txt"),
                                paths::filename(path) + "\n" + report);
                            toast("Saved as meta.txt in the logs"); }); }); },
                    "file") });
    }

    void remove()
    {
        const std::string path = this->item.path;
        ::ui::confirm_danger("Delete this package?\n\n" + titleOf(this->item) +
                                 " is taken off the card. Nothing already installed is touched.",
            "Delete", [this, alive = this->alive, path]()
            {
                files::remove(path);
                toast("Package deleted");
                if (!*alive)
                    return;
                this->refresh();
                this->dismiss(); });
    }

    package::Package item;
    std::vector<package::Package> beside;
    std::function<void(const std::string&, std::function<void()>)> install;
    std::function<void(const std::string&)> handOff;
    std::function<void()> refresh;

    CoverArt* cover      = nullptr;
    aurore::Label* title = nullptr;
    aurore::Label* facts = nullptr;
    aurore::Label* state = nullptr;
    aurore::Label* where = nullptr;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

} // namespace

InstallTab::InstallTab()
{
    this->header = new PageHeader("Install", "");
    this->all    = new Pill("download", "Install all", [this]() { this->installHere(); }, true);
    this->header->addAction(this->all);
    this->addView(this->header);

    this->list = makeList(&this->source);
    this->addView(this->list);
    this->setDefaultFocusedIndex(1); // the rows, before the heading

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->registerAction("Look again", aurore::BUTTON_Y, [this](aurore::View*)
        {
        this->reload();
        toast("Looked through the packages folder again");
        return true; });

    this->reload();
}

void InstallTab::willAppear(bool resetState)
{
    Page::willAppear(resetState);
    // Something may have been fetched, kept or installed from another tab
    // since this one was last looked at
    if (this->seen)
        this->reload();
    this->seen = true;
}

void InstallTab::reload()
{
    Config& config = Config::get();
    this->packages = package::scan(config.downloadDir);
    this->source.clear();

    size_t ready      = 0;
    size_t compressed = 0;
    for (const package::Package& item : this->packages)
    {
        ready += relay::paths::extension(item.path) == "nsp";
        compressed += relay::paths::extension(item.path) == "nsz";
    }

    const int waiting = this->source.addSection("On the card");
    if (this->packages.empty())
    {
        Row note;
        note.note   = true;
        note.glyph  = "download";
        note.title  = "No packages on the card";
        note.detail = "Pick a game in Sources, or install straight from a link below.";
        this->source.add(waiting, note);
    }
    for (size_t i = 0; i < this->packages.size(); i++)
    {
        const package::Package& item = this->packages[i];
        Row row;
        row.title   = titleOf(item);
        row.detail  = packageLine(item);
        row.thumb   = coverIdOf(item.name);
        row.glyph   = "file";
        row.payload = ROW_PACKAGE * 1000 + static_cast<int>(i);
        row.opens   = true;
        this->source.add(waiting, row);
    }

    const std::vector<backlog::Item> kept = backlog::all();
    const int later                       = this->source.addSection("Kept for later");
    for (size_t i = 0; i < kept.size(); i++)
    {
        Row row;
        row.title   = recent::nameOfFile(kept[i].title);
        row.detail  = kept[i].size > 0 ? files::human(kept[i].size) + " to fetch" : "Waiting to be fetched";
        row.thumb   = coverIdOf(kept[i].filename);
        row.glyph   = "tag";
        row.payload = ROW_BACKLOG * 1000 + static_cast<int>(i);
        row.opens   = true;
        this->source.add(later, row);
    }

    const int add = this->source.addSection("Add something");
    Row link;
    link.title   = "Install from a link";
    link.detail  = "A package, or a page that lists some";
    link.glyph   = "globe";
    link.payload = ROW_LINK;
    link.opens   = true;
    this->source.add(add, link);

    Row inspect;
    inspect.title   = "Look inside a link";
    inspect.detail  = "See what a package holds before fetching it";
    inspect.glyph   = "eye";
    inspect.payload = ROW_INSPECT;
    inspect.opens   = true;
    this->source.add(add, inspect);

    if (compressed > 0)
    {
        Row convert;
        convert.title   = "Unpack compressed packages";
        convert.detail  = "Turns each .nsz into a .nsp other installers can read";
        convert.badge   = std::to_string(compressed) + " waiting";
        convert.glyph   = "bolt";
        convert.payload = ROW_CONVERT;
        convert.opens   = true;
        this->source.add(add, convert);
    }

    const std::string found = dbi::find();
    Row dbiRow;
    dbiRow.title   = "Open DBI";
    dbiRow.detail  = found.empty() ? "Not on this card. Put dbi.nro in /switch to use it"
                                   : "Closes Relay NX and starts DBI";
    dbiRow.glyph   = "upload";
    dbiRow.payload = ROW_DBI;
    dbiRow.opens   = true;
    this->source.add(add, dbiRow);

    const std::vector<recent::Entry> done = recent::all();
    const int lately                      = this->source.addSection("Installed lately");
    for (size_t i = 0; i < done.size(); i++)
    {
        Row row;
        row.title   = done[i].name;
        row.detail  = done[i].titleId.empty() ? "On the home menu" : "Press to start it";
        row.thumb   = done[i].titleId;
        row.glyph   = "check";
        row.payload = ROW_RECENT * 1000 + static_cast<int>(i);
        row.opens   = !done[i].titleId.empty();
        this->source.add(lately, row);
    }

    this->all->setVisibility(ready > 0 ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
    this->all->setText(ready > 1 ? "Install all " + std::to_string(ready) : "Install it");

    const std::string space = files::human(files::freeSpace(config.downloadDir)) + " free on the card";
    this->header->setDetail(this->packages.empty()
                                ? space
                                : std::to_string(this->packages.size()) +
                                      (this->packages.size() == 1 ? " package ready  ·  " : " packages ready  ·  ") + space);
    this->list->reloadData();
}

void InstallTab::choose(const Row& row)
{
    const size_t index = static_cast<size_t>(row.payload % 1000);
    switch (row.payload >= 1000 ? row.payload / 1000 : row.payload)
    {
        case ROW_LINK:
            this->fromLink();
            return;
        case ROW_DBI:
            this->handOff();
            return;
        case ROW_CONVERT:
            this->convert();
            return;
        case ROW_INSPECT:
            askText("Look inside a link", "A link to a .nsp or .nsz", "", [](std::string text)
                {
                    while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
                        text.pop_back();
                    if (text.empty())
                        return;
                    if (text.find("://") == std::string::npos)
                        text = "https://" + text;
                    inspectRemote(text); });
            return;
        case ROW_PACKAGE:
            this->openTitle(index);
            return;
        case ROW_RECENT:
        {
            const std::vector<recent::Entry> done = recent::all();
            if (index >= done.size() || done[index].titleId.empty())
                return;
            std::string error;
            if (!titles::launch(std::strtoull(done[index].titleId.c_str(), nullptr, 16), error))
                notify("Cannot start " + done[index].name, error);
            return;
        }
        case ROW_BACKLOG:
        {
            const std::vector<backlog::Item> kept = backlog::all();
            if (index >= kept.size())
                return;
            const backlog::Item item = kept[index];
            ::ui::pick_actions(recent::nameOfFile(item.title),
                { ::ui::Choice("Install now", [this, item]()
                      {
                      // It leaves the list once it is in, not when it is
                      // pressed: a download that fails is still wanted
                      download(item.url, item.filename, item.size, [this, item]()
                          {
                          const std::vector<recent::Entry> done = recent::all();
                          if (!done.empty() && done.front().name == recent::nameOfFile(item.filename))
                              backlog::remove(item.url);
                          this->reload(); }); },
                      "download", item.size > 0 ? files::human(item.size) : ""),
                    ::ui::Choice("Take off the list", [this, item]()
                        {
                        backlog::remove(item.url);
                        this->reload(); },
                        "trash", "", "", ::ui::Choice::Tone::DANGER) });
            return;
        }
        default:
            return;
    }
}

void InstallTab::openTitle(size_t index)
{
    if (index >= this->packages.size())
        return;

    const package::Package item = this->packages[index];
    auto* page = new PackagePage(item, this->packages,
        [this](const std::string& path, std::function<void()> done)
        { this->runInstall({ path }, true, std::move(done)); },
        [this](const std::string& path)
        { this->handOff(Config::get().dbiPassPath ? path : ""); },
        [this]()
        { this->reload(); });

    pushScreen(page, "Package");
}

void InstallTab::installHere()
{
    std::vector<std::string> targets;
    for (const package::Package& item : this->packages)
        if (relay::paths::extension(item.path) == "nsp")
            targets.push_back(item.path);

    if (targets.empty())
    {
        notify("Nothing to install", "A .nsp in the packages folder is what this works on — "
                                     "convert an .nsz first.");
        return;
    }

    // This writes to the console, so it asks first — and offers the quieter
    // way in, which is to let the console build its own records at boot
    std::string text = (targets.size() == 1 ? std::string("One package goes")
                                            : std::to_string(targets.size()) + " packages go") +
                       " onto the console, and each file is deleted once it is in.\n\n"
                       "\"Finish at restart\" copies everything but leaves the home menu alone until the "
                       "console starts again.";
    auto* dialog = new aurore::Dialog("Install from the card?\n\n" + text);
    dialog->addButton("Cancel", [] {});
    dialog->addButton("Install", [this, targets]()
        { this->runInstall(targets, true); });
    dialog->addButton("Finish at restart", [this, targets]()
        { this->runInstall(targets, false); });
    dialog->open();
}

void InstallTab::runInstall(const std::vector<std::string>& targets, bool notify, std::function<void()> onDone)
{
    auto* dialog = working("Installing…");
    auto steps   = std::make_shared<std::string>();

    relay::job::started(targets.size() == 1 ? relay::paths::filename(targets.front())
                                            : std::to_string(targets.size()) + " packages");
    aurore::async([this, targets, notify, dialog, steps, onDone]()
        {
        struct Finish
        {
            ~Finish() { relay::job::finished(); }
        } finish;

        std::string summary;
        std::string failures;
        for (const std::string& path : targets)
        {
            relay::job::staged(relay::paths::filename(path));
            relay::install::Installed done = install::install(path, [dialog](const std::string& line)
                { aurore::sync([dialog, line]() { dialog->setText(line); }); }, notify);

            // A package that would not go in as it is gets taken apart and
            // tried again: the compressed one and the plain one are the same
            // title, written differently
            if (!done.ok && relay::paths::extension(path) == "nsz")
            {
                relay::package::Converted made = relay::package::depack(path);
                if (made.ok)
                {
                    relay::install::Installed second = install::install(made.path,
                        [dialog](const std::string& line) { aurore::sync([dialog, line]() { dialog->setText(line); }); },
                        notify);
                    if (second.ok)
                    {
                        done = second;
                        done.steps = "unpacked second\n" + done.steps;
                    }
                    relay::files::remove(made.path);
                }
            }
            summary += relay::paths::filename(path) + ": " +
                       (done.ok ? "installed (" + std::to_string(done.registered) + " contents)"
                                : done.error) +
                       "\n" + done.steps;
            if (done.ok)
            {
                relay::recent::remember(relay::recent::nameOfFile(path), coverIdOf(path));
                relay::files::remove(path);
            }
            else
                failures += relay::recent::nameOfFile(path) + ": " + done.error + "\n";
        }

        aurore::sync([this, dialog, summary, failures, targets, onDone]()
            {
            dialog->close();
            relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "install.txt"), summary);
            this->reload();
            if (onDone && failures.empty())
                onDone();
            if (failures.empty())
                toast(targets.size() == 1 ? "Installed, and on the home menu"
                                          : "Installed all " + std::to_string(targets.size()));
            else
                ui::notify("Some of it did not go in", failures + "\nThe whole story is in install.txt in the logs.");
            });
        });
}

void InstallTab::convert()
{
    // By name, not by what the header says: an NSZ is a PFS0 like any other
    std::vector<std::string> targets;
    for (const package::Package& item : this->packages)
        if (relay::paths::extension(item.path) == "nsz")
            targets.push_back(item.path);
    if (targets.empty())
    {
        notify("Nothing to convert", "A .nsz in the packages folder is what this works on.");
        return;
    }

    auto remaining = std::make_shared<size_t>(0);
    auto report    = std::make_shared<std::string>();

    for (const std::string& path : targets)
    {
        (*remaining)++;
        auto* dialog = working("Taking apart " + relay::paths::filename(path));
        aurore::async([this, path, dialog, remaining, report]()
            {
            // The NSP is made beside the package: a PFS0 that names each of
            // its contents, so the same index reader works on the result
            const std::string name = relay::paths::filename(path);
            relay::package::Converted made = package::depack(path,
                [dialog, name](const std::string& line)
                { aurore::sync([dialog, name, line]()
                      { dialog->setText(name + "\n\n" + line); }); });

            aurore::sync([this, path, dialog, remaining, report, made]()
                {
                dialog->close();
                if (!made.ok)
                {
                    *report += made.error + "\n";
                    (*remaining)--;
                    return;
                }
                *report += relay::paths::filename(made.path) + " — " + files::human(made.bytes) +
                           (made.verified ? " (verified)" : " (digest not checked)") + "\n";

                // The archive it came from is done with, and the scratch the
                // decompressor streamed through is large: neither is left over
                relay::files::remove(path);
                relay::files::remove(relay::paths::join(relay::paths::tempDir(), "stream.tmp"));
                if (--(*remaining) == 0)
                {
                    // A dialog opened this close to the last one is dismissed
                    // with it: the answer goes where it stays readable, and in
                    // a file as well
                    relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "convert.txt"), *report);
                    this->reload();
                    toast("Unpacked. What happened is in convert.txt in the logs");
                }
                });
            });
    }
}

void InstallTab::fromLink()
{
    askText("Install from a link", "A package (.nsp, .xci, .nsz) or a page of them", "",
        [this](std::string text)
        {
            while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
                text.pop_back();
            if (text.empty())
                return;
            if (text.find("://") == std::string::npos)
                text = "https://" + text;

            if (sources::isPackage(text))
            {
                download(text);
                return;
            }

            // A page: the files it lists, to pick from
            Source source;
            source.name    = http::host(text);
            source.url     = text;
            source.adapter = "auto";
            if (source.name.empty())
                source.name = text;
            pushScreen(catalogScreen(source), source.name);
        });
}

void InstallTab::handOff(const std::string& packagePath)
{
    Config& config = Config::get();
    const std::string found = dbi::find();
    if (found.empty())
    {
        askText("Where is DBI?", "The dbi.nro Relay NX hands installs to", config.dbiPath,
            [this](const std::string& text)
            {
                if (text.empty())
                    return;
                Config::get().dbiPath = text;
                Config::get().save();
                this->handOff(); });
        return;
    }

    dbi::Handoff handoff = dbi::chainload(found, packagePath);
    if (!handoff.ok)
    {
        notify("DBI not started", handoff.error);
        return;
    }

    // The loader starts DBI when this app is gone
    aurore::Application::quit();
}

} // namespace relay::ui
