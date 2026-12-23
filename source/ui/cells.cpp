// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the rows the tabs share, and the dialogs they open

#include "ui/cells.hpp"

#include <aurore/cadran/ui/cadran_kit.hpp>
#include <aurore/cadran/ui/motion.hpp>
#include <aurore/cadran/ui/ui.hpp>

#include "app.hpp"

#include "core/config.hpp"
#include "core/console.hpp"
#include "core/covers.hpp"
#include "core/package.hpp"
#include "core/recent.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/install.hpp"
#include "core/job.hpp"
#include "core/package.hpp"
#include "core/sources.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>

namespace relay::ui
{

namespace
{

// An application's line: the icon the console drew for it, its name, and its
// version and title id under it.
constexpr const char* TITLE_CELL_XML = R"xml(
    <aurore:Box
        width="auto"
        height="96"
        focusable="true"
        axis="row"
        alignItems="center"
        gap="18"
        paddingLeft="24"
        paddingRight="24"
        paddingTop="10"
        paddingBottom="10">

        <aurore:Image id="relay/cell/icon" width="68" height="68" shrink="0" />

        <aurore:Box axis="column" grow="1" height="auto" gap="3" justifyContent="center">
            <aurore:Label id="relay/cell/title" width="auto" height="auto" fontSize="25" />
            <aurore:Label id="relay/cell/detail" width="auto" height="auto" fontSize="18"
                          textColor="@theme/aurore/list/listItem_value_color" />
        </aurore:Box>

        <aurore:Label id="relay/cell/badge" width="auto" height="auto" shrink="0" fontSize="18"
                      horizontalAlign="right" textColor="@theme/aurore/list/listItem_value_color" />
    </aurore:Box>
)xml";

} // namespace

void ListSource::clear()
{
    this->sections.clear();
}

int ListSource::addSection(const std::string& title)
{
    this->sections.push_back({ title, {} });
    return static_cast<int>(this->sections.size()) - 1;
}

void ListSource::add(int section, Row row)
{
    if (section < 0)
        section = 0;
    while (static_cast<size_t>(section) >= this->sections.size())
        this->sections.push_back({ "", {} });
    this->sections[static_cast<size_t>(section)].rows.push_back(std::move(row));
}

int ListSource::numberOfSections(aurore::RecyclerFrame*)
{
    return static_cast<int>(this->sections.size());
}

int ListSource::numberOfRows(aurore::RecyclerFrame*, int section)
{
    if (section < 0 || static_cast<size_t>(section) >= this->sections.size())
        return 0;
    return static_cast<int>(this->sections[static_cast<size_t>(section)].rows.size());
}

std::string ListSource::titleForHeader(aurore::RecyclerFrame*, int section)
{
    if (section < 0 || static_cast<size_t>(section) >= this->sections.size())
        return "";
    return this->sections[static_cast<size_t>(section)].title;
}

namespace
{

/// A line of a list is one line: text that is too long is cut with an ellipsis
/// rather than running into its neighbour or under the header above it
std::string oneLine(const std::string& text, size_t room)
{
    if (text.size() <= room)
        return text;
    size_t cut = room > 1 ? room - 1 : room;
    return text.substr(0, cut) + "…";
}

} // namespace

aurore::RecyclerCell* ListSource::cellForRow(aurore::RecyclerFrame* recycler, aurore::IndexPath index)
{
    if (index.section >= this->sections.size())
        return nullptr;
    const std::vector<Row>& rows = this->sections[index.section].rows;
    if (index.row < 0 || static_cast<size_t>(index.row) >= rows.size())
        return nullptr;

    const Row& row = rows[static_cast<size_t>(index.row)];

    if (!row.thumb.empty())
    {
        auto* covered = static_cast<TitleCell*>(recycler->dequeueReusableCell("relay/title"));
        covered->setTitleRowWithCover(oneLine(row.title, 40), oneLine(row.detail, 60), row.badge, row.thumb);
        covered->setTone(row.tone);
        return covered;
    }

    if (!row.icon.empty())
    {
        auto* icon = static_cast<TitleCell*>(recycler->dequeueReusableCell("relay/title"));
        std::string detail = oneLine(row.detail, 60);
        icon->setTitleRow(oneLine(row.title, 40), oneLine(row.detail, 60), row.badge, row.icon);
        icon->setTone(row.tone);
        return icon;
    }

    auto* cell = static_cast<aurore::DetailCell*>(recycler->dequeueReusableCell("relay/row"));

    std::string detail = oneLine(row.detail, 60);
    if (!row.badge.empty())
        detail = detail.empty() ? row.badge : detail + "   " + row.badge;

    cell->setText(oneLine(row.title, 40));
    cell->setDetailText(detail);
    cell->setOpens(row.opens);
    return cell;
}

void ListSource::didSelectRowAt(aurore::RecyclerFrame*, aurore::IndexPath index)
{
    if (!this->onSelect || index.section >= this->sections.size())
        return;
    const std::vector<Row>& rows = this->sections[index.section].rows;
    if (index.row < 0 || static_cast<size_t>(index.row) >= rows.size())
        return;
    this->onSelect(rows[static_cast<size_t>(index.row)]);
}

TitleCell::TitleCell()
{
    this->inflateFromXMLString(TITLE_CELL_XML);
    this->title  = static_cast<aurore::Label*>(this->getView("relay/cell/title"));
    this->detail = static_cast<aurore::Label*>(this->getView("relay/cell/detail"));
    this->badge  = static_cast<aurore::Label*>(this->getView("relay/cell/badge"));
    this->icon   = static_cast<aurore::Image*>(this->getView("relay/cell/icon"));
    if (this->icon)
        this->icon->setCornerRadius(8);
}

void TitleCell::setTitleRow(const std::string& title, const std::string& detail, const std::string& badge,
    const std::string& iconPath)
{
    if (this->title)
        this->title->setText(title);
    if (this->detail)
        this->detail->setText(detail);
    if (this->badge)
        this->badge->setText(badge);

    if (!this->icon)
        return;

    if (iconPath.empty())
    {
        this->icon->setVisibility(aurore::Visibility::GONE);
        this->iconShown.clear();
        return;
    }

    this->icon->setVisibility(aurore::Visibility::VISIBLE);
    if (this->iconShown != iconPath)
    {
        this->iconShown = iconPath;
        this->icon->setImageFromFileAsync(iconPath);
    }
}

namespace
{

/// The covers read for the lines on screen: a list of search results scrolls
/// back over the same squares, and reading a quarter of a megabyte for each
/// of them every time is the card's work for nothing
std::map<std::string, std::shared_ptr<std::vector<unsigned char>>> keptCovers;
std::deque<std::string> keptOrder;

std::shared_ptr<std::vector<unsigned char>> coverOf(const std::string& titleId)
{
    const auto found = keptCovers.find(titleId);
    if (found != keptCovers.end())
        return found->second;

    auto pixels = std::make_shared<std::vector<unsigned char>>();
    if (!relay::covers::read(titleId, *pixels))
        return nullptr;

    keptCovers[titleId] = pixels;
    keptOrder.push_back(titleId);
    while (keptOrder.size() > 40)
    {
        keptCovers.erase(keptOrder.front());
        keptOrder.pop_front();
    }
    return pixels;
}

} // namespace

TitleCell::~TitleCell()
{
    *this->alive = false;
}

void TitleCell::setTitleRowWithCover(const std::string& title, const std::string& detail, const std::string& badge,
    const std::string& titleId)
{
    if (this->title)
        this->title->setText(title);
    if (this->detail)
        this->detail->setText(detail);
    if (this->badge)
        this->badge->setText(badge);

    if (!this->icon)
        return;

    this->icon->setVisibility(aurore::Visibility::VISIBLE);
    if (this->coverShown == titleId)
        return; // already on it

    this->coverShown = titleId;

    const auto pixels = coverOf(titleId);
    if (pixels && pixels->size() >= static_cast<size_t>(relay::covers::SIZE) * relay::covers::SIZE * 4)
    {
        this->icon->setImageFromRGBA(pixels->data(), relay::covers::SIZE, relay::covers::SIZE);
        return;
    }

    // Not on the card yet: fetched and decoded off the frame, and shown only
    // if this cell is still the one showing that title when it arrives
    this->icon->clear();
    const std::string art = relay::covers::artFor(titleId);
    if (art.empty())
        return;

    auto alive = this->alive;
    aurore::async([this, alive, titleId, art]()
        {
        std::vector<unsigned char> fetched;
        if (!relay::covers::load(titleId, art, fetched))
            return;
        aurore::sync([this, alive, titleId, fetched = std::move(fetched)]()
            {
            if (!*alive || this->coverShown != titleId || !this->icon)
                return;
            keptCovers[titleId] = std::make_shared<std::vector<unsigned char>>(fetched);
            this->icon->setImageFromRGBA(fetched.data(), relay::covers::SIZE, relay::covers::SIZE);
            });
        });
}

void TitleCell::setTone(Tone tone)
{
    if (!this->badge)
        return;

    switch (tone)
    {
        case Tone::Ok:
            this->badge->setThemeColor("textColor", "relay/ok");
            break;
        case Tone::Warn:
            this->badge->setThemeColor("textColor", "relay/warn");
            break;
        case Tone::Bad:
            this->badge->setThemeColor("textColor", "relay/bad");
            break;
        case Tone::None:
            this->badge->setThemeColor("textColor", "aurore/text_secondary");
            break;
    }
}

std::string TitleCell::getDefaultAccessibilityLabel()
{
    return this->title ? this->title->getFullText() : "";
}

bool TitleCell::setBoundText(const std::string& text)
{
    if (this->title)
        this->title->setText(text);
    return true;
}

aurore::RecyclerCell* TitleCell::create()
{
    return new TitleCell();
}

void registerCells()
{
    // The cells a RecyclerFrame hands out
    aurore::Application::registerXMLView("RelayTitleCell", TitleCell::create);
}

Page::Page()
    : aurore::Box(aurore::Axis::COLUMN)
{
    this->setGrow(1);
}

Page::~Page()
{
    *this->alive = false;
}

namespace
{

/// The rail the tab frame draws over the page, found by type: its id is the
/// frame's own business and may sit on any level of the tree.
aurore::View* findRail(aurore::View* view, int depth = 0)
{
    if (!view || depth > 6)
        return nullptr;
    if (dynamic_cast<aurore::Sidebar*>(view))
        return view;
    auto* box = dynamic_cast<aurore::Box*>(view);
    if (!box)
        return nullptr;
    for (aurore::View* child : box->getChildren())
        if (aurore::View* found = findRail(child, depth + 1))
            return found;
    return nullptr;
}

} // namespace

void Page::willAppear(bool resetState)
{
    aurore::Box::willAppear(resetState);

    // The rail is drawn over the page rather than beside it, so the page starts
    // after it. Measured when the rail already has a frame, and taken from its
    // width until it does.
    aurore::View* rail = nullptr;
    for (aurore::View* view = this->getParent(); view && !rail; view = view->getParent())
        rail = findRail(view);
    if (!rail)
        return;

    float inset = rail->getFrame().getMaxX() - this->getFrame().getMinX();
    if (inset <= 1.0f)
        inset = aurore::dp(410);
    this->setPaddingLeft(inset + aurore::dp(16));
}

void Page::onLayout()
{
    aurore::Box::onLayout();

    // The tab frame draws its rail over the page rather than beside it, so the
    // page steps around the rail itself. The width is measured, and taken once
    // the first layout has placed the rail — setting padding during layout does
    // not move anything until the next pass, so this asks for that pass.
    aurore::View* rail = nullptr;
    for (aurore::View* view = this->getParent(); view && !rail; view = view->getParent())
        rail = findRail(view);
    if (!rail)
        return;

    const float left  = this->getFrame().getMinX();
    const float right = rail->getFrame().getMaxX();
    if (right <= left)
        return;

    const float inset = right - left + aurore::dp(16);
    if (std::abs(inset - this->getPaddingLeft()) > 0.5f)
    {
        this->setPaddingLeft(inset);
        this->invalidate();
    }
}

aurore::RecyclerFrame* makeList(ListSource* source)
{
    auto* list = new aurore::RecyclerFrame();
    list->registerCell("relay/row", []() -> aurore::RecyclerCell* { return new aurore::DetailCell(); });
    list->registerCell("relay/title", []() -> aurore::RecyclerCell* { return TitleCell::create(); });
    // The source outlives the list: it is the tab's own member
    list->setDataSource(source, false);
    list->setGrow(1);
    // The rows stop short of the screen's edge, as the console's own lists do
    list->setPaddingRight(aurore::dp(20));
    return list;
}

aurore::View* pageHeader(const std::string& title, const std::string& detail)
{
    // The console gives every screen a name and a line under it; a page that
    // starts with small grey text looks like a list that lost its heading
    auto* box = new aurore::Box(aurore::Axis::COLUMN);
    box->setGrow(0);
    box->setMarginLeft(24);
    box->setMarginRight(24);
    box->setMarginTop(18);
    box->setMarginBottom(10);

    auto* heading = new aurore::Label();
    heading->setFontSize(34);
    heading->setText(title);
    box->addView(heading);

    if (!detail.empty())
    {
        auto* under = new aurore::Label();
        under->setFontSize(19);
        under->setMarginTop(2);
        under->setText(detail);
        NVGcolor quiet = aurore::Application::getTheme().getColor("aurore/text");
        quiet.a        = 0.7f;
        under->setTextColor(quiet);
        box->addView(under);
    }

    return box;
}

aurore::View* emptyState(const std::string& icon, const std::string& title, const std::string& text)
{
    cadran::kit::Empty empty = cadran::kit::empty(icon.c_str());
    empty.title->setText(title);
    empty.text->setText(text);
    empty.box->setWidth(aurore::dp(640));

    auto* holder = new aurore::Box(aurore::Axis::COLUMN);
    holder->setGrow(1);
    holder->setAlignItems(aurore::AlignItems::CENTER);
    holder->setJustifyContent(aurore::JustifyContent::CENTER);
    holder->setPadding(aurore::dp(20));
    holder->addView(empty.box);
    return holder;
}

void toast(const std::string& text)
{
    // A success does not need a button: Cadran draws it, says it, and takes it
    // away on its own
    ::ui::notify(text, ::ui::Toast::Done);
}

void notify(const std::string& title, const std::string& text)
{
    auto* dialog = new aurore::Dialog(title.empty() ? text : title + "\n\n" + text);
    dialog->addButton("OK", [] {});
    dialog->open();
}

void confirm(const std::string& title, const std::string& text, const std::string& yes, std::function<void()> onYes)
{
    auto* dialog = new aurore::Dialog(title + "\n\n" + text);
    dialog->addButton("Cancel", [] {});
    dialog->addButton(yes, [onYes]()
        {
        if (onYes)
            onYes(); });
    dialog->open();
}

Bar::Bar()
{
    this->setHeight(aurore::dp(8));
    this->setGrow(0);
}

void Bar::setFraction(float value)
{
    this->fraction = std::clamp(value, 0.0f, 1.0f);
    this->invalidate();
}

void Bar::draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
    aurore::FrameContext* ctx)
{
    const float radius = height / 2.0f;
    NVGcolor track     = ctx->theme.getColor("aurore/highlight/background");
    track.a            = 0.35f;
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, width, height, radius);
    nvgFillColor(vg, track);
    nvgFill(vg);

    if (this->fraction <= 0.0f)
        return;

    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, std::max(width * this->fraction, height), height, radius);
    nvgFillColor(vg, ctx->theme.getColor("aurore/accent"));
    nvgFill(vg);
}

void SnappingGrid::setRowStep(float step)
{
    this->step = step;
}

void SnappingGrid::frame(aurore::FrameContext* ctx)
{
    aurore::RecyclingGrid::frame(ctx);

    // The settle and the acceleration are parked until the console has had a
    // look at them: both move the scroll under the focus, and a grid that
    // cannot be scrolled back to its first row is worse than a slow one
    return;

    const aurore::Time now = aurore::getCPUTimeUsec();
    const float offset     = this->getScrollOffset();

    // Settled: a partial row is taken up, so a shelf never sits half a row
    // down with its first covers cut off
    if (std::abs(offset - this->lastOffset) > 0.5f)
    {
        this->lastOffset = offset;
        this->stillSince = now;
    }
    else if (this->step > 1.0f && now - this->stillSince > 130000)
    {
        const float settled = std::round(offset / this->step) * this->step;
        if (std::abs(settled - offset) > 0.5f)
        {
            this->setScrollOffset(settled, true);
            this->lastOffset = settled;
        }
    }

    // Held, a direction crosses the shelf faster than the one step the
    // launcher repeats at: from half a second in, a row every 150 ms and
    // sooner as it goes on
    aurore::Platform* platform  = aurore::Application::getPlatform();
    aurore::InputManager* input = platform ? platform->getInputManager() : nullptr;
    if (!input)
        return;

    aurore::ControllerState state = {};
    input->updateUnifiedControllerState(&state);

    const bool down = state.buttons[aurore::BUTTON_NAV_DOWN];
    const bool up   = state.buttons[aurore::BUTTON_NAV_UP];
    if (!down && !up)
    {
        this->heldSince = 0;
        return;
    }

    bool inside = false;
    for (aurore::View* view = aurore::Application::getCurrentFocus(); view; view = view->getParent())
        if (view == this)
        {
            inside = true;
            break;
        }
    if (!inside)
        return;

    if (this->heldSince == 0)
    {
        this->heldSince = now;
        this->lastJump  = now;
        return;
    }

    const aurore::Time held = now - this->heldSince;
    if (held < 500000)
        return;

    const aurore::Time gap = held > 2500000 ? 70000 : (held > 1200000 ? 100000 : 150000);
    if (now - this->lastJump < gap)
        return;
    this->lastJump = now;

    aurore::View* focus = aurore::Application::getCurrentFocus();
    if (!focus)
        return;
    if (aurore::View* next = focus->getNextFocus(down ? aurore::FocusDirection::DOWN : aurore::FocusDirection::UP, focus))
        aurore::Application::giveFocus(next);
}

LetterTile::LetterTile()
{
    this->setGrow(1);
}

void LetterTile::set(const std::string& name)
{
    // The first thing in the name that is not a space: "The Legend…" is T
    std::string found;
    for (char c : name)
    {
        const unsigned char letter = static_cast<unsigned char>(c);
        if (std::isalnum(letter))
        {
            found = std::string(1, static_cast<char>(std::toupper(letter)));
            break;
        }
    }
    this->letter = found.empty() ? "?" : found;

    // A colour of its own, the same one every time the title is looked at
    unsigned long hash = 5381;
    for (unsigned char c : name)
        hash = hash * 33ul + c;
    this->shade = static_cast<int>(hash % 6);

    this->invalidate();
}

void LetterTile::draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
    aurore::FrameContext* ctx)
{
    // Six quiet tiles, the console's own habit for what has no picture
    static const NVGcolor shades[] = {
        nvgRGB(0x1E, 0x3A, 0x3A), nvgRGB(0x24, 0x2F, 0x45), nvgRGB(0x33, 0x2B, 0x42),
        nvgRGB(0x3A, 0x33, 0x22), nvgRGB(0x3C, 0x27, 0x2A), nvgRGB(0x25, 0x38, 0x2B),
    };
    const float radius = std::min(width, height) * 0.16f;
    const int index    = this->shade < 0 || this->shade > 5 ? 0 : this->shade;

    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, width, height, radius);
    nvgFillColor(vg, shades[index]);
    nvgFill(vg);

    // The letter, in the accent's own family so the shelf still reads as ours
    NVGcolor ink = ctx->theme.getColor("aurore/accent");
    ink.a        = 0.85f;
    nvgFontFaceId(vg, aurore::Application::getDefaultFont());
    nvgFontSize(vg, std::min(width, height) * 0.46f);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, ink);
    nvgText(vg, x + width / 2.0f, y + height / 2.0f, this->letter.c_str(), nullptr);
}

Ring::Ring()
{
    this->setWidth(aurore::dp(104));
    this->setHeight(aurore::dp(104));
    this->setShrink(0);
}

void Ring::setFraction(float value)
{
    const float clamped = std::clamp(value, 0.0f, 1.0f);
    if (std::abs(clamped - this->fraction) < 0.002f)
        return;
    this->fraction = clamped;
    this->invalidate();
}

void Ring::draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
    aurore::FrameContext* ctx)
{
    const float thickness = std::max(aurore::dp(7), std::min(width, height) * 0.09f);
    const float radius    = std::min(width, height) / 2.0f - thickness / 2.0f;
    const float cx        = x + width / 2.0f;
    const float cy        = y + height / 2.0f;
    const float start     = -NVG_PI / 2.0f;

    NVGcolor track = ctx->theme.getColor("aurore/highlight/background");
    track.a        = 0.35f;
    nvgBeginPath(vg);
    nvgCircle(vg, cx, cy, radius);
    nvgStrokeWidth(vg, thickness);
    nvgStrokeColor(vg, track);
    nvgStroke(vg);

    if (this->fraction > 0.0f)
    {
        nvgBeginPath(vg);
        nvgArc(vg, cx, cy, radius, start, start + 2.0f * NVG_PI * this->fraction, NVG_CW);
        nvgStrokeWidth(vg, thickness);
        nvgLineCap(vg, NVG_ROUND);
        nvgStrokeColor(vg, ctx->theme.getColor("aurore/accent"));
        nvgStroke(vg);
    }

    // The share in the middle of it: the number is what is read first
    const std::string text = std::to_string(static_cast<int>(std::lround(this->fraction * 100.0f))) + "%";
    nvgFontFaceId(vg, aurore::Application::getDefaultFont());
    nvgFontSize(vg, radius * 0.78f);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, ctx->theme.getColor("aurore/text"));
    nvgText(vg, cx, cy, text.c_str(), nullptr);
}

Sparkline::Sparkline()
{
    this->setHeight(aurore::dp(34));
    this->setGrow(0);
}

void Sparkline::add(double bytesPerSecond)
{
    this->samples.push_back(std::max(bytesPerSecond, 0.0));
    while (this->samples.size() > 30)
        this->samples.pop_front();
    this->invalidate();
}

void Sparkline::clear()
{
    this->samples.clear();
    this->invalidate();
}

void Sparkline::draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
    aurore::FrameContext* ctx)
{
    if (this->samples.size() < 2 || width <= 0.0f || height <= 0.0f)
        return;

    double peak = 0.0;
    for (double sample : this->samples)
        peak = std::max(peak, sample);
    if (peak <= 0.0)
        return;

    // Thirty seconds across the strip, the newest at its right edge: a window
    // that is only part full sits at the right, as a scrolling graph would
    const float step   = width / 29.0f;
    const float startX = x + width - step * static_cast<float>(this->samples.size() - 1);
    const auto point = [&](size_t i)
    {
        return std::pair<float, float> { startX + step * static_cast<float>(i),
            y + height - static_cast<float>(this->samples[i] / peak) * (height - 2.0f) - 1.0f };
    };

    nvgBeginPath(vg);
    nvgMoveTo(vg, startX, y + height);
    for (size_t i = 0; i < this->samples.size(); i++)
    {
        const auto [px, py] = point(i);
        nvgLineTo(vg, px, py);
    }
    nvgLineTo(vg, startX + step * static_cast<float>(this->samples.size() - 1), y + height);
    nvgClosePath(vg);
    NVGcolor area = ctx->theme.getColor("aurore/accent");
    area.a        = 0.22f;
    nvgFillColor(vg, area);
    nvgFill(vg);

    nvgBeginPath(vg);
    for (size_t i = 0; i < this->samples.size(); i++)
    {
        const auto [px, py] = point(i);
        if (i == 0)
            nvgMoveTo(vg, px, py);
        else
            nvgLineTo(vg, px, py);
    }
    nvgStrokeWidth(vg, aurore::dp(2));
    nvgLineJoin(vg, NVG_ROUND);
    nvgLineCap(vg, NVG_ROUND);
    nvgStrokeColor(vg, ctx->theme.getColor("aurore/accent"));
    nvgStroke(vg);
}

ProgressDialog::ProgressDialog(const std::string& title)
    : aurore::Dialog([&title]()
        {
            auto* box = new aurore::Box(aurore::Axis::COLUMN);
            box->setGrow(0);
            box->setPadding(aurore::dp(16));

            auto* heading = new aurore::Label();
            heading->setText(title);
            heading->setFontSize(24);
            box->addView(heading);

            return box;
        }())
{
    auto* content = dynamic_cast<aurore::Box*>(this->getChildren().front());
    if (!content)
        return;

    // The ring, and beside it what is happening: the stage, how fast, how
    // long it has left, and the bytes
    auto* row = new aurore::Box(aurore::Axis::ROW);
    row->setGap(aurore::dp(20));
    row->setMarginTop(aurore::dp(16));
    row->setAlignItems(aurore::AlignItems::CENTER);

    this->ring = new Ring();
    row->addView(this->ring);

    auto* words = new aurore::Box(aurore::Axis::COLUMN);
    words->setGrow(1);
    words->setWidth(0);
    words->setGap(aurore::dp(5));

    this->stageLabel = new aurore::Label();
    this->stageLabel->setFontSize(21);
    words->addView(this->stageLabel);

    this->speed = new aurore::Label();
    this->speed->setFontSize(20);
    {
        NVGcolor accent = aurore::Application::getTheme().getColor("aurore/accent");
        this->speed->setTextColor(accent);
    }
    words->addView(this->speed);

    this->detail = new aurore::Label();
    this->detail->setFontSize(16);
    {
        NVGcolor quiet = aurore::Application::getTheme().getColor("aurore/text");
        quiet.a        = 0.7f;
        this->detail->setTextColor(quiet);
    }
    words->addView(this->detail);

    row->addView(words);
    content->addView(row);

    // The last thirty seconds, under the ring it belongs to
    this->spark = new Sparkline();
    this->spark->setMarginTop(aurore::dp(10));
    content->addView(this->spark);

    this->overall = new aurore::Label();
    this->overall->setFontSize(16);
    this->overall->setMarginTop(aurore::dp(14));
    content->addView(this->overall);

    this->overallBar = new Bar();
    this->overallBar->setMarginTop(aurore::dp(6));
    content->addView(this->overallBar);

    // Nothing dismisses this by tapping, and pressing a button does not
    // either: this dialog outlives every press, because the work behind it
    // keeps writing into it
    this->setCancelable(false);
    this->setDismissOnButtonClick(false);

    // Put away, not stopped: the work carries on and the rail's card says
    // how it is going. The job is told nothing by this — only the work knows
    // when it is done
    this->addButton("Hide", [this]()
        {
        if (!*this->alive)
            return;
        *this->alive = false;
        this->close(); });

    this->addButton("Cancel", [this]()
        {
        // Asked in place, not with a second dialog: a button press used to
        // free this one and the install thread crashed writing into it
        if (!this->askedToStop)
        {
            this->askedToStop = true;
            if (this->detail)
                this->detail->setText("Press Cancel again to stop — what has been downloaded is thrown away");
            return;
        }

        this->cancel->store(true);
        if (this->detail)
            this->detail->setText("Cancelling…");
        });
}

ProgressDialog::~ProgressDialog()
{
    *this->alive = false;
}

void ProgressDialog::setStage(const std::string& label, float from, float to)
{
    this->from = from;
    this->to   = to;
    if (this->stageLabel)
        this->stageLabel->setText(label);

    // A new stage is a new measurement: the last one's rate says nothing
    // about how fast this one will go
    if (this->speed)
        this->speed->setText("");
    if (this->spark)
        this->spark->clear();
    this->sampled = false;

    this->setStageFraction(0.0f);
}

void ProgressDialog::setStageFraction(float value)
{
    const float clamped = std::clamp(value, 0.0f, 1.0f);
    if (this->ring)
        this->ring->setFraction(clamped);

    const float whole = this->from + (this->to - this->from) * clamped;
    if (this->overallBar)
        this->overallBar->setFraction(whole);
    if (this->overall)
    {
        char line[32];
        std::snprintf(line, sizeof(line), "Overall %d%%", static_cast<int>(whole * 100.0f));
        this->overall->setText(line);
    }
}

void ProgressDialog::setTransfer(uint64_t done, uint64_t total, double rate)
{
    if (total > 0)
        this->setStageFraction(static_cast<float>(static_cast<double>(done) / static_cast<double>(total)));

    // The rate, and the time it leaves: both only said once there is a rate
    if (this->speed)
    {
        if (rate <= 1.0)
        {
            this->speed->setText("");
        }
        else
        {
            std::string line = relay::files::humanRate(rate);
            if (total > done)
            {
                const double seconds = static_cast<double>(total - done) / rate;
                std::string left;
                if (seconds < 1.0)
                    left = "a moment left";
                else if (seconds < 60.0)
                    left = std::to_string(static_cast<int>(std::ceil(seconds))) + "s left";
                else if (seconds < 3600.0)
                    left = std::to_string(static_cast<int>(seconds) / 60) + "m " +
                           std::to_string(static_cast<int>(seconds) % 60) + "s left";
                else
                    left = std::to_string(static_cast<int>(seconds) / 3600) + "h " +
                           std::to_string((static_cast<int>(seconds) % 3600) / 60) + "m left";
                line += "   ·   " + left;
            }
            this->speed->setText(line);
        }
    }

    if (!this->spark)
        return;

    // One sample a second, however often the transfer reports in
    const auto now = std::chrono::steady_clock::now();
    if (!this->sampled || std::chrono::duration_cast<std::chrono::milliseconds>(now - this->sampledAt).count() >= 1000)
    {
        this->sampledAt = now;
        this->sampled   = true;
        this->spark->add(rate);
    }
}

void ProgressDialog::setDetail(const std::string& text)
{
    if (this->detail)
        this->detail->setText(text);
}

namespace
{

/// Everything the work tells the screen happens on the frame, and only while
/// the dialog is still there: hidden, the job's own record is all there is
template <typename Work>
void onFrame(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, Work work)
{
    aurore::sync([dialog, alive, work]()
        {
        if (alive && !*alive)
            return;
        if (dialog)
            work(*dialog);
        });
}

} // namespace

void say(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, const std::string& line)
{
    relay::job::staged(line);
    onFrame(dialog, alive, [&line](ProgressDialog& view) { view.setDetail(line); });
}

void sayStage(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, const std::string& label, float from,
    float to)
{
    relay::job::staged(label);
    onFrame(dialog, alive, [&label, from, to](ProgressDialog& view) { view.setStage(label, from, to); });
}

void sayProgress(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, float fraction)
{
    relay::job::progress(fraction);
    onFrame(dialog, alive, [fraction](ProgressDialog& view) { view.setStageFraction(fraction); });
}

void sayTransfer(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, uint64_t done, uint64_t total,
    double rate)
{
    const float fraction = total > 0 ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : 0.0f;
    relay::job::progress(fraction, rate, done, total);
    onFrame(dialog, alive, [done, total, rate](ProgressDialog& view) { view.setTransfer(done, total, rate); });
}

JobCard::JobCard()
{
    this->setAxis(aurore::Axis::COLUMN);
    this->setGap(aurore::dp(3));
    this->setPadding(aurore::dp(13), aurore::dp(15), aurore::dp(13), aurore::dp(15));
    this->setCornerRadius(aurore::dp(14));
    this->setWidth(aurore::dp(226));
    this->setFocusable(true);
    this->setVisibility(aurore::Visibility::GONE);
    this->setThemeColor("backgroundColor", "aurore/highlight/background");

    this->stage = new aurore::Label();
    this->stage->setFontSize(14);
    this->stage->setSingleLine(true);
    this->stage->setThemeColor("textColor", "aurore/accent");
    this->addView(this->stage);

    this->title = new aurore::Label();
    this->title->setFontSize(18);
    this->title->setSingleLine(true);
    this->addView(this->title);

    this->bar = new Bar();
    this->bar->setHeight(aurore::dp(6));
    this->bar->setMarginTop(aurore::dp(5));
    this->addView(this->bar);

    this->facts = new aurore::Label();
    this->facts->setFontSize(15);
    this->facts->setSingleLine(true);
    this->facts->setThemeColor("textColor", "aurore/text_secondary");
    this->facts->setMarginTop(aurore::dp(2));
    this->addView(this->facts);

    this->registerClickAction([this](aurore::View*)
        {
        if (this->onOpen)
            this->onOpen();
        return true; });
}

void JobCard::refresh()
{
    const relay::job::State state = relay::job::current();

    // Nothing running is nothing to say
    if (!state.active)
    {
        if (this->getVisibility() != aurore::Visibility::GONE)
            this->setVisibility(aurore::Visibility::GONE);
        return;
    }

    if (this->getVisibility() != aurore::Visibility::VISIBLE)
        this->setVisibility(aurore::Visibility::VISIBLE);

    const std::string now = state.stage.empty() ? "Working" : state.stage;
    if (now != this->stageShown)
    {
        this->stageShown = now;
        this->stage->setText(now);
    }
    if (state.title != this->titleShown)
    {
        this->titleShown = state.title;
        this->title->setText(state.title);
    }

    this->bar->setFraction(state.fraction);

    std::string facts = std::to_string(static_cast<int>(state.fraction * 100.0f + 0.5f)) + "%";
    if (state.rate > 1.0)
        facts += "   ·   " + relay::files::humanRate(state.rate);
    if (facts != this->factsShown)
    {
        this->factsShown = facts;
        this->facts->setText(facts);
    }
}

aurore::Dialog* working(const std::string& text)
{
    auto* dialog = new aurore::Dialog(text);
    dialog->setCancelable(false);
    dialog->open();
    return dialog;
}

void askText(const std::string& header, const std::string& sub, const std::string& initial,
    std::function<void(const std::string&)> onText)
{
    aurore::ImeManager* ime = aurore::Application::getImeManager();
    if (!ime)
        return;
    ime->openForText(std::move(onText), header, sub, 512, initial);
}

namespace
{

bool sameSite(const std::string& left, const std::string& right);
std::vector<std::string> storedAuthorization(const std::string& url);

std::string lowerCase(std::string text)
{
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// A session the site accepted is kept for the sources of that host: the next
/// download — and the next start — carries it without asking again.
void keepSession(const std::string& url, const std::string& cookie)
{
    const std::string where = relay::http::host(url);
    Config& config          = Config::get();
    for (Source& source : config.sources)
    {
        if (relay::http::host(source.url) != where)
            continue;
        for (auto header = source.headers.begin(); header != source.headers.end();)
        {
            if (header->compare(0, 7, "Cookie:") == 0)
                header = source.headers.erase(header);
            else
                ++header;
        }
        source.headers.push_back("Cookie: " + cookie);
    }
    config.save();
}


/// Installs a package that has just been downloaded: convert if it is an
/// archive, write it in, and delete what is left over. The same steps the
/// Install tab takes, so a download is a finished job rather than a file.
void installDownloaded(const std::string& path, ProgressDialog* dialog, const std::shared_ptr<bool>& alive,
    std::function<void(bool, std::string)> done)
{
    sayStage(dialog, alive, "Taking the package apart", 0.55f, 0.75f);

    aurore::async([path, dialog, alive, done]()
        {
        std::string report = "package: " + relay::files::human(relay::files::size(path)) + "\n";
        std::string package = path;

        auto explain = [dialog, alive](const std::string& line) { say(dialog, alive, line); };
        auto bar     = [dialog, alive](float value) { sayProgress(dialog, alive, value); };

        sayStage(dialog, alive, "Installing", 0.55f, 1.0f);

        // The contents come out of the package as they are written, so a
        // compressed download is installed where it lies: no unpacked copy, no
        // second package, one pass over the card
        relay::install::Installed installed = relay::install::install(package, explain, true, bar);
        report += std::string("install: ") + (installed.ok ? "ok" : installed.error) + "\n" + installed.steps;

        // A package we could not read that way — an older one, a shape we do
        // not stream — is unpacked first and tried again
        if (!installed.ok && relay::paths::extension(package) == "nsz")
        {
            report += "unpacking it first\n";
            sayStage(dialog, alive, "Taking the package apart", 0.55f, 0.75f);

            relay::package::Converted made = relay::package::depack(package, explain, bar);
            report += std::string("convert: ") + (made.ok ? "ok" : made.error) + "\n";
            if (made.ok)
            {
                package = made.path;
                installed = relay::install::install(package, explain, true, bar);
                report += std::string("install: ") + (installed.ok ? "ok" : installed.error) + "\n" + installed.steps;
            }
        }

        relay::job::finished();
        aurore::sync([dialog, alive, report, installed, path, package, done]()
            {
            if (alive && *alive)
            {
                *alive = false;
                dialog->close();
            }
            relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "install.txt"), report);

            if (installed.ok)
            {
                relay::files::remove(path);
                relay::files::remove(package);
                relay::files::remove(relay::paths::join(relay::paths::tempDir(), "stream.tmp"));
                relay::recent::remember(relay::recent::nameOfFile(path));
            }

            std::string said = installed.ok ? "Installed with " + std::to_string(installed.registered) + " contents"
                                            : installed.error;
            done(installed.ok, said);
            });
        });
}



} // namespace


void download(const std::string& url, const std::string& suggested, uint64_t size, std::function<void()> onDone)
{
    const std::string folder = Config::get().downloadDir;
    std::string name         = relay::paths::filename(url);
    size_t query             = name.find('?');
    if (query != std::string::npos)
        name = name.substr(0, query);
    // A route names its kind rather than its file: "base", "update"
    if (suggested.size() > 3)
        name = suggested;
    if (name.empty() || name.find('.') == std::string::npos)
        name = name.empty() ? "package.nsp" : name + ".nsp";

    // A game's own name may hold a slash or a colon: the card may not
    name = relay::files::safeName(name);


    // A retail package is gigabytes: say no before writing half of one
    relay::files::makeDirs(folder);
    const uint64_t free = relay::files::freeSpace(folder);
    if (size > 0 && free > 0 && free < size + 512ull * 1024 * 1024)
    {
        notify("Not enough space", name + "\n\n" + relay::files::human(size) + " needed, " +
                                       relay::files::human(free) + " free on the card.");
        return;
    }

    const std::string target = relay::paths::join(folder, name);

    // What a stopped download leaves behind: the bytes so far, under a name the
    // packages list ignores, and a note of what they belong to. A connection
    // that drops, a cancel or a flat battery then costs the rest of the file
    // rather than all of it
    const std::string partial = target + ".part";
    const std::string note    = partial + ".info";
    uint64_t resume           = 0;
    {
        std::string recorded;
        const std::string want = url + "\n" + std::to_string(size) + "\n";
        if (relay::files::readFile(note, recorded) && recorded == want)
        {
            const uint64_t have = relay::files::size(partial);
            if (have > 0 && (size == 0 || have < size))
                resume = have;
        }
        if (resume == 0)
        {
            relay::files::remove(partial);
            relay::files::writeFile(note, want);
        }
    }

    const bool cardHoldsBigFiles = relay::files::canHold(folder, 5ull * 1024 * 1024 * 1024);

    auto cancel              = std::make_shared<std::atomic<bool>>(false);

    // One credential at a time: a signed-in account first, the console's own
    // device id otherwise. Sending both is two Authorization headers, which
    // servers answer with a 400 rather than a decision
    std::vector<std::string> base = storedAuthorization(url);
    if (base.empty())
        if (const std::string device = console::deviceHeaderFor(relay::http::host(url)); !device.empty())
            base.push_back(device);
    auto again = std::make_shared<std::function<void(std::vector<std::string>)>>();

    *again = [url, target, name, size, onDone, cancel, again, base, partial, note, resume,
                 cardHoldsBigFiles](std::vector<std::string> extra)
    {
        std::vector<std::string> headers = base;
        headers.insert(headers.end(), extra.begin(), extra.end());
        // Two bars: the download's own, and the whole of it — fetch, take
        // apart, install — so it is clear how much of the job is left
        auto* dialog = new ProgressDialog(name);
        dialog->cancel = cancel;
        dialog->setStage(headers.empty() ? "Downloading" : "Downloading with your session", 0.0f, 0.55f);
        dialog->open();

        // What is written into it while it is open, and what goes on without
        // it once it is put away
        const std::shared_ptr<bool> alive = dialog->alive;
        relay::job::started(name);

        aurore::async([url, target, name, size, onDone, cancel, headers, dialog, alive, again, partial, note, resume,
                          cardHoldsBigFiles]()
            {
            relay::app::keepAwake(true);

            // A package whose contents are all on the card has nothing to
            // fetch: the index names every content it holds, and the console
            // knows which it already has. Reinstalling an update for the sake
            // of re-registering it should cost a few kilobytes, not five
            // hundred megabytes
            {
                relay::package::Remote remote = relay::package::readRemote(url, headers);
                if (remote.ok && !remote.entries.empty())
                {
                    std::vector<std::string> ids;
                    for (const relay::package::RemoteEntry& entry : remote.entries)
                        if (entry.name.size() >= 32)
                            ids.push_back(entry.name.substr(0, 32));

                    if (relay::install::allContentsPresent(ids))
                    {
                        relay::app::keepAwake(false);
                        relay::job::finished();
                        aurore::sync([dialog, alive, name, onDone]()
                            {
                            if (*alive)
                            {
                                *alive = false;
                                dialog->close();
                            }
                            notify(name, "Every content of this package is already installed, so nothing "
                                         "was downloaded.");
                            if (onDone)
                                onDone();
                            });
                        return;
                    }
                }
            }

            // Installed as it arrives: no package on the card, no unpacking
            // afterwards. The contents stream from the server into the console's
            // own storage, which is one pass where the file route takes five
            {
                sayStage(dialog, alive, "Installing as it arrives", 0.0f, 1.0f);

                // A shop that drops a range in the middle is not a reason to
                // give up on the title: one more go, after a breath
                auto streamOnce = [&]()
                {
                    return relay::install::installFromUrl(url, headers,
                        [dialog, alive](const std::string& line) { say(dialog, alive, line); },
                        true,
                        [dialog, alive](float value) { sayProgress(dialog, alive, value); });
                };

                relay::install::Installed streamed = streamOnce();
                if (!streamed.ok)
                {
                    std::this_thread::sleep_for(std::chrono::seconds(3));
                    sayStage(dialog, alive, "Trying that again", 0.0f, 1.0f);
                    streamed = streamOnce();
                }

                const std::string report = std::string("streamed: ") + (streamed.ok ? "ok" : streamed.error) +
                                           "\n" + streamed.steps;
                relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "install.txt"), report);

                if (streamed.ok)
                {
                    relay::app::keepAwake(false);
                    relay::job::finished();
                    relay::recent::remember(relay::recent::nameOfFile(name));
                    aurore::sync([dialog, alive, name, onDone, streamed]()
                        {
                        if (*alive)
                        {
                            *alive = false;
                            dialog->close();
                        }
                        notify(name, "Installed with " + std::to_string(streamed.registered) +
                                         " contents as it arrived — nothing was written to the card but the "
                                         "contents themselves.");
                        if (onDone)
                            onDone();
                        });
                    return;
                }
            }
            std::string lastLine;
            auto progress = [dialog, alive, name, cancel, &lastLine](const http::Progress& state)
            {
                if (cancel->load())
                    return;

                // The bytes alone are what the ring says; the line under it
                // is what a person reads
                std::string line = files::human(state.done);
                if (state.total > 0)
                    line += " of " + files::human(state.total);
                if (state.rate > 1.0)
                    line += "  ·  " + files::human(static_cast<uint64_t>(state.rate)) + "/s";

                if (line != lastLine)
                {
                    lastLine = line;
                    say(dialog, alive, line);
                    sayTransfer(dialog, alive, state.done, state.total, state.rate);
                }
            };

            const auto began = std::chrono::steady_clock::now();

            // A file worth a gigabyte is worth four connections. One stream
            // loses its share of the path to every dropped packet, and the
            // console's radio is not the only thing in the way: four slices
            // each give up a little instead of the whole transfer. When the
            // server will not do slices, nothing is written and one
            // connection takes over.
            // The streaming attempt above could not finish. A package this big
            // has nowhere to go on a FAT32 card, so say so rather than fill it
            if (size > 4294967295ull - 1 && !cardHoldsBigFiles)
            {
                relay::app::keepAwake(false);
                relay::job::finished();
                aurore::sync([dialog, alive, name, onDone]()
                    {
                    if (*alive)
                    {
                        *alive = false;
                        dialog->close();
                    }
                    notify("The card cannot hold the file",
                        name + "\n\nInstalling it as it arrives did not finish, and this card cannot hold a "
                               "single file that size — FAT32 stops at 4 GB. An exFAT card takes it. The "
                               "consoles's own storage does not care: it splits large contents, which is how a "
                               "7 GB title fits where a 5 GB file will not.");
                    if (onDone)
                        onDone();
                    });
                return;
            }

            http::Download result;
            std::string route = resume > 0 ? "one stream, resumed" : "one stream";
            if (size >= 128ull * 1024 * 1024)
            {
                // A cable carries ten times the radio, and it is worth more
                // connections to fill it; four is already past 2.4 GHz's roof
                result = http::downloadInPieces(url, partial, size, progress, cancel.get(), headers,
                    http::wired() ? 8 : 6, resume);
                if (result.ok())
                    route = std::string(http::wired() ? "8 slices" : "6 slices") +
                            (resume > 0 ? ", resumed" : "");
                else if (!result.cancelled)
                    route = "one stream, slices refused: " + result.error;
            }

            if (!result.ok() && !result.cancelled)
            {
                result = http::download(url, partial, progress, cancel.get(), headers, 0,
                    relay::files::size(partial));
            }

            // A finished file takes its real name: everything downstream reads
            // packages, and a .part is not one
            if (result.ok() && relay::files::moveFile(partial, target))
                relay::files::remove(note);
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();

            // Every attempt leaves a line: what the site answered, how much
            // arrived and how fast, on which network, and what it said when it
            // refused. A slow download is only diagnosable from this line.
            {
                std::ofstream trail(relay::paths::join(relay::paths::logsDir(), "download.txt"), std::ios::app);
                if (trail)
                {
                    trail << relay::http::link() << " | " << relay::http::host(url) << " "
                          << relay::paths::filename(url) << " [" << route << "] → " << result.status << ", "
                          << result.bytes << " bytes at "
                          << relay::files::humanRate(result.bytes / (seconds > 0.001 ? seconds : 0.001));
                    if (result.cancelled)
                        trail << " (cancelled)";
                    if (result.handshake > 0.05 && seconds > 0.2)
                        trail << " (" << static_cast<int>(result.handshake * 1000) << " ms of it connecting)";
                    if (!result.error.empty())
                        trail << ", " << result.error;
                    trail << "\n";
                }
            }

            aurore::sync([url, target, name, onDone, result, headers, dialog, alive, cancel, again, partial, note]()
                {
                if (cancel->load() && !result.ok())
                {
                    relay::app::keepAwake(false);
                    relay::job::finished();
                    if (*alive)
                    {
                        *alive = false;
                        dialog->close();
                    }
                    relay::files::remove(target);
                    notify("Cancelled", "Nothing was installed.");
                    if (onDone)
                        onDone();
                    return;
                }

                if (result.ok())
                {
                    // One tap does the lot, the way the other installers do it:
                    // take the package in, install it, and leave nothing behind
                    installDownloaded(target, dialog, alive, [name, onDone](bool ok, const std::string& summary)
                        {
                        // The whole job is over — the screen may sleep again
                        relay::app::keepAwake(false);
                        if (ok)
                            notify(name, summary + "\n\nIt is on the home menu now.");
                        else
                            notify("Install did not finish", summary);
                        if (onDone)
                            onDone();
                        });
                    return;
                }

                // A site that wants the account's own session says so with a
                // 401: take the session here rather than send the user hunting
                const bool refused = result.status == 401 || result.status == 403;
                if (refused && headers.empty())
                {
                    confirm("The site refused this console",
                        result.error + "\n\nThat download belongs to your account, so the site wants you "
                                       "signed in. Sign in here and Relay NX retries the same download with "
                                       "your session, and keeps it for next time.",
                        "Sign in", [url, again]()
                        {
                            signIn(url, [url, again](bool ok, const std::string& why, const std::string& cookie)
                                {
                                    if (ok)
                                    {
                                        // The token belongs to the site, and
                                        // the file may come from another host
                                        // of it: send it along
                                        (*again)(cookie.empty() ? std::vector<std::string>{}
                                                                : std::vector<std::string>{ cookie });
                                        return;
                                    }
                                    notify("Sign-in failed", why.empty() ? "The site did not take it." : why);
                                });
                        });

                    return;
                }

                std::string said = result.error.empty() ? "The server ended the transfer" : result.error;
                // Nothing usable came back: it must not sit in packages/ as
                // if it had, and the next attempt should not ask a converter
                // what a zero byte file is
                if (!result.cancelled && relay::files::size(partial) < 1024 * 1024)
                {
                    relay::files::remove(partial);
                    relay::files::remove(note);
                }
                if (*alive)
                {
                    *alive = false;
                    dialog->close();
                }
                relay::job::finished();
                notify("Download failed", said + "\n\n" + url);
                });
            });
    };

    (*again)({});
}

namespace
{

/// The credentials already kept for the site a URL belongs to: what a sign-in
/// put on its sources, and what a session cookie was pasted as.
std::vector<std::string> storedAuthorization(const std::string& url)
{
    // One credential only: the newest token, or a pasted cookie if that is
    // all there is. Two Authorization headers is a malformed request, and a
    // server answers it with a 400 before it reads either.
    std::vector<std::string> tokens;
    std::vector<std::string> cookies;
    const std::string where = relay::http::host(url);
    for (const Source& source : Config::get().sources)
    {
        if (!sameSite(relay::http::host(source.url), where))
            continue;
        for (const std::string& header : source.headers)
        {
            if (header.compare(0, 14, "Authorization:") == 0)
                tokens.push_back(header);
            else if (header.compare(0, 7, "Cookie:") == 0)
                cookies.push_back(header);
        }
    }
    if (!tokens.empty())
        return { tokens.back() };
    if (!cookies.empty())
        return { cookies.back() };
    return {};
}

/// Two hosts of one site: api.ultranx.ru and not.ultranx.ru are the same
/// account, and a session from one belongs to the other.
bool sameSite(const std::string& left, const std::string& right)
{
    if (left == right)
        return true;

    const bool numeric = left.find_first_not_of("0123456789./") == std::string::npos &&
                         right.find_first_not_of("0123456789./") == std::string::npos;
    if (numeric)
        return false;

    auto tail = [](const std::string& host)
    {
        size_t last = host.find_last_of('.');
        if (last == std::string::npos)
            return host;
        size_t before = host.find_last_of('.', last - 1);
        return before == std::string::npos ? host : host.substr(before + 1);
    };
    return tail(left) == tail(right);
}

} // namespace

void signIn(const std::string& base, std::function<void(bool, const std::string&, const std::string&)> done)
{
    askText("Sign in", "Your notUltraNX username", "", [base, done](const std::string& username)
        {
            if (username.empty())
            {
                if (done)
                    done(false, "no username", "");
                return;
            }
            askPassword("Password", "For " + username, [base, done, username](const std::string& password)
                {
                    if (password.empty())
                    {
                        if (done)
                            done(false, "no password", "");
                        return;
                    }
                    auto* dialog = working("Signing in…");
                    aurore::async([base, username, password, dialog, done]()
                        {
                        sources::SignIn attempt = sources::signIn(base, username, password);
                        aurore::sync([base, attempt, dialog, done]()
                            {
                            dialog->close();
                            if (!attempt.ok)
                            {
                                if (done)
                                    done(false, attempt.error, "");
                                else
                                    notify("Sign-in failed", attempt.error);
                                return;
                            }

                            // The session goes to that site's sources, and is
                            // kept for the next start
                            Config& config = Config::get();
                            const std::string where = relay::http::host(base);
                            for (Source& source : config.sources)
                            {
                                if (!sameSite(relay::http::host(source.url), where))
                                    continue;
                                for (auto header = source.headers.begin(); header != source.headers.end();)
                                {
                                    if (header->compare(0, 7, "Cookie:") == 0 ||
                                        header->compare(0, 14, "Authorization:") == 0)
                                        header = source.headers.erase(header);
                                    else
                                        ++header;
                                }
                                if (!attempt.authorization.empty())
                                    source.headers.push_back(attempt.authorization);
                            }
                            config.save();

                            if (done)
                                done(true, "", attempt.authorization);
                            else
                                notify("Signed in", attempt.authorization.empty()
                                                          ? "The site took the sign-in, but sent no token."
                                                          : "The site took the sign-in.");
                            });
                        });
                });
        });
}

void askPassword(const std::string& header, const std::string& sub, std::function<void(const std::string&)> onText)
{
    aurore::ImeManager* ime = aurore::Application::getImeManager();
    if (!ime)
        return;
    ime->openForPassword(std::move(onText), header, sub, 128);
}

void inspectRemote(const std::string& url)
{
    aurore::Logger::info("inspecting {}", relay::http::host(url));
    auto* dialog = working("Reading the package…");
    std::vector<std::string> headers = storedAuthorization(url);

    aurore::async([url, headers, dialog]()
        {
        package::Remote remote = package::readRemote(url, headers);

        aurore::sync([remote = std::move(remote), url, dialog]()
            {
            dialog->close();

            if (!remote.ok)
            {
                notify("Not a package I can read", remote.error + "\n\n" + url);
                return;
            }

            auto* source = new ListSource();
            std::string header = remote.kind + " · " + std::to_string(remote.entries.size()) + " files";
            if (remote.contents > 0)
                header += " · " + std::to_string(remote.contents) + " contents";
            if (remote.ticket)
                header += " · ticket";
            if (remote.bytes > 0)
                header += " · " + files::human(remote.bytes);

            int section = source->addSection(header);
            for (const package::RemoteEntry& entry : remote.entries)
            {
                Row row;
                row.title  = entry.name;
                row.badge  = files::human(entry.size);
                row.detail = entry.magic.empty() ? "at byte " + std::to_string(entry.offset)
                                                 : entry.magic + " · at byte " + std::to_string(entry.offset);
                source->add(section, row);
            }

            aurore::Logger::info("package read: {} files, {} contents", static_cast<int>(remote.entries.size()),
                remote.contents);
            auto* page = new aurore::Box(aurore::Axis::COLUMN);
            page->setGrow(1);
            page->addView(makeList(source));
            pushScreen(page, relay::paths::filename(url));
        });
    });
}

void pushScreen(aurore::View* content, const std::string& title)
{
    auto* frame = new aurore::AppletFrame(content);
    frame->setTitle(title);
    aurore::Application::pushActivity(new aurore::Activity(frame), aurore::TransitionAnimation::FADE);
}

} // namespace relay::ui
