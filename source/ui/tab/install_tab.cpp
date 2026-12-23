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

#include <cstdio>

namespace relay::ui
{

namespace
{

constexpr int ROW_PACKAGE = 1;
constexpr int ROW_LINK    = 2;
constexpr int ROW_DBI     = 3;
constexpr int ROW_RESCAN  = 4;
constexpr int ROW_INSPECT = 5;
constexpr int ROW_CONVERT = 6;
constexpr int ROW_INSTALL = 7;
constexpr int ROW_BACKLOG = 8;

std::string kindLine(const package::Package& item)
{
    std::string line = files::human(item.size);
    if (!item.kind.empty())
        line += "   ·   " + item.kind;
    if (item.contents > 0)
        line += "   ·   " + std::to_string(item.contents) + " contents";
    if (item.ticket)
        line += "   ·   ticket";
    return line;
}

// What a package can carry, in the content manager's own numbering (libnx's
// NcmContentMetaType, which is what install.cpp reads)
constexpr uint8_t KIND_GAME   = 0x80;
constexpr uint8_t KIND_UPDATE = 0x81;
constexpr uint8_t KIND_ADD_ON = 0x82;

/// "0100ABCD12340000": the id as the console writes it, and as the covers
/// are kept.
std::string hexId(uint64_t id)
{
    char text[20];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(id));
    return text;
}

/// A version as the console writes it in its own entries: 0x00010003 is 1.0.3
std::string versionText(uint32_t version)
{
    return std::to_string((version >> 16) & 0xFFFF) + "." + std::to_string((version >> 8) & 0xFF) + "." +
           std::to_string(version & 0xFF);
}

/// A version as the home menu shows it ("1.0.3"), 0 when it is not one.
uint32_t versionValue(const std::string& text)
{
    unsigned major = 0, minor = 0, micro = 0;
    if (std::sscanf(text.c_str(), "%u.%u.%u", &major, &minor, &micro) < 2)
        return 0;
    return static_cast<uint32_t>((major << 16) | (minor << 8) | micro);
}

/// The game a package belongs to: its own id for the game itself, and for an
/// update or an add-on the id the console files it under. An add-on's id is
/// its game's plus its own number, which lives in the low twelve bits.
uint64_t gameOf(const install::Meta& meta)
{
    if (meta.type == KIND_UPDATE && meta.patchId != 0)
        return meta.patchId;
    if (meta.type == KIND_ADD_ON)
        return meta.id & ~static_cast<uint64_t>(0xFFF);
    return meta.id;
}

/// What a package is called on the card, without the extension.
std::string titleOf(const package::Package& item)
{
    const std::string extension = relay::paths::extension(item.name);
    if (extension.empty())
        return item.name;
    return item.name.substr(0, item.name.size() - extension.size() - 1);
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

/// The second ink: what is said beside the thing, not the thing itself.
NVGcolor quiet()
{
    NVGcolor colour = aurore::Application::getTheme().getColor("aurore/text");
    colour.a        = 0.7f;
    return colour;
}

/// Lines of a page as one label: a sentence each.
std::string said(const std::vector<std::string>& lines)
{
    std::string text;
    for (const std::string& line : lines)
        text += (text.empty() ? "" : "\n") + line;
    return text;
}

/// A list of them in a sentence: "1.0.1, 1.0.2 and 1.0.3".
std::string listed(const std::vector<std::string>& items)
{
    std::string text;
    for (size_t i = 0; i < items.size(); i++)
    {
        if (i > 0)
            text += (items.size() == 2 ? " and " : i + 1 == items.size() ? " and " : ", ");
        text += items[i];
    }
    return text;
}

/// A package's own page, drawn the way the console draws a game's: its cover
/// beside what it is, and what can be done with it underneath.
class PackagePage : public aurore::Box
{
  public:
    PackagePage(package::Package item, std::vector<package::Package> beside,
        std::function<void(const std::string&, std::function<void()>)> install,
        std::function<void(const std::string&)> handOff, std::function<void()> refresh)
        : item(std::move(item)), beside(std::move(beside)), install(std::move(install)),
          handOff(std::move(handOff)), refresh(std::move(refresh))
    {
        this->setAxis(aurore::Axis::COLUMN);
        this->setGrow(1);

        auto* scroll = new aurore::ScrollingFrame();
        scroll->setGrow(1);

        auto* column = new aurore::Box(aurore::Axis::COLUMN);
        column->setGap(aurore::dp(18));
        column->setPadding(aurore::dp(22), aurore::dp(26), aurore::dp(10), aurore::dp(26));

        auto* top = new aurore::Box(aurore::Axis::ROW);
        top->setGap(aurore::dp(24));
        top->setAlignItems(aurore::AlignItems::FLEX_START);

        // The cover, when a catalogue knows one for this game: kept out of
        // the way until then, so the words are not pushed aside by a hole
        this->cover = new aurore::Image();
        this->cover->setScalingType(aurore::ImageScalingType::FILL);
        this->cover->setCornerRadius(aurore::dp(10));
        this->cover->setWidth(aurore::dp(196));
        this->cover->setHeight(aurore::dp(196));
        this->cover->setShrink(0);
        this->cover->setVisibility(aurore::Visibility::GONE);
        top->addView(this->cover);

        this->letter = new LetterTile();
        this->letter->setGrow(0);
        this->letter->setWidth(aurore::dp(196));
        this->letter->setHeight(aurore::dp(196));
        this->letter->setShrink(0);
        this->letter->set(titleOf(this->item));
        top->addView(this->letter);

        auto* about = new aurore::Box(aurore::Axis::COLUMN);
        about->setGrow(1);
        about->setWidth(0);
        about->setGap(aurore::dp(6));

        this->title = new aurore::Label();
        this->title->setFontSize(33);
        this->title->setText(titleOf(this->item));
        about->addView(this->title);

        this->facts = new aurore::Label();
        this->facts->setFontSize(20);
        this->facts->setTextColor(quiet());
        this->facts->setText(files::human(this->item.size));
        about->addView(this->facts);

        this->what = new aurore::Label();
        this->what->setFontSize(21);
        this->what->setMarginTop(aurore::dp(6));
        this->what->setText("Reading the package…");
        about->addView(this->what);

        this->where = new aurore::Label();
        this->where->setFontSize(17);
        this->where->setTextColor(quiet());
        this->where->setMarginTop(aurore::dp(4));
        this->where->setText(relay::paths::display(this->item.path));
        about->addView(this->where);

        top->addView(about);
        column->addView(top);

        this->state = new aurore::Label();
        this->state->setFontSize(20);
        this->state->setLineHeight(1.35f);
        this->state->setText(" ");
        column->addView(this->state);

        scroll->addView(column);
        this->addView(scroll);

        // What can be done with it, under it where the console puts them
        auto* actions = new aurore::Box(aurore::Axis::ROW);
        actions->setGrow(0);
        actions->setGap(aurore::dp(12));
        actions->setPadding(aurore::dp(6), aurore::dp(26), aurore::dp(18), aurore::dp(26));
        actions->addView(this->action("Install", &aurore::BUTTONSTYLE_PRIMARY, [this]() { this->putIn(); }));
        actions->addView(this->action("Read meta", nullptr, [this]() { this->readMetaToLog(); }));
        actions->addView(this->action("Open DBI", nullptr, [this]() { this->handOff(this->item.path); }));
        actions->addView(this->action("Delete", nullptr, [this]() { this->remove(); }));
        this->addView(actions);

        this->read();
    }

    ~PackagePage() override { *this->alive = false; }

    /// The page has no answer of its own yet: everything it says is what the
    /// package and the console turn out to hold.
    void read()
    {
        auto alive             = this->alive;
        const std::string path = this->item.path;
        const std::vector<package::Package> beside = this->beside;

        aurore::async([this, alive, path, beside]()
            {
            const install::Meta meta = readMetaOf(path);

            // The console's own idea of the game: its name and the version
            // the home menu shows, which every line on the page is against
            const std::vector<titles::Title> library = titles::applications();

            // What sits beside it on the card. Only the game itself asks:
            // its update and its add-ons are the state a player wants.
            std::vector<std::string> updates;
            int addOns = 0;
            int unread = 0;
            if (meta.ok && meta.type == KIND_GAME)
            {
                for (const package::Package& other : beside)
                {
                    if (other.path == path)
                        continue;

                    const install::Meta theirs = readMetaOf(other.path);
                    if (!theirs.ok)
                    {
                        unread++;
                        continue;
                    }
                    if (gameOf(theirs) != meta.id)
                        continue;
                    if (theirs.type == KIND_UPDATE)
                        updates.push_back(versionText(theirs.version));
                    else if (theirs.type == KIND_ADD_ON)
                        addOns++;
                }
            }

            // The cover: a catalogue's picture of this game, fetched and kept
            // once, then read back from the card on every visit
            std::string titleId;
            std::vector<unsigned char> art;
            if (meta.ok && gameOf(meta) != 0)
            {
                titleId = hexId(gameOf(meta));
                if (!covers::ready(titleId))
                {
                    const std::string url = covers::artFor(titleId);
                    if (!url.empty())
                        covers::load(titleId, url, art);
                }
                if (art.empty() && covers::ready(titleId))
                    covers::read(titleId, art);
            }

            aurore::sync([this, alive, meta, library, updates, addOns, unread, art]()
                {
                if (!*alive)
                    return;
                this->show(meta, library, updates, addOns, unread, art); });
            });
    }

  private:
    aurore::Button* action(const std::string& text, const aurore::ButtonStyle* style, std::function<void()> run)
    {
        auto* button = new aurore::Button();
        button->setText(text);
        if (style)
            button->setStyle(style);
        button->setFontSize(19);
        button->registerClickAction([run](aurore::View*)
            {
            run();
            return true; });
        cadran::kit::fit_button(button);
        return button;
    }

    void show(const install::Meta& meta, const std::vector<titles::Title>& library,
        const std::vector<std::string>& updates, int addOns, int unread, const std::vector<unsigned char>& art)
    {
        // The console's own entry for this game, when it has one
        const uint64_t game       = meta.ok ? gameOf(meta) : 0;
        const titles::Title* here = nullptr;
        for (const titles::Title& title : library)
            if (title.id == game)
                here = &title;

        if (!art.empty())
        {
            this->cover->setImageFromRGBA(art.data(), covers::SIZE, covers::SIZE);
            this->cover->setVisibility(aurore::Visibility::VISIBLE);
            this->letter->setVisibility(aurore::Visibility::GONE);
        }

        std::string name = titleOf(this->item);
        if (here && !here->name.empty())
            name = here->name;
        this->title->setText(name);

        std::string facts;
        if (meta.ok)
            facts = "Version " + versionText(meta.version);
        facts += (facts.empty() ? "" : "   ·   ") + files::human(this->item.size);
        if (meta.ok && !meta.contents.empty())
            facts += "   ·   " + std::to_string(meta.contents.size()) + " contents";
        this->facts->setText(facts);

        const std::string version = here && !here->version.empty() ? here->version : "";
        std::vector<std::string> lines;

        if (!meta.ok)
        {
            this->what->setText("Relay NX cannot tell what this package carries.");
            lines.push_back("Its own description could not be read: " + meta.error + ".");
            lines.push_back("Installing it will not work until that is sorted out.");
        }
        else if (meta.type == KIND_UPDATE)
        {
            this->what->setText(here ? "This is an update for " + name + "."
                                     : "This is an update for a game the console does not have.");
            lines.push_back("It brings the game to version " + versionText(meta.version) + ".");

            const uint32_t installed = versionValue(version);
            if (!here || !here->here)
                lines.push_back("The game itself has to go in first.");
            else if (installed != 0 && installed >= meta.version)
                lines.push_back("The console already has it at that version.");
            else if (installed != 0)
                lines.push_back("The console has version " + version + ", so this one is newer.");

            if (meta.requiredApplicationVersion != 0)
                lines.push_back("It needs version " + versionText(meta.requiredApplicationVersion) + " of the game.");
        }
        else if (meta.type == KIND_ADD_ON)
        {
            this->what->setText(here ? "This is an add-on for " + name + "."
                                     : "This is an add-on for a game the console does not have.");
            if (here && !version.empty())
                lines.push_back("The console has the game at version " + version + ".");
            else if (!here)
                lines.push_back("An add-on goes in after the game itself.");
            if (meta.requiredApplicationVersion != 0)
                lines.push_back("It needs version " + versionText(meta.requiredApplicationVersion) + " of the game.");
        }
        else
        {
            this->what->setText("This is the game itself.");
            if (!here)
                lines.push_back("The console does not have this game yet.");
            else if (!here->here)
                lines.push_back("This NAND has no files for it, though its name is still listed.");
            else if (!version.empty())
                lines.push_back("The console has this game at version " + version + ".");
            else
                lines.push_back("The console has this game.");

            if (!updates.empty())
                lines.push_back((updates.size() == 1 ? "An update to version " : "Updates to versions ") +
                                listed(updates) + (updates.size() == 1 ? " is" : " are") + " on the card too.");
            else if (unread == 0)
                lines.push_back("No update for it is on the card.");

            if (addOns > 0)
                lines.push_back(std::to_string(addOns) + (addOns == 1 ? " add-on for it is" : " add-ons for it are") +
                                " on the card too.");
            else if (unread == 0)
                lines.push_back("No add-ons for it are on the card.");
        }

        this->state->setText(said(lines));
    }

    void putIn()
    {
        auto alive             = this->alive;
        const std::string path = this->item.path;
        this->install(path, [this, alive]()
            {
            // Nothing on the card to look at any more: the page goes back to
            // the list it came from
            if (*alive)
                this->dismiss(); });
    }

    void readMetaToLog()
    {
        const std::string path = this->item.path;
        auto* reading          = working("Reading the meta…");
        aurore::async([path, reading]()
            {
            const std::string report = install::describeMeta(path);
            aurore::sync([path, reading, report]()
                {
                reading->close();
                relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "meta.txt"),
                    relay::paths::filename(path) + "\n" + report);
                notify("Meta written to logs", "meta.txt"); });
            });
    }

    void remove()
    {
        auto alive             = this->alive;
        const std::string path = this->item.path;
        const std::string name = relay::paths::filename(path);
        confirm("Delete this package?",
            name + "\n\nThe file is taken off the card. Nothing installed from it is touched.", "Delete",
            [this, alive, path, name]()
            {
                relay::files::remove(path);
                this->refresh();
                toast("Deleted " + name);
                if (*alive)
                    this->dismiss(); });
    }

    package::Package item;
    std::vector<package::Package> beside;
    std::function<void(const std::string&, std::function<void()>)> install;
    std::function<void(const std::string&)> handOff;
    std::function<void()> refresh;

    aurore::Image* cover  = nullptr;
    LetterTile* letter     = nullptr;
    aurore::Label* title  = nullptr;
    aurore::Label* facts  = nullptr;
    aurore::Label* what   = nullptr;
    aurore::Label* where  = nullptr;
    aurore::Label* state  = nullptr;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

} // namespace

InstallTab::InstallTab()
{
    this->addView(pageHeader("Install", "Packages on the card, and anything behind a link"));

    this->status = new aurore::Label();
    this->status->setId("relay/status");
    this->status->setFontSize(20);
    this->status->setMarginLeft(24);
    this->status->setMarginTop(12);
    this->status->setMarginBottom(8);
    this->addView(this->status);

    this->recent = new aurore::Box(aurore::Axis::ROW);
    this->recent->setGrow(0);
    this->recent->setGap(aurore::dp(10));
    this->recent->setMarginLeft(aurore::dp(24));
    this->recent->setMarginRight(aurore::dp(24));
    this->recent->setMarginTop(aurore::dp(4));
    this->addView(this->recent);

    this->empty = emptyState("download", "Nothing on the card yet",
        "A source lists the packages you can pick from, and Install from a link fetches one and puts "
        "it on the home menu in a single step.");
    this->addView(this->empty);

    this->list = makeList(&this->source);
    this->addView(this->list);

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->registerAction("Look again", aurore::BUTTON_Y, [this](aurore::View*)
        {
        this->reload();
        return true; });

    this->reload();
}

void InstallTab::reload()
{
    Config& config = Config::get();
    this->packages = package::scan(config.downloadDir);

    this->source.clear();

    // The card says it when there is nothing; a heading over nothing does not
    const int section = this->packages.empty() ? -1 : this->source.addSection("Packages on the card");
    if (this->empty)
        this->empty->setVisibility(this->packages.empty() ? aurore::Visibility::VISIBLE
                                                          : aurore::Visibility::GONE);
    for (size_t i = 0; i < this->packages.size(); i++)
    {
        const package::Package& item = this->packages[i];
        Row row;
        row.title   = item.name;
        row.detail  = kindLine(item);
        row.badge   = "";
        row.payload = ROW_PACKAGE * 1000 + static_cast<int>(i);
        row.opens   = true;
        this->source.add(section, row);
    }

    // The last few that went in, as a strip: what this tab did lately, at
    // the top where it is seen before anything else
    this->showRecent();

    // What was kept in a catalogue for later, waiting to be taken
    const std::vector<backlog::Item> kept = backlog::all();
    if (!kept.empty())
    {
        const int waiting = this->source.addSection("Kept for later");
        for (size_t i = 0; i < kept.size(); i++)
        {
            Row row;
            row.title   = kept[i].title;
            row.detail  = "Press to install it" + (kept[i].size > 0 ? "   ·   " + files::human(kept[i].size) : "");
            row.badge   = "waiting";
            row.tone    = Tone::Warn;
            row.payload = ROW_BACKLOG * 1000 + static_cast<int>(i);
            row.opens   = true;
            this->source.add(waiting, row);
        }
    }

    int actions = this->source.addSection("Install");
    Row link;
    link.title   = "Install from a link…";
    link.detail  = "Paste a link from the DBI site, or any server of yours";
    link.payload = ROW_LINK;
    link.opens   = true;
    this->source.add(actions, link);

    const std::string found = dbi::find();
    Row dbiRow;
    dbiRow.title   = "Open DBI";
    dbiRow.detail  = found.empty() ? "DBI is not on the card: put dbi.nro in /switch/"
                                   : paths::display(found);
    dbiRow.badge   = found.empty() ? "missing" : "ready";
    dbiRow.payload = ROW_DBI;
    dbiRow.opens   = true;
    this->source.add(actions, dbiRow);

    Row install;
    install.title   = "Install the packages on the card…";
    install.detail  = "Writes them into the console, no DBI";
    install.payload = ROW_INSTALL;
    install.opens   = true;
    this->source.add(actions, install);

    Row convert;
    convert.title   = "Convert NSZ packages…";
    convert.detail  = "Take the compressed packages apart, one .nsp each";
    convert.badge   = std::to_string(std::count_if(this->packages.begin(), this->packages.end(),
                                    [](const package::Package& item)
                                    { return relay::paths::extension(item.path) == "nsz"; })) + " to do";
    convert.payload = ROW_CONVERT;
    convert.opens   = true;
    this->source.add(actions, convert);

    Row inspect;
    inspect.title   = "What is inside a package?";
    inspect.detail  = "Read a link's index without downloading the file";
    inspect.payload = ROW_INSPECT;
    inspect.opens   = true;
    this->source.add(actions, inspect);

    Row rescan;
    rescan.title   = "Look again";
    rescan.detail  = "Rescan the packages folder";
    rescan.payload = ROW_RESCAN;
    rescan.opens   = true;
    this->source.add(actions, rescan);

    this->status->setText("Relay NX   ·   " + std::to_string(this->packages.size()) +
                          (this->packages.size() == 1 ? " package in " : " packages in ") +
                          paths::display(config.downloadDir));
    this->list->reloadData();
}

void InstallTab::choose(const Row& row)
{
    if (row.payload == ROW_LINK)
    {
        this->fromLink();
        return;
    }
    if (row.payload == ROW_DBI)
    {
        this->handOff();
        return;
    }
    if (row.payload == ROW_INSTALL)
    {
        this->installHere();
        return;
    }
    if (row.payload == ROW_CONVERT)
    {
        this->convert();
        return;
    }
    if (row.payload == ROW_INSPECT)
    {
        askText("Inspect a package", "A link to a .nsp or .nsz", "", [](std::string text)
            {
                while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
                    text.pop_back();
                if (text.empty())
                    return;
                if (text.find("://") == std::string::npos)
                    text = "https://" + text;
                inspectRemote(text);
            });
        return;
    }
    if (row.payload == ROW_RESCAN)
    {
        this->reload();
        return;
    }
    if (row.payload / 1000 == ROW_BACKLOG)
    {
        const std::vector<backlog::Item> kept = backlog::all();
        const size_t index                    = static_cast<size_t>(row.payload % 1000);
        if (index >= kept.size())
            return;

        const backlog::Item item = kept[index];
        // It leaves the backlog once it is fetched: what is kept here is a
        // note to come back to, not a second copy of the package
        backlog::remove(item.url);
        download(item.url, item.filename, item.size, [this]() { this->reload(); });
        return;
    }

    int index = row.payload % 1000;
    if (row.payload / 1000 != ROW_PACKAGE || static_cast<size_t>(index) >= this->packages.size())
        return;

    this->openTitle(static_cast<size_t>(index));
}

void InstallTab::showRecent()
{
    if (!this->recent)
        return;

    this->recent->clearViews();

    const std::vector<recent::Entry> entries = recent::all();
    if (entries.empty())
    {
        this->recent->setVisibility(aurore::Visibility::GONE);
        return;
    }
    this->recent->setVisibility(aurore::Visibility::VISIBLE);

    auto* heading = new aurore::Label();
    heading->setText("Just installed");
    heading->setFontSize(18);
    heading->setMarginRight(aurore::dp(6));
    heading->setAlignSelf(aurore::AlignSelf::CENTER);
    NVGcolor quiet = aurore::Application::getTheme().getColor("aurore/text");
    quiet.a        = 0.7f;
    heading->setTextColor(quiet);
    this->recent->addView(heading);

    for (const recent::Entry& entry : entries)
    {
        auto* card = new aurore::Box(aurore::Axis::COLUMN);
        card->setGrow(0);
        card->setWidth(aurore::dp(104));
        card->setGap(aurore::dp(5));

        auto* tile = new LetterTile();
        tile->setGrow(0);
        tile->setWidth(aurore::dp(52));
        tile->setHeight(aurore::dp(52));
        tile->setAlignSelf(aurore::AlignSelf::CENTER);
        tile->set(entry.name);
        card->addView(tile);

        auto* name = new aurore::Label();
        name->setText(entry.name);
        name->setFontSize(13);
        name->setSingleLine(true);
        name->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
        name->setThemeColor("textColor", "aurore/text_secondary");
        card->addView(name);

        this->recent->addView(card);
    }
}

void InstallTab::openTitle(size_t index)
{
    if (index >= this->packages.size())
        return;

    const package::Package item = this->packages[index];

    // The page is the tab's own, and its actions come back here: an install
    // from a title page ends in the same list an install from the top of the
    // tab does
    auto* page = new PackagePage(item, this->packages,
        [this](const std::string& path, std::function<void()> done)
        { this->runInstall({ path }, true, std::move(done)); },
        [this](const std::string& path)
        { this->handOff(Config::get().dbiPassPath ? path : ""); },
        [this]()
        { this->reload(); });

    pushScreen(page, titleOf(item));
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
    std::string text = std::to_string(targets.size()) + " package(s) will be written into this NAND's content storage.\n\n"
                       "Normally the title is announced to the console afterwards, which is what makes it "
                       "appear straight away. \"Let the console decide\" writes everything but skips that step, "
                       "and the console builds the record itself on the next boot.";
    auto* dialog = new aurore::Dialog("Install from the card?\n\n" + text);
    dialog->addButton("Cancel", [] {});
    dialog->addButton("Install", [this, targets]()
        { this->runInstall(targets, true); });
    dialog->addButton("Let the console decide", [this, targets]()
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
                relay::recent::remember(relay::recent::nameOfFile(path));
                relay::files::remove(path);
            }
        }

        aurore::sync([this, dialog, summary, onDone]()
            {
            dialog->close();
            relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "install.txt"), summary);
            this->reload();
            if (onDone)
                onDone();
            std::string line = summary;
            for (char& c : line)
                if (c == '\n')
                    c = ' ';
            if (line.size() > 200)
                line.resize(200);
            this->status->setText(line);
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
                    std::string line = "Converted: ";
                    for (char c : *report)
                        line += (c == '\n') ? ' ' : c;
                    if (line.size() > 150)
                        line.resize(150);
                    this->status->setText(line);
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
