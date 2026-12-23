// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — sources: the servers the app lists packages from

#include "ui/tab/sources_tab.hpp"

#include "core/backlog.hpp"
#include "core/config.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/install.hpp"
#include "core/console.hpp"
#include "core/package.hpp"
#include "core/covers.hpp"
#include "core/sources.hpp"

#include <aurore/cadran/ui/ui.hpp>

namespace relay::ui
{

namespace
{

constexpr int ROW_SOURCE      = 1;
constexpr int ROW_ADD         = 2;
constexpr int ROW_DOWNLOADS   = 3;
constexpr int ROW_DBI         = 4;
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

std::string adapterLabel(const std::string& adapter)
{
    if (adapter == "index-json")
        return "catalog.json";
    if (adapter == "html-links" || adapter == "dir-index" || adapter == "html")
        return "link list";
    if (adapter == "ultranx")
        return "catalogue";
    if (adapter == "game page")
        return "game page";
    return "auto";
}

} // namespace

SourcesTab::SourcesTab()
{
    this->addView(pageHeader("Sources", "Where the catalogues are read from"));

    this->status = new aurore::Label();
    this->status->setFontSize(20);
    this->status->setMarginLeft(24);
    this->status->setMarginTop(12);
    this->status->setMarginBottom(8);
    this->addView(this->status);

    this->empty = emptyState("server", "No sources yet",
        "A source is a server that lists what it has. Add its address, or bring over the ones DBI "
        "on this card is already set up with — both are further down this page.");
    this->addView(this->empty);

    this->list = makeList(&this->source);
    this->addView(this->list);

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->reload();
}

void SourcesTab::reload()
{
    Config& config = Config::get();
    this->source.clear();

    int sources = this->source.addSection("Sources");
    for (size_t i = 0; i < config.sources.size(); i++)
    {
        const Source& source = config.sources[i];
        Row row;
        row.title   = source.name;
        row.detail  = source.url;
        row.badge   = adapterLabel(source.adapter);
        row.payload = ROW_SOURCE * 1000 + static_cast<int>(i);
        row.opens   = true;
        this->source.add(sources, row);
    }

    Row pair;
    pair.title   = "Pair this console…";
    pair.detail  = "The eight characters from your notUltraNX profile";
    pair.payload = ROW_PAIR;
    pair.opens   = true;
    this->source.add(sources, pair);

    Row import;
    import.title   = "Reload DBI's servers";
    import.detail  = "The servers in /switch/DBI/dbi.locations";
    import.payload = ROW_IMPORT;
    import.opens   = true;
    this->source.add(sources, import);

    Row add;
    add.title   = "Add a source URL…";
    add.detail  = "A server of your own, or any site with a listing";
    add.payload = ROW_ADD;
    add.opens   = true;
    this->source.add(sources, add);

    int places = this->source.addSection("Places");

    Row signin;
    signin.title   = "Sign in…";
    signin.detail  = "NotUltraNX username and password";
    signin.badge   = [&config]()
    {
        for (const Source& source : config.sources)
            for (const std::string& header : source.headers)
                if (header.compare(0, 7, "Cookie:") == 0)
                    return std::string("signed in");
        return std::string("not signed in");
    }();
    signin.payload = ROW_SIGNIN;
    signin.opens   = true;
    this->source.add(places, signin);

    Row cookie;
    cookie.title   = "Session cookie…";
    cookie.detail  = "Paste a session by hand, instead of signing in";
    cookie.badge   = [&config]()
    {
        for (const Source& source : config.sources)
            for (const std::string& header : source.headers)
                if (header.compare(0, 7, "Cookie:") == 0)
                    return std::string("set");
        return std::string("none");
    }();
    cookie.payload = ROW_COOKIE;
    cookie.opens   = true;
    this->source.add(places, cookie);

    Row consoleRow;
    consoleRow.title   = "This console…";
    consoleRow.detail  = "Serial number and device id, for a pairing done by hand";
    consoleRow.payload = ROW_CONSOLE;
    consoleRow.opens   = true;
    this->source.add(places, consoleRow);
    Row downloads;
    downloads.title   = "Packages folder";
    downloads.detail  = paths::display(config.downloadDir);
    downloads.payload = ROW_DOWNLOADS;
    downloads.opens   = true;
    this->source.add(places, downloads);

    const std::string found = relay::dbi::find();
    Row dbi;
    dbi.title   = "Installer";
    dbi.detail  = found.empty() ? "put dbi.nro in /switch/" : paths::display(found);
    dbi.badge   = found.empty() ? "missing" : "found";
    dbi.payload = ROW_DBI;
    dbi.opens   = true;
    this->source.add(places, dbi);

    Row pass;
    pass.title   = "Start DBI with the package";
    pass.detail  = "For a build of DBI that takes the file as its argument";
    pass.badge   = config.dbiPassPath ? "on" : "off";
    pass.payload = 6;
    pass.opens   = true;
    this->source.add(places, pass);

    this->status->setText("Relay NX   ·   " + count(config.sources.size(), "source", "sources"));
    if (this->empty)
        this->empty->setVisibility(config.sources.empty() ? aurore::Visibility::VISIBLE
                                                          : aurore::Visibility::GONE);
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
        case 6:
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

// A cover in the catalogue grid: the game's box, and its name under it.
class CoverCell : public aurore::RecyclingGridItem
{
  public:
    CoverCell()
    {
        this->setAxis(aurore::Axis::COLUMN);
        this->setAlignItems(aurore::AlignItems::STRETCH);

        this->picture = new aurore::Image();
        this->picture->setScalingType(aurore::ImageScalingType::FILL);
        this->picture->setCornerRadius(aurore::dp(8));
        this->picture->setGrow(1);
        this->addView(this->picture);

        this->caption = new aurore::Label();
        this->caption->setFontSize(16);
        this->caption->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
        this->caption->setMarginTop(aurore::dp(6));
        this->addView(this->caption);

        // As on the console: the focused cover lifts and wears a ring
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
            aurore::dp(10));
        nvgStrokeWidth(vg, aurore::dp(3));
        nvgStrokeColor(vg, ctx->theme.getColor("aurore/accent"));
        nvgStroke(vg);
    }

    void show(size_t index, const std::string& titleId, const std::string& title, const std::string& art)
    {
        this->index   = index;
        this->titleId = titleId;
        this->caption->setText(title);

        // A source with no pictures of its own borrows the ones another
        // catalogue has for the same title
        const std::string url = art.empty() ? relay::covers::artFor(titleId) : art;

        std::vector<unsigned char> pixels;
        if (relay::covers::ready(titleId) && relay::covers::read(titleId, pixels))
        {
            this->picture->setImageFromRGBA(pixels.data(), relay::covers::SIZE, relay::covers::SIZE);
            this->shown = true;
            return;
        }

        this->picture->clear();
        if (url.empty())
            return;

        // Fetched and decoded off the frame; shown only if this cell is still
        // the one showing that title when it comes back
        auto alive = this->alive;
        aurore::async([this, alive, titleId, url]()
            {
            std::vector<unsigned char> fetched;
            const bool ok = relay::covers::load(titleId, url, fetched);
            aurore::sync([this, alive, titleId, ok, fetched = std::move(fetched)]()
                {
                if (!*alive || !ok || this->titleId != titleId)
                    return;
                this->picture->setImageFromRGBA(fetched.data(), relay::covers::SIZE, relay::covers::SIZE);
                this->shown = true;
                });
            });
    }

    void frame(aurore::FrameContext* ctx) override
    {
        aurore::RecyclingGridItem::frame(ctx);

        // A cover fetched while this cell was already on screen: picked up
        // here rather than waiting for the cell to be recycled
        if (!this->titleId.empty() && !this->shown && (++this->ticks % 20) == 0 &&
            relay::covers::ready(this->titleId))
        {
            std::vector<unsigned char> pixels;
            if (relay::covers::read(this->titleId, pixels))
            {
                this->picture->setImageFromRGBA(pixels.data(), relay::covers::SIZE, relay::covers::SIZE);
                this->shown = true;
            }
        }
    }

    /// Which of the page's items this is: what Y on it acts on
    size_t getIndex() const { return this->index; }

    void prepareForReuse() override
    {
        this->shown = false;
        this->index = 0;
        this->titleId.clear();
        this->picture->clear();
        this->caption->setText("");
    }

  private:
    aurore::Image* picture = nullptr;
    aurore::Label* caption = nullptr;
    std::string titleId;
    size_t index = 0;
    bool shown  = false;
    int ticks   = 0;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

/// What the grid shows: the page of the catalogue on screen, four covers wide.
class CoverSource : public aurore::RecyclingGridDataSource
{
  public:
    std::vector<sources::Item>* items = nullptr;
    std::vector<size_t> indices;
    std::function<void(size_t)> onOpen;

    size_t getItemCount() override { return this->indices.size(); }

    aurore::RecyclingGridItem* cellForRow(aurore::RecyclingView* recycler, size_t index) override
    {
        auto* cell = dynamic_cast<CoverCell*>(recycler->dequeueReusableCell("relay/cover"));
        if (!cell || !this->items || index >= this->indices.size())
            return cell;

        const sources::Item& item = (*this->items)[this->indices[index]];
        cell->show(this->indices[index], item.titleId.empty() ? item.filename : item.titleId, item.title, item.art);
        return cell;
    }

    void onItemSelected(aurore::View*, size_t index) override
    {
        if (this->onOpen && index < this->indices.size())
            this->onOpen(this->indices[index]);
    }
};

// The listing of one source: rows of packages, each one a download.
//
// A catalogue of thousands of titles is read once, whole, and sorted A-Z —
// the service pages twenty at a time and ignores every sort parameter, so a
// page of its own has no order worth keeping. Once it's here, paging and
// searching are local and instant, and the answer to "is there a C after the
// Bs?" is the same on every page.
class CatalogView : public aurore::Box
{
  public:
    explicit CatalogView(Source source) : source_(std::move(source))
    {
        this->setAxis(aurore::Axis::COLUMN);
        this->setGrow(1);

        // Pages twice over: above the rows and under them
        this->pagerBottom = this->makePager();
        this->searchField = this->makeSearchField();

        this->status = new aurore::Label();
        this->status->setFontSize(20);
        this->status->setMarginLeft(24);
        this->status->setMarginTop(12);
        this->status->setMarginBottom(8);
        this->addView(this->status);

        // Search and pages share a row under the header: the field on the
        // left, the pages on the right
        auto* toolbar = new aurore::Box(aurore::Axis::ROW);
        toolbar->setGrow(0);
        toolbar->setAlignItems(aurore::AlignItems::CENTER);
        toolbar->setJustifyContent(aurore::JustifyContent::SPACE_BETWEEN);
        toolbar->setPaddingLeft(aurore::dp(24));
        toolbar->setPaddingRight(aurore::dp(24));
        toolbar->setMarginTop(aurore::dp(4));
        toolbar->setMarginBottom(aurore::dp(10));

        this->searchField->setMarginTop(0);
        this->searchField->setMarginBottom(0);
        this->searchField->setAlignSelf(aurore::AlignSelf::AUTO);
        toolbar->addView(this->searchField);

        this->pagerBottom->setMarginTop(0);
        this->pagerBottom->setMarginBottom(0);
        this->pagerBottom->setAlignSelf(aurore::AlignSelf::AUTO);

        // The pages and the reload, together on the right
        auto* right = new aurore::Box(aurore::Axis::ROW);
        right->setGrow(0);
        right->setAlignItems(aurore::AlignItems::CENTER);
        right->setJustifyContent(aurore::JustifyContent::CENTER);
        right->addView(this->makeReloadButton());
        right->addView(this->pagerBottom);
        toolbar->addView(right);

        this->addView(toolbar);

        this->list = makeList(&this->source);
        this->addView(this->list);

        // The same page as covers, four wide, when the source brings pictures
        this->coverData        = new CoverSource();
        this->coverData->items = &this->all;
        this->coverData->onOpen = [this](size_t index)
        {
            Row row;
            row.payload = static_cast<int>(index);
            this->choose(row);
        };

        this->grid = new SnappingGrid();
        this->grid->setSpanCount(4);
        this->grid->setItemSpace(aurore::dp(16));
        this->grid->setPadding(aurore::dp(20));
        this->grid->registerCell("relay/cover", []() -> aurore::RecyclingGridItem* { return new CoverCell(); });
        this->grid->setDataSource(this->coverData, false);
        // The end of the page, told by the grid itself: the bottom pager is
        // for the moment the last row comes into view
        this->grid->onEndReached([this]() { this->atEnd = true; });
        this->grid->setVisibility(aurore::Visibility::GONE);
        this->grid->setGrow(1);
        this->addView(this->grid);

        this->source.onSelect = [this](const Row& row)
        { this->choose(row); };

        // Registered once: an action added on every rebuild would be a second
        // "Options" in the foot for every page turned
        this->registerAction("Options", aurore::BUTTON_Y, [this](aurore::View*)
            {
            this->optionsOnFocused();
            return true; });

        this->fetch(false);
    }

    ~CatalogView() override { *this->alive = false; }

    /// A small pill that reads the catalogue again, from the site
    aurore::Box* makeReloadButton()
    {
        auto* bar = new aurore::Box(aurore::Axis::ROW);
        bar->setGrow(0);
        bar->setAlignItems(aurore::AlignItems::CENTER);
        bar->setJustifyContent(aurore::JustifyContent::CENTER);
        bar->setMarginRight(aurore::dp(12));
        bar->setPadding(aurore::dp(6), aurore::dp(16), aurore::dp(6), aurore::dp(16));
        bar->setCornerRadius(aurore::dp(24));
        bar->setFocusable(true);
        bar->setHeight(aurore::dp(58));

        NVGcolor surface = aurore::Application::getTheme().getColor("aurore/highlight/background");
        surface.a        = 0.72f;
        bar->setBackgroundColor(surface);

        NVGcolor rim = aurore::Application::getTheme().getColor("aurore/text");
        rim.a        = 0.35f;
        bar->setBorderColor(rim);

        auto* label = new aurore::Label();
        label->setText("Reload");
        label->setFontSize(aurore::dp(19));
        label->setWidth(aurore::dp(66));
        label->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
        NVGcolor writing = aurore::Application::getTheme().getColor("aurore/text");
        writing.a        = 0.85f;
        label->setTextColor(writing);
        bar->addView(label);

        bar->registerClickAction([this](aurore::View*)
            {
            this->fetch(true);
            return true;
            });

        return bar;
    }

    /// L and R turn the pages, the way a list with pages should
    void registerPageKeys(int pages, int current)
    {
        if (this->pageKeysDone)
            return;
        this->pageKeysDone = true;

        this->registerAction("Previous page", aurore::BUTTON_LB, [this](aurore::View*)
            {
            if (this->offset >= ROWS_PER_PAGE)
            {
                this->offset -= ROWS_PER_PAGE;
                this->rebuild();
            }
            return true;
            });

        this->registerAction("Next page", aurore::BUTTON_RB, [this](aurore::View*)
            {
            const size_t pages = (this->matched.size() + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
            if ((this->offset / ROWS_PER_PAGE) + 1 < static_cast<int>(pages))
            {
                this->offset += ROWS_PER_PAGE;
                this->rebuild();
            }
            return true;
            });
        (void)pages;
        (void)current;
    }

    /// The search, in the furniture rather than in the list: a pill holding
    /// what is being looked for, and the keyboard behind it
    aurore::Box* makeSearchField()
    {
        auto* bar = new aurore::Box(aurore::Axis::ROW);
        bar->setGrow(0);
        bar->setAlignItems(aurore::AlignItems::CENTER);
        bar->setJustifyContent(aurore::JustifyContent::CENTER);
        bar->setMarginRight(aurore::dp(8));
        bar->setPadding(aurore::dp(6), aurore::dp(12), aurore::dp(6), aurore::dp(12));
        bar->setCornerRadius(aurore::dp(24));
        bar->setFocusable(true);

        NVGcolor surface = aurore::Application::getTheme().getColor("aurore/highlight/background");
        surface.a        = 0.72f;
        bar->setBackgroundColor(surface);

        NVGcolor rim = aurore::Application::getTheme().getColor("aurore/text");
        rim.a        = 0.35f;
        bar->setBorderColor(rim);

        // The field inside: what it is for, or what it holds
        auto* field = new aurore::Box(aurore::Axis::ROW);
        field->setWidth(aurore::dp(420));
        field->setHeight(aurore::dp(40));
        field->setCornerRadius(aurore::dp(16));
        field->setAlignItems(aurore::AlignItems::CENTER);
        field->setPaddingLeft(aurore::dp(18));

        NVGcolor well = aurore::Application::getTheme().getColor("aurore/text");
        well.a        = 0.10f;
        field->setBackgroundColor(well);

        this->searchLabel = new aurore::Label();
        this->searchLabel->setFontSize(aurore::dp(19));
        NVGcolor writing = aurore::Application::getTheme().getColor("aurore/text");
        writing.a        = 0.75f;
        this->searchLabel->setTextColor(writing);
        this->searchLabel->setText("Search…");
        field->addView(this->searchLabel);

        bar->addView(field);

        bar->registerClickAction([this](aurore::View*)
            {
            askText("Search", "Find a title by name. Empty shows everything.", this->search,
                [this](const std::string& text)
                {
                    this->search = text;
                    rememberSearch(text);
                    if (this->searchLabel)
                        this->searchLabel->setText(text.empty() ? "Search…" : text);
                    this->offset = 0;
                    this->filter();
                });
            return true;
            });

        return bar;
    }

    /// The pill a page row sits in: a rounded surface with the buttons on it
    aurore::Box* makePager()
    {
        auto* bar = new aurore::Box(aurore::Axis::ROW);
        bar->setGrow(0);
        bar->setAlignItems(aurore::AlignItems::CENTER);
        bar->setJustifyContent(aurore::JustifyContent::CENTER);
        // As wide as its buttons, not as wide as the screen
        bar->setMarginLeft(aurore::dp(8));
        // Wide around the buttons, but not tall: the covers need the height
        bar->setPadding(aurore::dp(14), aurore::dp(30), aurore::dp(14), aurore::dp(30));

        // The pill is a shape in its own right: a filled surface with an edge,
        // the buttons sitting inside it
        NVGcolor surface = aurore::Application::getTheme().getColor("aurore/highlight/background");
        surface.a        = 0.72f;
        bar->setBackgroundColor(surface);
        bar->setCornerRadius(aurore::dp(24));

        NVGcolor rim = aurore::Application::getTheme().getColor("aurore/text");
        rim.a        = 0.35f;
        bar->setBorderColor(rim);
        return bar;
    }

    /// ‹ 1 2 3 … › — a window of pages around the one in hand, the arrows
    /// greyed at the ends, each page a small rounded square inside the pill
    void buildPager(aurore::Box* bar, int pages, int current)
    {
        if (!bar)
            return;

        bar->clearViews();
        if (pages <= 1)
        {
            bar->setVisibility(aurore::Visibility::GONE);
            return;
        }
        bar->setVisibility(aurore::Visibility::VISIBLE); // frame() hides the wrong one

        const NVGcolor ink     = aurore::Application::getTheme().getColor("aurore/text");
        const NVGcolor surface = aurore::Application::getTheme().getColor("aurore/highlight/background");

        auto addButton = [this, bar, ink, surface](const std::string& label, int page, bool enabled, bool active)
        {
            // A rounded square of its own inside the pill: a plain box with a
            // label centred on it, so the shape and the colour are ours and
            // not a theme's button
            auto* square = new aurore::Box(aurore::Axis::COLUMN);
            // Square squares: the arrows and the numbers are the same size
            const float side = aurore::dp(42);
            square->setWidth(side);
            square->setHeight(side);
            square->setMarginLeft(aurore::dp(3));
            square->setMarginRight(aurore::dp(3));
            square->setCornerRadius(aurore::dp(10));
            square->setAlignItems(aurore::AlignItems::CENTER);
            square->setJustifyContent(aurore::JustifyContent::CENTER);
            square->setFocusable(enabled);

            // Tiles that read as tiles: a filled surface and an edge, rather
            // than a shade of the background they sit on
            NVGcolor slab = active ? aurore::Application::getTheme().getColor("aurore/accent")
                                   : aurore::Application::getTheme().getColor("aurore/text");
            slab.a        = active ? 0.95f : (enabled ? 0.22f : 0.10f);
            square->setBackgroundColor(slab);

            NVGcolor edge = aurore::Application::getTheme().getColor("aurore/text");
            edge.a        = enabled || active ? 0.35f : 0.15f;
            square->setBorderColor(edge);

            auto* text = new aurore::Label();
            text->setText(label);
            text->setFontSize(aurore::dp(19));
            NVGcolor writing = ink;
            writing.a        = enabled || active ? 1.0f : 0.35f;
            text->setTextColor(writing);
            square->addView(text);

            if (enabled)
                square->registerClickAction([this, page](aurore::View*)
                    {
                    this->offset = (page - 1) * ROWS_PER_PAGE;
                    this->rebuild();
                    return true;
                    });

            bar->addView(square);
        };

        addButton("<", current - 1, current > 1, false);

        int first = current - 2;
        int last  = current + 2;
        if (first < 1)
        {
            last += 1 - first;
            first = 1;
        }
        if (last > pages)
        {
            first -= last - pages;
            last = pages;
        }
        first = std::max(1, first);

        for (int page = first; page <= last; page++)
            addButton(std::to_string(page), page, page != current, page == current);

        addButton(">", current + 1, current < pages, false);
    }

    /// Covers for the page ahead of the scroll, fetched in the background so
    /// that scrolling finds them already on the card. The rows on screen are
    /// taken first, in order, so the page fills from the top.
    void prefetchCovers(size_t begin, size_t end)
    {
        auto alive = this->alive;

        std::vector<std::pair<std::string, std::string>> wanted;
        for (size_t i = begin; i < end && wanted.size() < 32; i++)
        {
            const sources::Item& item = this->all[this->matched[i]];
            const std::string art     = item.art.empty() ? relay::covers::artFor(item.titleId) : item.art;
            if (art.empty() || item.titleId.empty() || relay::covers::ready(item.titleId))
                continue;
            wanted.push_back({ item.titleId, art });
        }

        if (wanted.empty())
            return;

        aurore::async([this, alive, wanted = std::move(wanted)]()
            {
            for (const auto& one : wanted)
            {
                if (!*alive)
                    return;
                std::vector<unsigned char> pixels;
                relay::covers::load(one.first, one.second, pixels);
            }
            });
    }

    void onLayout() override
    {
        aurore::Box::onLayout();

        // A game box is taller than it is wide, so the cells are too: four
        // across the frame, and each one 1.35 times as tall as it is wide
        if (!this->grid || this->grid->getFrame().getWidth() <= 1.0f)
            return;

        const float padding = aurore::dp(20) * 2.0f + aurore::dp(16) * 3.0f;
        const float column  = (this->grid->getFrame().getWidth() - padding) / 4.0f;
        const float height  = column * 1.35f + aurore::dp(34);
        if (column > 1.0f && std::abs(height - this->itemHeight) > 0.5f)
        {
            this->itemHeight = height;
            this->grid->setItemHeight(height);
            if (auto* snapping = dynamic_cast<SnappingGrid*>(this->grid))
                snapping->setRowStep(height + aurore::dp(16));
        }
    }

    static aurore::View* create(Source source) { return new CatalogView(std::move(source)); }

  private:
    static constexpr int ROW_SEARCH  = -2;
    static constexpr int ROW_RECENT  = -8;
    static constexpr int ROW_NEXT    = -3;
    static constexpr int ROW_CLEAR   = -4;
    static constexpr int ROW_PREV    = -5;
    static constexpr int ROW_REFRESH = -6;
    static constexpr int ROW_SIGNIN  = -7;
    static constexpr int ROWS_PER_PAGE = 120;

    void fetch(bool refresh)
    {
        auto alive          = this->alive;
        const Source source = this->source_;
        this->status->setText("Reading " + source.name + "…");

        // Only a catalogue is read whole: a game page, a folder listing or a
        // catalog.json answers in one request
        const std::string where = lowerCase(source.url);
        const bool whole = lowerCase(source.adapter) == "ultranx" || where.find("api.ultranx") != std::string::npos ||
                           (where.size() > 6 && where.substr(where.size() - 6) == "/games");

        aurore::async([this, alive, source, refresh, whole]()
            {
            sources::Catalog catalog = whole
                ? sources::catalogue(source, refresh,
                      [this, alive](int page, size_t titles)
                      {
                          aurore::sync([this, alive, page, titles]()
                              {
                              if (*alive)
                                  this->status->setText("Reading page " + std::to_string(page) + " · " +
                                                        std::to_string(titles) + " packages so far…");
                              });
                      })
                : sources::fetch(source);

            // What is worth fetching, taken before the catalogue is handed
            // over — the fetch itself happens after, so the list shows first
            std::vector<std::pair<std::string, std::string>> covers;
            for (const sources::Item& item : catalog.items)
                if (!item.titleId.empty() && !item.art.empty() && !relay::covers::ready(item.titleId))
                    covers.push_back({ item.titleId, item.art });

            aurore::sync([this, alive, catalog = std::move(catalog)]() mutable
                {
                if (!*alive)
                    return; // the screen was left while the catalogue was read

                this->all    = std::move(catalog.items);
                this->games  = catalog.titles;
                this->error  = catalog.error;
                this->adapter = catalog.adapter;
                this->offset = 0;
                this->filter();
                });
            });
    }

    void filter()
    {
        this->matched.clear();
        std::string term = lowerCase(this->search);
        for (size_t i = 0; i < this->all.size(); i++)
        {
            if (term.empty() || lowerCase(this->all[i].title).find(term) != std::string::npos)
                this->matched.push_back(i);
        }
        if (this->offset >= this->matched.size())
            this->offset = 0;
        this->rebuild();
    }

    /// Y on the cover the stick is on: the three things worth doing with a
    /// package without leaving the grid
    void optionsOnFocused()
    {
        aurore::View* focus = aurore::Application::getCurrentFocus();
        while (focus && !dynamic_cast<CoverCell*>(focus))
            focus = focus->getParent();

        auto* cell = dynamic_cast<CoverCell*>(focus);
        if (!cell || cell->getIndex() >= this->all.size())
            return;

        const sources::Item item = this->all[cell->getIndex()];
        const bool kept          = relay::backlog::contains(item.url);

        std::vector<::ui::Choice> choices;
        choices.push_back(::ui::Choice("Install now", [item]() { download(item.url, item.filename, item.size); },
            "download", item.size > 0 ? files::human(item.size) : ""));
        choices.push_back(
            ::ui::Choice("What is inside", [item]() { inspectRemote(item.url); }, "search", "The package's index"));
        choices.push_back(::ui::Choice(kept ? "Take off the backlog" : "Keep for later",
            [item, kept]()
            {
                if (kept)
                {
                    relay::backlog::remove(item.url);
                    toast("Taken off the backlog");
                    return;
                }
                relay::backlog::Item entry;
                entry.title    = item.title;
                entry.url      = item.url;
                entry.filename = item.filename;
                entry.size     = item.size;
                relay::backlog::add(entry);
                toast("Kept in the backlog");
            },
            kept ? "trash" : "save", kept ? "It is waiting there now" : "It waits on the Install tab"));

        ::ui::pick_actions(item.title, choices, "What to do with it");
    }

    void rebuild()
    {
        this->source.clear();

        const int pages = this->matched.empty() ? 1
                                                : static_cast<int>((this->matched.size() + ROWS_PER_PAGE - 1) /
                                                                   ROWS_PER_PAGE);
        const int page  = this->offset / ROWS_PER_PAGE + 1;

        std::string header = this->games > 0
                                 ? count(static_cast<size_t>(this->games), "game", "games") + " · " +
                                       count(this->matched.size(), "package", "packages")
                                 : count(this->matched.size(), "package", "packages");
        if (pages > 1)
            header += "  ·  page " + std::to_string(page) + " of " + std::to_string(pages);

        this->buildPager(this->pagerBottom, pages, page);
        this->registerPageKeys(pages, page);
        if (!this->adapter.empty())
            header += "  ·  " + this->adapter;
        if (!this->search.empty())
            header += "  ·  \"" + this->search + "\"";

        int section = this->source.addSection(header);

        // The site's own refusal, read once: both the row that explains a
        // catalogue that would not open and the sign-in row use it
        const bool refused = this->error.find("401") != std::string::npos ||
                             this->error.find("403") != std::string::npos;

        // A catalogue you cannot download from is only half of it: say so at
        // the top, where it is seen — and when the site refused the console
        // itself with a 401, say what it wanted
        const bool needsSignIn = this->source_.url.find("ultranx") != std::string::npos &&
                                 this->source_.headers.empty() && (!this->signedIn || refused);
        if (needsSignIn)
        {
            Row sign;
            sign.title = refused ? "Sign in to this catalogue…" : "Sign in to download…";

            const std::string problem = relay::console::deviceHeaderProblem(this->source_.url);
            sign.detail = refused && !problem.empty() ? "This console cannot identify itself: " + problem
                                                      : "Listings and downloads belong to your account";
            sign.payload = ROW_SIGNIN;
            sign.opens   = true;
            this->source.add(section, sign);
        }

        // Search first: it is what a list this long is for
        Row search;
        search.title   = this->search.empty() ? "Search…" : "Search again…";
        search.detail  = this->search.empty() ? "Find a title by name" : "Looking for: " + this->search;
        search.payload = ROW_SEARCH;
        search.opens   = true;
        this->source.add(section, search);

        if (this->search.empty())
        {
            const std::vector<std::string> terms = recentSearches();
            for (size_t i = 0; i < terms.size(); i++)
            {
                Row again;
                again.title   = terms[i];
                again.detail  = i == 0 ? "The last thing looked for" : "Looked for before";
                again.payload = ROW_RECENT * 1000 - static_cast<int>(i);
                again.opens   = true;
                this->source.add(section, again);
            }
        }

        if (!this->search.empty())
        {
            Row clear;
            clear.title   = "Show everything";
            clear.detail  = count(this->all.size(), "package", "packages") + " in the catalogue";
            clear.payload = ROW_CLEAR;
            clear.opens   = true;
            this->source.add(section, clear);
        }

        if (page > 1)
        {
            Row previous;
            previous.title   = "Previous page";
            previous.payload = ROW_PREV;
            previous.opens   = true;
            this->source.add(section, previous);
        }

        if (this->matched.empty())
        {
            Row row;

            // dbi.ultranx.ru answers nothing but a console DBI itself has
            // paired, with any header sent to it. Quoting its 401 says
            // nothing a person can act on, so it is said in our own words
            const bool dbiHost = relay::http::host(this->source_.url).find("dbi.ultranx") != std::string::npos;
            if (dbiHost && refused)
            {
                row.title  = "This catalogue only opens in DBI";
                row.detail = "Pair the console in DBI — its server browser, notUltraNX, then pair/ — and come "
                             "back to Sources › Reload DBI's servers. The notUltraNX catalogue above lists the "
                             "same games without pairing.";
            }
            else
            {
                row.title = !this->error.empty() ? this->error
                                                 : (this->search.empty() ? "The catalogue is empty" : "Nothing matches");
            }

            row.payload = -1;
            this->source.add(section, row);
        }

        const size_t begin = static_cast<size_t>(this->offset);
        const size_t end   = std::min(begin + ROWS_PER_PAGE, this->matched.size());

        // A source that brings covers is shown as covers: the page, four wide.
        // One without them keeps the rows, which say more about a package.
        bool anyArt = false;
        for (size_t i = begin; i < end && !anyArt; i++)
        {
            const sources::Item& item = this->all[this->matched[i]];
            anyArt = !item.art.empty() || !relay::covers::artFor(item.titleId).empty();
        }

        // What is looked for is listed rather than shown as covers: a result
        // is a package, and its name, size and version are beside its cover
        const bool coversBeside = anyArt;
        if (!this->search.empty())
            anyArt = false;

        if (this->grid)
        {
            if (anyArt)
            {
                this->coverData->indices.assign(this->matched.begin() + static_cast<long>(begin),
                    this->matched.begin() + static_cast<long>(end));
                this->grid->reloadData();
                this->prefetchCovers(begin, end);
            }
            this->grid->setVisibility(anyArt ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
            this->list->setVisibility(anyArt ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);
        }
        for (size_t i = begin; i < end; i++)
        {
            const sources::Item& item = this->all[this->matched[i]];
            Row row;
            row.title = item.title;

            // An update's title carries its game's name, so the pair reads as
            // two lines of one name rather than repeating the file
            std::string stem  = item.title;
            const std::string suffix = " \u2014 update";
            if (stem.size() > suffix.size() && stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0)
                stem.resize(stem.size() - suffix.size());
            stem = stem.substr(0, std::min<size_t>(16, stem.size()));
            if (item.title != item.filename && item.filename.find(stem) == std::string::npos)
                row.detail = item.filename;

            row.badge   = item.size > 0 ? files::human(item.size) : (item.version.empty() ? "" : "v" + item.version);
            row.payload = static_cast<int>(this->matched[i]);

            // A cover at the head of the line, when the card has one: the
            // results bring them out, the way the home menu does
            if (coversBeside && !item.titleId.empty())
                row.thumb = item.titleId;
            row.opens   = true;
            this->source.add(section, row);
        }

        if (end < this->matched.size())
        {
            Row more;
            more.title   = "Next page";
            more.detail  = "Another " + std::to_string(ROWS_PER_PAGE);
            more.payload = ROW_NEXT;
            more.opens   = true;
            this->source.add(section, more);
        }

        Row refresh;
        refresh.title   = "Read the catalogue again";
        refresh.detail  = "It is kept on the card for a day";
        refresh.payload = ROW_REFRESH;
        refresh.opens   = true;
        this->source.add(section, refresh);

        this->status->setText(this->source_.name + "   ·   " + count(this->matched.size(), "package", "packages") +
                              (this->search.empty() ? "" : "   ·   matching") + "   ·   A to Z");
        this->list->reloadData();
    }

    void choose(const Row& row)
    {
        if (row.payload == ROW_SEARCH)
        {
            askText("Search", "A title, or part of one", this->search, [this](const std::string& text)
                {
                    this->search = text;
                    this->offset = 0;
                    this->filter(); });
            return;
        }
        if (row.payload == ROW_CLEAR)
        {
            this->search.clear();
            this->offset = 0;
            this->filter();
            return;
        }
        if (row.payload == ROW_NEXT)
        {
            this->offset = std::min(this->offset + ROWS_PER_PAGE, static_cast<int>(this->matched.size()));
            this->rebuild();
            return;
        }
        if (row.payload == ROW_PREV)
        {
            this->offset = this->offset > ROWS_PER_PAGE ? this->offset - ROWS_PER_PAGE : 0;
            this->rebuild();
            return;
        }
        if (row.payload == ROW_SIGNIN)
        {
            signIn(this->source_.url, [this](bool ok, const std::string& why, const std::string&)
                {
                    if (!ok)
                    {
                        notify("Sign-in failed", why.empty() ? "The site did not take it." : why);
                        return;
                    }
                    this->signedIn = true;
                    this->rebuild();
                });
            return;
        }
        if (row.payload == ROW_REFRESH)
        {
            this->fetch(true);
            return;
        }
        if (row.payload / 1000 == ROW_RECENT)
        {
            const std::vector<std::string> terms = recentSearches();
            const int index                      = -(row.payload % 1000);
            if (index < 0 || static_cast<size_t>(index) >= terms.size())
                return;

            this->search = terms[static_cast<size_t>(index)];
            rememberSearch(this->search);
            if (this->searchLabel)
                this->searchLabel->setText(this->search);
            this->offset = 0;
            this->filter();
            return;
        }
        if (row.payload < 0 || static_cast<size_t>(row.payload) >= this->all.size())
            return;

        const sources::Item item = this->all[static_cast<size_t>(row.payload)];
        std::string detail       = item.size > 0 ? files::human(item.size) : "";
        if (!item.version.empty())
            detail += (detail.empty() ? "" : "   ·   ") + ("v" + item.version);

        // Everything the catalogue holds for this game: the base, its update,
        // and each extra. One action installs the lot in the order an install
        // needs — base, then update, then add-ons
        std::vector<sources::Item> set;
        if (!item.titleId.empty())
        {
            for (const sources::Item& other : this->all)
            {
                if (other.titleId != item.titleId)
                    continue;
                const bool update = other.title.find("update") != std::string::npos ||
                                    other.filename.find("update") != std::string::npos;
                const bool extra = other.title.find("DLC") != std::string::npos ||
                                   other.filename.find("DLC") != std::string::npos;
                if (!update && !extra)
                    set.insert(set.begin(), other); // the base goes first
                else
                    set.push_back(other);
            }
        }

        auto* dialog = new aurore::Dialog(item.title + "\n\n" + detail);
        dialog->addButton("Inside", [item]() { inspectRemote(item.url); });
        dialog->addButton("Download", [item]() { download(item.url, item.filename, item.size); });

        if (set.size() > 1)
            dialog->addButton("Install all", [set]()
                {
                    auto* working = ui::working("Installing the set");
                    aurore::async([set, working]()
                        {
                        int done = 0, failed = 0;
                        std::string trail;

                        for (const sources::Item& part : set)
                        {
                            aurore::sync([working, part]()
                                { working->setText("Installing " + part.title); });

                            install::Installed made = install::installFromUrl(part.url, {},
                                [working](const std::string& line)
                                {
                                    aurore::sync([working, line]()
                                        { working->setText(line); });
                                },
                                true, {});

                            trail += part.title + ": " + (made.ok ? "ok" : made.error) + "\n";
                            if (made.ok)
                                done++;
                            else
                                failed++;
                        }

                        files::writeFile(paths::join(paths::logsDir(), "set.txt"), trail);

                        aurore::sync([working, done, failed, trail]()
                            {
                            working->close();
                            notify(std::to_string(done) + " part(s) installed",
                                failed ? std::to_string(failed) + " did not go in:\n\n" + trail : trail);
                            });
                        });
                });

        dialog->open();

    }

    Source source_;
    ListSource source;
    int games = 0;
    CoverSource* coverData  = nullptr;
    aurore::RecyclingGrid* grid = nullptr;
    bool atEnd          = false;
    bool pageKeysDone   = false;
    aurore::Box* searchField = nullptr;
    aurore::Label* searchLabel = nullptr;
    aurore::Box* pagerBottom = nullptr;
    float itemHeight = 0.0f;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    aurore::RecyclerFrame* list = nullptr;
    aurore::Label* status       = nullptr;
    std::vector<sources::Item> all;
    std::vector<size_t> matched;
    std::string search;
    std::string error;
    std::string adapter;
    int offset    = 0;
    bool signedIn = false;
};

} // namespace

aurore::View* catalogScreen(const Source& source)
{
    return CatalogView::create(source);
}

} // namespace relay::ui
