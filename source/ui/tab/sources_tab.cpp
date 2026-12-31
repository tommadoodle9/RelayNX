// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — sources: the servers the app lists packages from

#include "ui/tab/sources_tab.hpp"

#include "core/backlog.hpp"
#include "core/config.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/install.hpp"
#include "core/job.hpp"
#include "core/console.hpp"
#include "core/package.hpp"
#include "core/picks.hpp"
#include "core/recent.hpp"
#include "core/titles.hpp"
#include "core/covers.hpp"
#include "core/sources.hpp"

#include <aurore/cadran/ui/cadran_kit.hpp>
#include <aurore/cadran/ui/ui.hpp>

#include <algorithm>
#include <map>
#include <set>

namespace relay::ui
{

namespace
{

constexpr int ROW_SOURCE      = 1;
constexpr int ROW_ADD         = 2;
constexpr int ROW_DOWNLOADS   = 3;
constexpr int ROW_DBI         = 4;
constexpr int ROW_PASS        = 6;
constexpr int ROW_IMPORT      = 7;
constexpr int ROW_PAIR        = 9;
constexpr int ROW_CONSOLE     = 10;
constexpr int ROW_COOKIE      = 11;
constexpr int ROW_SIGNIN      = 12;

std::string lowerCase(std::string text)
{
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// What was looked for last, newest first: a catalogue of two thousand
/// titles is a place where the same word is typed more than once.
std::vector<std::string> recentSearches(size_t limit = 6)
{
    std::vector<std::string> terms;
    std::string text;
    if (!relay::files::readFile(relay::paths::join(relay::paths::cacheDir(), "searches.tsv"), text))
        return terms;

    size_t at = 0;
    while (at < text.size() && terms.size() < limit)
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string line = text.substr(at, end - at);
        at                     = end + 1;
        if (!line.empty())
            terms.push_back(line);
    }
    return terms;
}

void rememberSearch(const std::string& term)
{
    if (term.empty())
        return;

    std::vector<std::string> terms = { term };
    for (const std::string& older : recentSearches(8))
        if (lowerCase(older) != lowerCase(term) && terms.size() < 8)
            terms.push_back(older);

    std::string text;
    for (const std::string& one : terms)
        text += one + "\n";
    relay::files::writeFile(relay::paths::join(relay::paths::cacheDir(), "searches.tsv"), text);
}

std::string count(size_t n, const char* one, const char* many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

} // namespace

SourcesTab::SourcesTab()
{
    this->header = new PageHeader("Sources", "");
    this->header->addAction(new Pill("plus", "Add a source", [this]() { this->addSource(); }));
    this->addView(this->header);

    this->list = makeList(&this->source);
    this->addView(this->list);
    this->setDefaultFocusedIndex(1); // the rows, before the heading

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->reload();
}

void SourcesTab::reload()
{
    Config& config = Config::get();
    this->source.clear();

    const auto add = [this](int section, const char* glyph, const std::string& title, const std::string& detail,
                         int payload, const std::string& badge = "", Tone tone = Tone::None)
    {
        Row row;
        row.glyph   = glyph;
        row.title   = title;
        row.detail  = detail;
        row.badge   = badge;
        row.tone    = tone;
        row.payload = payload;
        row.opens   = true;
        this->source.add(section, row);
    };

    const int catalogues = this->source.addSection("Browse");
    if (config.sources.empty())
    {
        Row note;
        note.note   = true;
        note.glyph  = "globe";
        note.title  = "No sources yet";
        note.detail = "A source is a server that lists what it has. Add its address, or bring over the ones DBI uses.";
        this->source.add(catalogues, note);
    }
    for (size_t i = 0; i < config.sources.size(); i++)
    {
        const Source& source = config.sources[i];
        const bool github    = source.adapter == "github" || source.url.compare(0, 7, "github:") == 0;
        add(catalogues, github ? "code" : "globe", source.name,
            github ? source.url.substr(source.url.find(':') + 1) + " on GitHub" : http::host(source.url),
            ROW_SOURCE * 1000 + static_cast<int>(i));
    }

    bool signedIn = false;
    for (const Source& source : config.sources)
        for (const std::string& header : source.headers)
            signedIn |= header.compare(0, 7, "Cookie:") == 0 || header.compare(0, 14, "Authorization:") == 0;

    const int account = this->source.addSection("Your notUltraNX account");
    add(account, "user", signedIn ? "Sign in again" : "Sign in", "Downloads belong to your account", ROW_SIGNIN,
        signedIn ? "Signed in" : "Not signed in", signedIn ? Tone::Ok : Tone::None);
    add(account, "phone", "Pair this console", "With the eight characters from your profile", ROW_PAIR);
    add(account, "key", "Paste a session", "Instead of signing in", ROW_COOKIE);
    add(account, "chip", "About this console", "Its serial number and device id, for pairing by hand", ROW_CONSOLE);

    const int setup         = this->source.addSection("Setup");
    const std::string found = relay::dbi::find();
    add(setup, "folder", "Packages folder", paths::display(config.downloadDir), ROW_DOWNLOADS);
    add(setup, "server", "Bring over DBI's servers", "Adds the ones DBI is set up with on this card", ROW_IMPORT);
    add(setup, "file", "Where DBI is", found.empty() ? "Not found. Put dbi.nro in /switch" : paths::display(found), ROW_DBI);
    add(setup, "upload", "Hand packages to DBI", "Only some builds of DBI take one when they start", ROW_PASS,
        config.dbiPassPath ? "On" : "Off", config.dbiPassPath ? Tone::Ok : Tone::None);

    this->header->setDetail(count(config.sources.size(), "place", "places") + " to get games and homebrew from");
    this->list->reloadData();
}

void SourcesTab::choose(const Row& row)
{
    Config& config = Config::get();
    int kind       = row.payload / 1000;
    int index      = row.payload % 1000;

    if (kind == ROW_SOURCE)
    {
        this->openCatalog(static_cast<size_t>(index));
        return;
    }

    switch (row.payload)
    {
        case ROW_SIGNIN:
        {
            std::string base = "https://not.ultranx.ru";
            for (const Source& source : config.sources)
                if (source.url.find("ultranx") != std::string::npos)
                {
                    base = source.url;
                    break;
                }

            signIn(base, [this](bool ok, const std::string& why, const std::string&)
                {
                    if (!ok)
                    {
                        notify("Sign-in failed", why.empty() ? "The site did not take it." : why);
                        return;
                    }
                    this->reload();
                    notify("Signed in", "The site took the sign-in. Downloads go through Relay NX until "
                                        "the session expires.");
                });
            return;
        }
        case ROW_COOKIE:
        {
            askText("Session cookie", "From the site's own cookies, after signing in", "",
                [this](std::string text)
                {
                    while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
                        text.pop_back();
                    while (!text.empty() && (text.front() == ' ' || text.front() == '\n'))
                        text.erase(text.begin());
                    if (text.empty())
                        return;
                    if (text.compare(0, 7, "Cookie:") == 0)
                        text = text.substr(7);
                    while (!text.empty() && text.front() == ' ')
                        text.erase(text.begin());

                    // It belongs to the site's sources, and to nothing else
                    Config& config = Config::get();
                    for (Source& source : config.sources)
                    {
                        if (source.url.find("ultranx") == std::string::npos)
                            continue;
                        for (auto header = source.headers.begin(); header != source.headers.end();)
                        {
                            if (header->compare(0, 7, "Cookie:") == 0)
                                header = source.headers.erase(header);
                            else
                                ++header;
                        }
                        source.headers.push_back("Cookie: " + text);
                    }
                    config.save();
                    this->reload();
                    notify("Cookie set", "The notUltraNX sources send it from now on.");
                });
            return;
        }
        case ROW_CONSOLE:
        {
            console::Identity who = console::identity();
            std::string text = "Serial number\n" + (who.serial.empty() ? "(not readable)" : who.serial);
            text += "\n\nDevice id\n" + (who.deviceId.empty() ? "(not readable)" : who.deviceId);
            text += "\n\nFirmware\n" + (who.firmware.empty() ? "(not readable)" : who.firmware);
            if (!who.model.empty())
                text += "\n\nModel\n" + who.model;
            notify("This console", text);
            return;
        }
        case ROW_PAIR:
        {
            askText("Pairing code", "The eight characters from your profile", "",
                [this, config](const std::string& code)
                {
                    std::string tidy;
                    for (char c : code)
                        if (c != ' ' && c != '-' && c != '/')
                            tidy += c;
                    if (tidy.empty())
                        return;

                    // The repo DBI is set up with, or the site's own address
                    std::string base = "https://dbi.ultranx.ru";
                    for (const Source& source : config.sources)
                        if (source.url.find("ultranx") != std::string::npos)
                        {
                            base = source.url;
                            break;
                        }
                    while (!base.empty() && base.back() == '/')
                        base.pop_back();

                    auto* dialog = working("Pairing…");
                    aurore::async([this, dialog, base, tidy]()
                        {
                        // The site answers an installer, not a browser: the
                        // request goes out as DBI first, then plainly
                        http::Response pair = http::get(base + "/pair/" + tidy, {}, 20, "Switch-DBI");
                        if (!pair.ok())
                            pair = http::get(base + "/pair/" + tidy, {}, 20);

                        // Whether it worked is a question for the adapter: a
                        // listing with packages in it means the session took
                        Source probe;
                        probe.name    = "probe";
                        probe.url     = base + "/";
                        probe.adapter = "html-links";
                        sources::Catalog catalog = sources::fetch(probe);
                        const bool listed        = !catalog.items.empty();

                        aurore::sync([this, dialog, base, pair, catalog, listed]()
                            {
                            dialog->close();

                            if (!listed)
                            {
                                std::string why = pair.error.empty() ? "The server answered " +
                                                                           std::to_string(pair.status) +
                                                                           " to the pairing request."
                                                                     : pair.error;
                                notify("Pairing failed", why +
                                                             "\n\nPair in DBI instead: its server browser, "
                                                             "notUltraNX, pair/, the code, then +. Relay NX "
                                                             "picks the session up from the card afterwards.");
                                return;
                            }

                            Config& config = Config::get();
                            bool known     = false;
                            for (const Source& source : config.sources)
                                known |= source.url.find(base) != std::string::npos;
                            if (!known)
                            {
                                Source source;
                                source.name    = "notUltraNX";
                                source.url     = base + "/";
                                source.adapter = "html-links";
                                config.sources.push_back(source);
                                config.save();
                            }
                            this->reload();
                            notify("Paired", "The server lists its files now: open the source above.");
                        }); });
                });
            return;
        }
        case ROW_IMPORT:
        {
            int added     = 0;
            bool changed  = false;
            bool ultranx  = false;
            for (const relay::dbi::Location& location : relay::dbi::locations())
                ultranx |= location.url.find("ultranx") != std::string::npos;
            for (const relay::dbi::Location& location : relay::dbi::locations())
            {
                // dbi.ultranx.ru answers DBI only: its landing page is not a
                // listing, and offering it as a source only clutters the list
                if (relay::http::host(location.url).find("dbi.ultranx") != std::string::npos)
                    continue;

                bool known = false;
                for (Source& source : config.sources)
                {
                    if (source.url == location.url)
                        known = true;
                    else if (source.name == location.name)
                    {
                        // The same server, re-paired: take its new address
                        source.url = location.url;
                        known      = true;
                        changed    = true;
                    }
                }
                if (known)
                    continue;
                Source source;
                source.name = location.name;
                source.url  = location.url;
                // DBI's ApacheHTTP is a directory listing, which the link
                // adapter reads; anything else is left to the auto adapter
                if (location.type == "ApacheHTTP")
                    source.adapter = "html-links";
                config.sources.push_back(source);
                added++;
            }
            // The repo's catalogue is a JSON API of its own: add it once the
            // site is known
            if (ultranx)
            {
                bool known = false;
                for (const Source& source : config.sources)
                    known |= source.url.find("api.ultranx") != std::string::npos;
                if (!known)
                {
                    Source catalogue;
                    catalogue.name    = "notUltraNX catalogue";
                    catalogue.url     = "https://api.ultranx.ru/games/";
                    catalogue.adapter = "ultranx";
                    config.sources.push_back(catalogue);
                    added++;
                }
            }

            if (added == 0 && changed)
            {
                config.save();
                this->reload();
                return;
            }
            if (added == 0)
            {
                notify("Nothing new", "DBI's servers are either already here or DBI has no locations yet.\n\n"
                                      "Pair a console in DBI once (its HTTP server browser), then reload this.");
                return;
            }
            config.save();
            this->reload();
            return;
        }
        case ROW_ADD:
            this->addSource();
            return;
        case ROW_DOWNLOADS:
            askText("Packages folder", "Where Relay NX keeps what it fetches",
                config.downloadDir, [this](const std::string& text)
                {
                    if (text.empty())
                        return;
                    Config::get().downloadDir = text;
                    Config::get().save();
                    paths::ensureDirs();
                    this->reload(); });
            return;
        case ROW_PASS:
            config.dbiPassPath = !config.dbiPassPath;
            config.save();
            this->reload();
            return;
        case ROW_DBI:
            askText("DBI", "The dbi.nro Relay NX hands installs to", config.dbiPath,
                [this](const std::string& text)
                {
                    if (text.empty())
                        return;
                    Config::get().dbiPath = text;
                    Config::get().save();
                    this->reload(); });
            return;
        default:
            return;
    }
}

void SourcesTab::addSource()
{
    askText("Add a source", "https://host/ or https://host/catalog.json", "",
        [this](std::string text)
        {
            if (text.empty())
                return;
            while (!text.empty() && text.back() == ' ')
                text.pop_back();
            if (text.find("://") == std::string::npos)
                text = "http://" + text;

            Config& config = Config::get();
            for (const Source& source : config.sources)
            {
                if (source.url == text)
                {
                    notify("Already there", text + " is one of the sources.");
                    return;
                }
            }

            Source source;
            source.url  = text;
            source.name = http::host(text);
            if (source.name.empty())
                source.name = text;
            config.sources.push_back(source);
            config.save();
            this->reload();
        });
}

void SourcesTab::openCatalog(size_t index)
{
    if (index >= Config::get().sources.size())
    {
        notify("Source gone", "That source is no longer in the list.");
        this->reload();
        return;
    }
    const Source source = Config::get().sources[index];
    pushScreen(catalogScreen(source), source.name);
}

namespace
{

namespace kit = cadran::kit;

/// Cadran has no magnifier: a ring and its handle
class SearchGlyph : public aurore::View
{
  public:
    SearchGlyph()
    {
        this->setWidth(aurore::dp(20));
        this->setHeight(aurore::dp(20));
        this->setShrink(0);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style, aurore::FrameContext* ctx) override
    {
        nvgBeginPath(vg);
        nvgCircle(vg, x + width * 0.42f, y + height * 0.42f, width * 0.3f);
        nvgMoveTo(vg, x + width * 0.64f, y + height * 0.64f);
        nvgLineTo(vg, x + width * 0.88f, y + height * 0.88f);
        nvgStrokeWidth(vg, aurore::dp(2));
        nvgLineCap(vg, NVG_ROUND);
        nvgStrokeColor(vg, this->a(ctx->theme["cadran/text2"]));
        nvgStroke(vg);
    }
};

/// A game and everything the catalogue holds for it: the game itself, its
/// update, its add-ons. A shelf shows games, not the files they come in
struct Game
{
    std::string id; ///< the game's own title id, "" when the source has none
    std::string name;
    std::vector<size_t> parts; ///< in the order they are installed
    bool picked = false;       ///< ticked, to be installed with the others
};

titles::Part partOf(const sources::Item& item)
{
    // The catalogue files every part under the game's id and says which part
    // it is in the title; a shop says it with the id in the file's name
    if (item.title.ends_with(" — update") || item.filename.find("] update.") != std::string::npos)
        return titles::Part::Update;
    if (item.title.find(" — DLC") != std::string::npos || item.filename.find("[DLC") != std::string::npos)
        return titles::Part::AddOn;
    const uint64_t id = titles::idInName(item.filename);
    return id == 0 ? titles::Part::Game : titles::partOf(id);
}

/// What the grid shows: the games of the page on screen.
class GameShelf : public aurore::RecyclingGridDataSource
{
  public:
    std::vector<Game> games;
    const std::vector<sources::Item>* items = nullptr;
    std::function<void(const Game&)> onOpen;

    size_t getItemCount() override { return this->games.size(); }

    aurore::RecyclingGridItem* cellForRow(aurore::RecyclingView* recycler, size_t index) override
    {
        auto* tile       = static_cast<CoverTile*>(recycler->dequeueReusableCell("relay/cover"));
        const Game& game = this->games[index];

        size_t updates = 0;
        size_t addOns  = 0;
        std::string art;
        uint64_t size = 0;
        for (size_t part : game.parts)
        {
            const sources::Item& item = (*this->items)[part];
            updates += partOf(item) == titles::Part::Update;
            addOns += partOf(item) == titles::Part::AddOn;
            if (partOf(item) == titles::Part::Game)
                size = item.size;
            if (art.empty())
                art = item.art;
        }

        std::string line = size > 0 ? files::human(size) : "";
        if (addOns > 0)
            line += (line.empty() ? "" : "  ·  ") + std::to_string(addOns) + " DLC";
        tile->art()->showTitle(game.id, game.name, art);
        tile->say(game.name, line.empty() && updates > 0 ? "Update" : line, Tone::None);
        tile->setPicked(game.picked);
        return tile;
    }

    void onItemSelected(aurore::View*, size_t index) override
    {
        if (this->onOpen && index < this->games.size())
            this->onOpen(this->games[index]);
    }
};

// The listing of one source.
//
// A catalogue of thousands of files is read once, whole, and gathered into
// games sorted A to Z — the service pages twenty at a time and ignores every
// sort parameter, so a page of its own has no order worth keeping. Once it is
// here, paging and searching are local and instant.
class CatalogView : public aurore::Box
{
  public:
    explicit CatalogView(Source source) : source_(std::move(source))
    {
        this->setAxis(aurore::Axis::COLUMN);
        this->setGrow(1);

        auto* toolbar = new aurore::Box(aurore::Axis::ROW);
        toolbar->setShrink(0);
        toolbar->setAlignItems(aurore::AlignItems::CENTER);
        toolbar->setPadding(aurore::dp(16), aurore::dp(28), aurore::dp(12), aurore::dp(28));
        toolbar->setGap(aurore::dp(12));

        toolbar->addView(this->makeSearchField());

        this->status = kit::label("", 16, "cadran/text2");
        this->status->setSingleLine(true);
        this->status->setGrow(1);
        this->status->setWidth(0);
        this->status->setMarginLeft(aurore::dp(8));
        toolbar->addView(this->status);

        this->installPill = new Pill("download", "", [this]() { this->askInstallPicked(); }, true);
        this->installPill->setVisibility(aurore::Visibility::GONE);
        toolbar->addView(this->installPill);
        this->signInPill = new Pill("user", "Sign in", [this]() { this->askSignIn(); }, true);
        this->signInPill->setVisibility(aurore::Visibility::GONE);
        toolbar->addView(this->signInPill);
        this->reloadPill = new Pill("refresh", "Reload", [this]() { this->fetch(true); });
        toolbar->addView(this->reloadPill);

        this->pager = new aurore::Box(aurore::Axis::ROW);
        this->pager->setAlignItems(aurore::AlignItems::CENTER);
        this->pager->setGap(aurore::dp(10));
        this->pager->setShrink(0);
        this->pager->addView(new Pill("chevron-left", "", [this]() { this->turn(-1); }));
        this->pageLabel = kit::label("", 16, "cadran/text2");
        this->pageLabel->setSingleLine(true);
        this->pager->addView(this->pageLabel);
        this->pager->addView(new Pill("chevron-right", "", [this]() { this->turn(1); }));
        this->pager->setVisibility(aurore::Visibility::GONE);
        toolbar->addView(this->pager);
        this->addView(toolbar);

        this->list = makeList(&this->source);
        this->addView(this->list);

        this->shelf         = new GameShelf();
        this->shelf->items  = &this->all;
        this->shelf->onOpen = [this](const Game& game) { this->open(game); };
        this->grid          = new CoverGrid(6);
        this->grid->registerCell("relay/cover", []() -> aurore::RecyclingGridItem* { return new CoverTile(); });
        this->grid->setDataSource(this->shelf, true);
        this->grid->setVisibility(aurore::Visibility::GONE);
        this->addView(this->grid);

        this->source.onSelect = [this](const Row& row)
        { this->choose(row); };

        // Ticking belongs to the games, so its hint shows only while the
        // focus is on one; what is done with the ticked ones is anywhere
        for (aurore::View* games : { static_cast<aurore::View*>(this->grid), static_cast<aurore::View*>(this->list) })
            games->registerAction("Select", aurore::BUTTON_X, [this](aurore::View*)
                {
                this->pickFocused();
                return true; });
        this->registerAction("Install selected", aurore::BUTTON_START, [this](aurore::View*)
            {
            this->askInstallPicked();
            return true; });
        this->registerAction("Clear", aurore::BUTTON_B, [this](aurore::View*)
            {
            // Nothing ticked: B is the way back, as everywhere
            if (this->picked == 0)
                return false;
            this->clearPicked();
            return true; });
        this->registerAction("Search", aurore::BUTTON_Y, [this](aurore::View*)
            {
            this->askSearch();
            return true; });
        this->registerAction("Previous page", aurore::BUTTON_LB, [this](aurore::View*)
            {
            this->turn(-1);
            return true; });
        this->registerAction("Next page", aurore::BUTTON_RB, [this](aurore::View*)
            {
            this->turn(1);
            return true; });

        this->showPicked();
        this->fetch(false);
    }

    ~CatalogView() override { *this->alive = false; }

  private:
    static constexpr int ROW_SEARCH  = -2;
    static constexpr int ROW_CLEAR   = -4;
    static constexpr int ROW_REFRESH = -6;
    static constexpr int ROW_SIGNIN  = -7;
    /// Whole rows of six
    static constexpr size_t PER_PAGE = 60;

    aurore::Box* makeSearchField()
    {
        auto* field = new aurore::Box(aurore::Axis::ROW);
        field->setAlignItems(aurore::AlignItems::CENTER);
        field->setWidth(aurore::dp(360));
        field->setHeight(aurore::dp(48));
        field->setShrink(0);
        field->setPadding(0, aurore::dp(20), 0, aurore::dp(18));
        field->setCornerRadius(aurore::dp(24));
        field->setHighlightCornerRadius(aurore::dp(24));
        field->setHideHighlightBackground(true);
        field->setFocusable(true);
        field->setThemeColor("backgroundColor", "cadran/surf2");

        auto* glyph = new SearchGlyph();
        glyph->setMarginRight(aurore::dp(12));
        field->addView(glyph);
        this->searchLabel = kit::label("Search", 17, "cadran/text2");
        this->searchLabel->setSingleLine(true);
        this->searchLabel->setGrow(1);
        this->searchLabel->setWidth(0);
        field->addView(this->searchLabel);

        field->registerClickAction([this](aurore::View*)
            {
            this->askSearch();
            return true; });
        field->addGestureRecognizer(new aurore::TapGestureRecognizer(field));
        return field;
    }

    /// The game the focus is on, as a position in `games`; -1 for none
    int focusedGame()
    {
        if (const Row* row = this->list->focusedRow())
            return row->payload;
        for (aurore::View* at = aurore::Application::getCurrentFocus(); at; at = at->hasParent() ? at->getParent() : nullptr)
            if (auto* tile = dynamic_cast<CoverTile*>(at))
            {
                const size_t place = this->page * PER_PAGE + tile->getIndex();
                return place < this->matched.size() ? static_cast<int>(this->matched[place]) : -1;
            }
        return -1;
    }

    void pickFocused()
    {
        const int at = this->focusedGame();
        if (at >= 0 && static_cast<size_t>(at) < this->games.size())
            this->pick(static_cast<size_t>(at));
    }

    void pick(size_t at)
    {
        Game& game            = this->games[at];
        const std::string ext = paths::extension(this->all[game.parts.front()].filename);
        if (ext != "nsp" && ext != "nsz" && ext != "xci" && ext != "xcz")
        {
            toast("Only games can be selected");
            return;
        }
        game.picked = !game.picked;
        this->keepPicked();
        this->showPicked();
    }

    void keepPicked()
    {
        std::set<std::string> ids;
        for (const Game& game : this->games)
            if (game.picked && !game.id.empty())
                ids.insert(game.id);
        picks::keep(this->source_.url, ids);
    }

    static std::string gameIdOf(const sources::Item& item)
    {
        const uint64_t id = item.titleId.empty() ? titles::idInName(item.filename)
                                                 : std::strtoull(item.titleId.c_str(), nullptr, 16);
        return id == 0 ? "" : titles::hexOf(titles::baseOf(id));
    }

    void clearPicked()
    {
        for (Game& game : this->games)
            game.picked = false;
        this->keepPicked();
        this->showPicked();
    }

    /// The ticks on screen, the button that acts on them, and the hints
    void showPicked()
    {
        size_t picked  = 0;
        this->pickedBytes = 0;
        for (const Game& game : this->games)
            if (game.picked)
            {
                picked++;
                for (size_t part : game.parts)
                    this->pickedBytes += this->all[part].size;
            }

        // In place: filling the shelf again would scroll it back to the top
        for (size_t i = 0; i < this->shelf->games.size(); i++)
        {
            Game& shown  = this->shelf->games[i];
            shown.picked = this->games[this->matched[this->page * PER_PAGE + i]].picked;
            if (auto* tile = static_cast<CoverTile*>(this->grid->getGridItemByIndex(i)))
                tile->setPicked(shown.picked);
        }
        if (this->list->getVisibility() == aurore::Visibility::VISIBLE && !this->matched.empty())
        {
            this->source.clear();
            this->fillRows(this->page * PER_PAGE, std::min((this->page + 1) * PER_PAGE, this->matched.size()));
            this->list->reloadData();
        }

        // The button goes away with the last tick: a focus on it goes back
        // to the games rather than staying on something no longer there
        const bool any = picked > 0;
        if (!any && holdsFocus(this->installPill))
            aurore::Application::giveFocus(this->grid->getVisibility() == aurore::Visibility::VISIBLE
                                               ? static_cast<aurore::View*>(this->grid)
                                               : this->list);
        this->installPill->setText("Install " + std::to_string(picked));
        this->installPill->setVisibility(any ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        this->reloadPill->setVisibility(any ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);
        this->setActionAvailable(aurore::BUTTON_START, any);
        this->setActionHidden(aurore::BUTTON_START, !any);
        this->updateActionHint(aurore::BUTTON_B, any ? "Clear" : "Back");
        this->picked = picked;
        this->sayStatus();
        aurore::Application::getGlobalHintsUpdateEvent()->fire();
    }

    void sayStatus()
    {
        const std::string found = count(this->matched.size(), "title", "titles");
        if (this->picked > 0)
            this->status->setText(std::to_string(this->picked) + " selected" +
                                  (this->pickedBytes > 0 ? "  ·  " + files::human(this->pickedBytes) : ""));
        else
            this->status->setText(this->search.empty() ? found + ", A to Z" : found + " for “" + this->search + "”");
    }

    /// How much of each ticked game to take, then all of it as one job
    void askInstallPicked()
    {
        if (job::current().active)
        {
            toast("Something is still installing. Your selection is kept for when it is done");
            return;
        }
        std::vector<sources::Item> everything;
        std::vector<sources::Item> updated;
        std::vector<sources::Item> bare;
        std::string first;
        for (const Game& game : this->games)
        {
            if (!game.picked)
                continue;
            if (first.empty())
                first = game.name;
            for (size_t part : game.parts)
            {
                const sources::Item& item = this->all[part];
                everything.push_back(item);
                if (partOf(item) != titles::Part::AddOn)
                    updated.push_back(item);
                if (partOf(item) == titles::Part::Game)
                    bare.push_back(item);
            }
        }
        if (everything.empty())
            return;

        const std::string name = this->picked == 1 ? first : std::to_string(this->picked) + " games";
        const auto weigh       = [](const std::vector<sources::Item>& parts)
        {
            uint64_t bytes = 0;
            for (const sources::Item& part : parts)
                bytes += part.size;
            return bytes;
        };
        const auto start = [this, alive = this->alive, name, weigh](const std::vector<sources::Item>& parts)
        {
            return [this, alive, name, parts, bytes = weigh(parts)]()
            {
                const uint64_t free = files::freeSpace(Config::get().downloadDir);
                if (free > 0 && bytes > free)
                {
                    notify("Not enough space", "That is " + files::human(bytes) + ", and the card has " +
                                                   files::human(free) + " free. Take a few off and try again.");
                    return;
                }

                // Each game keeps its tick until it is in, on the card as on
                // the screen: whatever goes wrong, the choosing is not lost
                installSet(name, parts, [this, alive, url = this->source_.url, parts](const std::vector<sources::Item>& left)
                    {
                    std::set<std::string> still;
                    for (const sources::Item& item : left)
                        still.insert(gameIdOf(item));
                    std::set<std::string> kept = picks::of(url);
                    for (const sources::Item& item : parts)
                        if (!still.contains(gameIdOf(item)))
                            kept.erase(gameIdOf(item));
                    picks::keep(url, kept);
                    if (!*alive)
                        return;
                    for (Game& game : this->games)
                        if (!game.id.empty())
                            game.picked = kept.contains(game.id);
                    this->showPicked(); });
            };
        };

        std::vector<::ui::Choice> choices;
        choices.push_back(::ui::Choice(everything.size() > bare.size() ? "Everything" : "Install", start(everything),
            "download", files::human(weigh(everything))));
        if (updated.size() < everything.size() && updated.size() > bare.size())
            choices.push_back(::ui::Choice("Games and updates", start(updated), "bolt", files::human(weigh(updated))));
        if (!bare.empty() && bare.size() < everything.size())
            choices.push_back(::ui::Choice("Just the games", start(bare), "gamepad", files::human(weigh(bare))));
        choices.push_back(::ui::Choice("Clear the selection", [this, alive = this->alive]()
            {
            if (*alive)
                this->clearPicked(); }, "trash", "", "More"));
        ::ui::pick_actions("Install " + name, choices, "One after the other, in one go");
    }

    /// The keyboard, or what was looked for before: a word typed once with a
    /// stick is a word nobody wants to type twice
    void askSearch()
    {
        const std::vector<std::string> terms = recentSearches();
        const auto type = [this]()
        {
            askText("Search", "A title, or part of one", this->search,
                [this](const std::string& text) { this->lookFor(text); });
        };
        if (terms.empty() && this->search.empty())
        {
            type();
            return;
        }

        std::vector<::ui::Choice> choices;
        choices.push_back(::ui::Choice("Type a title", type, "pencil"));
        if (!this->search.empty())
            choices.push_back(::ui::Choice("Show everything", [this]() { this->lookFor(""); }, "list"));
        for (const std::string& term : terms)
            choices.push_back(::ui::Choice(term, [this, term]() { this->lookFor(term); }, "history", "", "Looked for before"));
        ::ui::pick_actions("Search", choices);
    }

    void lookFor(const std::string& text)
    {
        this->search = text;
        rememberSearch(text);
        this->searchLabel->setText(text.empty() ? "Search" : text);
        this->searchLabel->setThemeColor("textColor", text.empty() ? "cadran/text2" : "cadran/text");
        this->page = 0;
        this->filter();
    }

    void askSignIn()
    {
        signIn(this->source_.url, [this, alive = this->alive](bool ok, const std::string& why, const std::string&)
            {
            if (!*alive)
                return;
            if (!ok)
            {
                notify("Sign-in failed", why.empty() ? "The site did not take it." : why);
                return;
            }
            this->signedIn = true;
            for (const Source& source : Config::get().sources)
                if (source.url == this->source_.url)
                    this->source_ = source;
            toast("Signed in");
            this->fetch(this->all.empty()); });
    }

    size_t pages() const { return std::max<size_t>(1, (this->matched.size() + PER_PAGE - 1) / PER_PAGE); }

    void turn(int by)
    {
        const int wanted = static_cast<int>(this->page) + by;
        if (wanted < 0 || wanted >= static_cast<int>(this->pages()))
            return;
        this->page = static_cast<size_t>(wanted);
        this->rebuild();
    }

    void fetch(bool refresh)
    {
        const Source source = this->source_;
        this->status->setText("Reading " + source.name + "…");

        // Only a catalogue is read whole: a game page, a folder listing or a
        // catalog.json answers in one request
        const std::string where = lowerCase(source.url);
        const bool whole = lowerCase(source.adapter) == "ultranx" || where.find("api.ultranx") != std::string::npos ||
                           (where.size() > 6 && where.substr(where.size() - 6) == "/games");

        aurore::async([this, alive = this->alive, source, refresh, whole]()
            {
            sources::Catalog catalog = whole
                ? sources::catalogue(source, refresh,
                      [this, alive](int, size_t found)
                      {
                          aurore::sync([this, alive, found]()
                              {
                              if (*alive)
                                  this->status->setText("Reading… " + count(found, "file", "files") + " so far"); });
                      })
                : sources::fetch(source);

            aurore::sync([this, alive, catalog = std::move(catalog)]() mutable
                {
                if (!*alive)
                    return; // the screen was left while the catalogue was read
                this->all   = std::move(catalog.items);
                this->error = catalog.error;
                this->page  = 0;
                this->gather();
                this->filter(); }); });
    }

    /// The files into games, each with its parts in installing order
    void gather()
    {
        this->games.clear();
        std::map<std::string, size_t> known;
        for (size_t i = 0; i < this->all.size(); i++)
        {
            const sources::Item& item = this->all[i];
            const std::string id      = gameIdOf(item);

            size_t at = this->games.size();
            if (const auto found = id.empty() ? known.end() : known.find(id); found != known.end())
                at = found->second;
            else
            {
                this->games.push_back({ id, recent::nameOfFile(item.title), {} });
                if (!id.empty())
                    known[id] = at;
            }
            Game& game = this->games[at];
            if (partOf(item) == titles::Part::Game)
                game.name = item.titleId.empty() ? recent::nameOfFile(item.title) : item.title;
            game.parts.push_back(i);
        }
        const std::set<std::string> kept = picks::of(this->source_.url);
        for (Game& game : this->games)
        {
            std::stable_sort(game.parts.begin(), game.parts.end(), [this](size_t left, size_t right)
                { return partOf(this->all[left]) < partOf(this->all[right]); });
            game.picked = kept.contains(game.id);
        }
    }

    void filter()
    {
        this->matched.clear();
        const std::string term = lowerCase(this->search);
        for (size_t i = 0; i < this->games.size(); i++)
            if (term.empty() || lowerCase(this->games[i].name).find(term) != std::string::npos)
                this->matched.push_back(i);
        this->rebuild();
    }

    void rebuild()
    {
        this->page         = std::min(this->page, this->pages() - 1);
        const size_t begin = this->page * PER_PAGE;
        const size_t end   = std::min(begin + PER_PAGE, this->matched.size());

        this->pageLabel->setText(std::to_string(this->page + 1) + " of " + std::to_string(this->pages()));
        this->pager->setVisibility(this->pages() > 1 ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);

        const bool account = this->source_.url.find("ultranx") != std::string::npos &&
                             this->source_.headers.empty() && !this->signedIn;
        this->signInPill->setVisibility(account ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);

        this->shelf->games.clear();
        bool pictures = false;
        for (size_t i = begin; i < end; i++)
        {
            const Game& game = this->games[this->matched[i]];
            pictures |= !this->all[game.parts.front()].art.empty() || !covers::artFor(game.id).empty();
            this->shelf->games.push_back(game);
        }

        // Where the focus was goes away with the view that is put away
        const bool wasInside = holdsFocus(this->grid) || holdsFocus(this->list);
        this->source.clear();
        if (pictures)
            this->grid->reloadData();
        else
            this->fillRows(begin, end);
        this->grid->setVisibility(pictures ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        this->list->setVisibility(pictures ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);
        this->list->reloadData();
        if (wasInside || !this->opened)
            aurore::Application::giveFocus(pictures ? static_cast<aurore::View*>(this->grid) : this->list);
        this->opened = this->opened || !this->all.empty();
        this->showPicked();
    }

    static bool holdsFocus(aurore::View* view)
    {
        for (aurore::View* at = aurore::Application::getCurrentFocus(); at; at = at->hasParent() ? at->getParent() : nullptr)
            if (at == view)
                return true;
        return false;
    }

    void addAction(int section, const std::string& title, const std::string& detail, const std::string& glyph, int payload)
    {
        Row row;
        row.title   = title;
        row.detail  = detail;
        row.glyph   = glyph;
        row.payload = payload;
        row.opens   = true;
        this->source.add(section, row);
    }

    void fillRows(size_t begin, size_t end)
    {
        const int section = this->source.addSection("");
        if (this->matched.empty())
        {
            const bool refused = this->error.find("401") != std::string::npos || this->error.find("403") != std::string::npos;
            const bool dbiOnly = http::host(this->source_.url).find("dbi.ultranx") != std::string::npos;

            const std::string clock = console::clockProblem();
            Row note;
            note.note = true;
            if (!this->error.empty() && !clock.empty())
            {
                note.glyph  = "timer";
                note.title  = "The console's clock is wrong";
                note.detail = clock;
            }
            else if (!this->search.empty())
            {
                note.glyph  = "info";
                note.title  = "Nothing called “" + this->search + "”";
                note.detail = "Try fewer letters, or another spelling.";
            }
            else if (refused && dbiOnly)
            {
                note.glyph  = "lock";
                note.title  = "This catalogue only opens in DBI";
                note.detail = "The notUltraNX catalogue in Sources lists the same games and opens here.";
            }
            else if (refused)
            {
                const std::string problem = console::deviceHeaderProblem(this->source_.url);
                note.glyph  = "lock";
                note.title  = "This catalogue wants you signed in";
                note.detail = problem.empty() ? "Use the account you have on the site." : "It could not tell which console this is: " + problem + ".";
            }
            else
            {
                note.glyph  = "alert";
                note.title  = this->error.empty() ? "This catalogue is empty" : "This catalogue could not be read";
                note.detail = this->error.empty() ? "The server answered, but listed nothing to install." : this->error;
            }
            this->source.add(section, note);

            const int next = this->source.addSection("What you can do");
            if (!this->search.empty())
            {
                this->addAction(next, "Search again", "", "pencil", ROW_SEARCH);
                this->addAction(next, "Show everything", count(this->games.size(), "title", "titles"), "list", ROW_CLEAR);
                return;
            }
            if (refused && !dbiOnly)
                this->addAction(next, "Sign in", "Listings and downloads belong to your account", "user", ROW_SIGNIN);
            this->addAction(next, "Try again", "Ask the server once more", "refresh", ROW_REFRESH);
            return;
        }

        for (size_t i = begin; i < end; i++)
        {
            const Game& game = this->games[this->matched[i]];
            uint64_t size    = 0;
            for (size_t part : game.parts)
                size += this->all[part].size;

            Row row;
            row.title   = game.name;
            row.detail  = game.parts.size() > 1 ? count(game.parts.size(), "file", "files")
                                                : this->all[game.parts.front()].filename;
            row.badge   = size > 0 ? files::human(size) : this->all[game.parts.front()].version;
            if (game.picked)
            {
                row.badge = "Selected";
                row.tone  = Tone::Ok;
            }
            row.thumb   = game.id;
            row.glyph   = "file";
            row.payload = static_cast<int>(this->matched[i]);
            row.opens   = true;
            this->source.add(section, row);
        }
    }

    void choose(const Row& row)
    {
        switch (row.payload)
        {
            case ROW_SEARCH:
                this->askSearch();
                return;
            case ROW_CLEAR:
                this->lookFor("");
                return;
            case ROW_REFRESH:
                this->fetch(true);
                return;
            case ROW_SIGNIN:
                this->askSignIn();
                return;
            default:
                if (row.payload >= 0 && static_cast<size_t>(row.payload) < this->games.size())
                    this->open(this->games[static_cast<size_t>(row.payload)]);
        }
    }

    /// Everything that can be done with a game, in one sheet: what most
    /// people want first, the parts on their own under it
    void open(const Game& game)
    {
        std::vector<sources::Item> parts;
        uint64_t size  = 0;
        size_t addOns  = 0;
        size_t updates = 0;
        for (size_t part : game.parts)
        {
            parts.push_back(this->all[part]);
            size += parts.back().size;
            updates += partOf(parts.back()) == titles::Part::Update;
            addOns += partOf(parts.back()) == titles::Part::AddOn;
        }
        const sources::Item first = parts.front();
        const auto sizeOf = [](uint64_t bytes) { return bytes > 0 ? files::human(bytes) : std::string(); };
        const auto fetchOne = [](const sources::Item& item)
        { return [item]() { download(item.url, item.filename, item.size); }; };

        std::vector<::ui::Choice> choices;
        if (parts.size() > 1)
        {
            choices.push_back(::ui::Choice("Install everything",
                [parts, name = game.name]() { installSet(name, parts); }, "download", sizeOf(size)));
            choices.push_back(::ui::Choice(partOf(first) == titles::Part::Game ? "Just the game" : first.title,
                fetchOne(first), "gamepad", sizeOf(first.size)));
            size_t number = 0;
            for (size_t i = 1; i < parts.size() && i < 24; i++)
            {
                const bool update = partOf(parts[i]) == titles::Part::Update;
                std::string name  = update ? "Just the update" : addOnName(parts[i].filename);
                if (name.empty())
                    name = "Add-on " + std::to_string(number + 1);
                number += !update;
                choices.push_back(::ui::Choice(name, fetchOne(parts[i]), update ? "bolt" : "plus",
                    sizeOf(parts[i].size), update ? "" : "Add-ons"));
            }
        }
        else
            choices.push_back(::ui::Choice("Install", fetchOne(first), "download", sizeOf(first.size)));

        choices.push_back(::ui::Choice("Look inside", [first]() { inspectRemote(first.url); }, "eye", "", "More"));
        if (const size_t at = static_cast<size_t>(std::find_if(this->games.begin(), this->games.end(),
                [&game](const Game& one) { return one.parts == game.parts; }) - this->games.begin());
            at < this->games.size())
            choices.push_back(::ui::Choice(this->games[at].picked ? "Take off the selection" : "Select, to install with others",
                [this, alive = this->alive, at]()
                {
                if (*alive)
                    this->pick(at); }, "check", "", "More"));
        const bool kept = backlog::contains(first.url);
        choices.push_back(::ui::Choice(kept ? "Take off the later list" : "Keep for later", [first, kept]()
            {
            if (kept)
                backlog::remove(first.url);
            else
                backlog::add({ first.title, first.url, first.filename, first.size });
            toast(kept ? "Taken off the later list" : "Kept. It is waiting on the Install tab"); },
            kept ? "trash" : "tag", "", "More"));

        std::string about = updates > 0 ? "Comes with an update" : "";
        if (addOns > 0)
            about += (about.empty() ? "Comes with " : " and ") + count(addOns, "add-on", "add-ons");
        ::ui::pick_actions(game.name, choices, about);
    }

    /// "Cuphead [DLC The Delicious Last Course][0100…].nsz" is what is
    /// between the brackets, after DLC
    static std::string addOnName(const std::string& file)
    {
        const size_t open  = file.find("[DLC ");
        const size_t close = open == std::string::npos ? open : file.find(']', open);
        return close == std::string::npos ? std::string() : file.substr(open + 5, close - open - 5);
    }

    Source source_;
    ListSource source;
    RowList* list              = nullptr;
    CoverGrid* grid            = nullptr;
    GameShelf* shelf           = nullptr;
    aurore::Label* status      = nullptr;
    aurore::Label* searchLabel = nullptr;
    aurore::Label* pageLabel   = nullptr;
    aurore::Box* pager         = nullptr;
    Pill* signInPill           = nullptr;
    Pill* installPill          = nullptr;
    Pill* reloadPill           = nullptr;
    size_t picked              = 0;
    uint64_t pickedBytes       = 0;
    std::vector<sources::Item> all;
    std::vector<Game> games;
    std::vector<size_t> matched;
    std::string search;
    std::string error;
    size_t page   = 0;
    bool signedIn = false;
    bool opened   = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

} // namespace

aurore::View* catalogScreen(const Source& source)
{
    return new CatalogView(source);
}

} // namespace relay::ui
