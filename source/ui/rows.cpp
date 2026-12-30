// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the furniture every tab is made of

#include "ui/rows.hpp"

#include "core/config.hpp"
#include "core/covers.hpp"
#include "core/files.hpp"
#include "ui/cells.hpp"

#include <aurore/cadran/ui/cadran_kit.hpp>
#include <aurore/cadran/ui/cadran_list.hpp>

#include <algorithm>
#include <cmath>

namespace relay::ui
{

namespace kit = cadran::kit;

namespace
{

constexpr float SIDE        = 28.0f; ///< from the page's edge to its content
constexpr float ROW_HEIGHT  = 72.0f;
constexpr float ROW_LEAD    = 44.0f; ///< the picture or icon at a line's head
constexpr float ROW_INSET   = 18.0f;
constexpr float CARD_RADIUS = 18.0f;

constexpr float TILE_PAD   = 8.0f;  ///< the room the focus ring has round a cover
constexpr float TILE_WORDS = 48.0f; ///< the name and the line under it
constexpr float GRID_SPACE = 6.0f;

/// How many lines are made at once, and how many screens ahead of the scroll
constexpr size_t BATCH = 30;

/// One line of a card. Each draws its own slice of the card behind it, so the
/// lines stay direct neighbours and the focus walks them one by one
class RowView : public aurore::Box
{
  public:
    RowView(const Row& row, bool first, bool last)
        : aurore::Box(aurore::Axis::ROW), first(first), last(last)
    {
        this->setHeight(aurore::dp(ROW_HEIGHT));
        this->setShrink(0);
        this->setAlignItems(aurore::AlignItems::CENTER);
        this->setPadding(0, aurore::dp(ROW_INSET), 0, aurore::dp(ROW_INSET));
        this->setFocusable(true);
        this->setHideHighlightBackground(true);
        this->setHighlightCornerRadius(aurore::dp(CARD_RADIUS - 2));
        this->setAccessibilityRole(aurore::AccessibilityRole::CELL);

        if (aurore::View* lead = this->makeLead(row))
        {
            lead->setMarginRight(aurore::dp(16));
            this->addView(lead);
            this->textAt = ROW_INSET + ROW_LEAD + 16.0f;
        }
        else
            this->textAt = ROW_INSET;

        auto* words = new aurore::Box(aurore::Axis::COLUMN);
        words->setGrow(1);
        words->setWidth(0);
        words->setGap(aurore::dp(3));
        aurore::Label* title = kit::label(row.title, 19, "cadran/text");
        title->setSingleLine(true);
        words->addView(title);
        if (!row.detail.empty())
        {
            aurore::Label* detail = kit::label(row.detail, 15, "cadran/text2");
            detail->setSingleLine(true);
            words->addView(detail);
        }
        this->addView(words);

        if (!row.badge.empty())
        {
            aurore::Label* badge = kit::label(row.badge, 15, inkOf(row.tone));
            badge->setSingleLine(true);
            badge->setShrink(0);
            badge->setMarginLeft(aurore::dp(18));
            this->addView(badge);
        }
        if (row.opens)
        {
            aurore::View* chevron = kit::icon("chevron-right", 18, "cadran/text3");
            chevron->setMarginLeft(aurore::dp(12));
            this->addView(chevron);
        }
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override
    {
        const float radius = aurore::dp(CARD_RADIUS);
        const float top    = this->first ? radius : 0.0f;
        const float foot   = this->last ? radius : 0.0f;

        nvgBeginPath(vg);
        nvgRoundedRectVarying(vg, x, y, width, height, top, top, foot, foot);
        nvgFillColor(vg, this->a(ctx->theme["cadran/surf"]));
        nvgFill(vg);

        if (!this->last)
        {
            const float from = x + aurore::dp(this->textAt);
            nvgBeginPath(vg);
            nvgRect(vg, from, y + height - 1.0f, x + width - aurore::dp(ROW_INSET) - from, 1.0f);
            nvgFillColor(vg, this->a(ctx->theme["cadran/line"]));
            nvgFill(vg);
        }

        aurore::Box::draw(vg, x, y, width, height, style, ctx);
    }

  private:
    aurore::View* makeLead(const Row& row)
    {
        if (!row.thumb.empty() || !row.icon.empty())
        {
            auto* art = new CoverArt(10.0f);
            art->setWidth(aurore::dp(ROW_LEAD));
            art->setHeight(aurore::dp(ROW_LEAD));
            art->setShrink(0);
            if (!row.icon.empty())
                art->showFile(row.icon, row.title);
            else
                art->showTitle(row.thumb, row.title);
            return art;
        }
        if (row.glyph.empty())
            return nullptr;

        const bool bad = row.tone == Tone::Bad;
        auto* square   = new aurore::Box(aurore::Axis::ROW);
        square->setWidth(aurore::dp(ROW_LEAD));
        square->setHeight(aurore::dp(ROW_LEAD));
        square->setShrink(0);
        square->setCornerRadius(aurore::dp(12));
        square->setAlignItems(aurore::AlignItems::CENTER);
        square->setJustifyContent(aurore::JustifyContent::CENTER);
        square->setThemeColor("backgroundColor", bad ? "cadran/coral_soft" : "cadran/teal_soft");
        square->addView(kit::icon(row.glyph.c_str(), 22, bad ? "cadran/coral" : "cadran/teal"));
        return square;
    }

    bool first;
    bool last;
    float textAt = 0.0f;
};

aurore::View* makeNote(const Row& row)
{
    kit::Empty empty = kit::empty(row.glyph.empty() ? "info" : row.glyph.c_str());
    empty.title->setText(row.title);
    empty.text->setText(row.detail);
    empty.box->setShrink(0);
    return empty.box;
}

} // namespace

const char* inkOf(Tone tone)
{
    switch (tone)
    {
        case Tone::Ok:
            return "relay/ok";
        case Tone::Warn:
            return "relay/warn";
        case Tone::Bad:
            return "relay/bad";
        case Tone::None:
            break;
    }
    return "cadran/text2";
}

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
    section = std::max(section, 0);
    while (static_cast<size_t>(section) >= this->sections.size())
        this->sections.push_back({ "", {} });
    this->sections[static_cast<size_t>(section)].rows.push_back(std::move(row));
}

RowList::RowList(ListSource* source)
    : source(source)
{
    this->setGrow(1);
    this->setScrollingBehavior(aurore::ScrollingBehavior::CENTERED);
    this->column = new aurore::Box(aurore::Axis::COLUMN);
    this->column->setPadding(aurore::dp(4), aurore::dp(SIDE), aurore::dp(28), aurore::dp(SIDE));
    this->setContentView(this->column);
}

void RowList::own(std::unique_ptr<ListSource> source)
{
    this->owned  = std::move(source);
    this->source = this->owned.get();
}

int RowList::focusedPlace()
{
    for (aurore::View* view = aurore::Application::getCurrentFocus(); view;
         view = view->hasParent() ? view->getParent() : nullptr)
        for (size_t i = 0; i < this->views.size(); i++)
            if (this->views[i] == view)
                return static_cast<int>(i);
    return -1;
}

const Row* RowList::focusedRow()
{
    const int at = this->focusedPlace();
    if (at < 0 || this->places[static_cast<size_t>(at)].row < 0)
        return nullptr;
    const Place place = this->places[static_cast<size_t>(at)];
    return &this->source->sections[static_cast<size_t>(place.section)].rows[static_cast<size_t>(place.row)];
}

void RowList::reloadData()
{
    const int focused = this->focusedPlace();

    this->column->clearViews();
    this->views.clear();
    this->places.clear();
    for (size_t s = 0; s < this->source->sections.size(); s++)
    {
        const ListSource::Section& section = this->source->sections[s];
        if (section.rows.empty())
            continue;
        if (!section.title.empty())
            this->places.push_back({ static_cast<int>(s), -1 });
        for (size_t r = 0; r < section.rows.size(); r++)
            this->places.push_back({ static_cast<int>(s), static_cast<int>(r) });
    }

    this->grow(std::max(BATCH, static_cast<size_t>(std::max(focused, 0)) + BATCH));

    if (focused < 0)
    {
        this->setContentOffsetY(0, false);
        return;
    }

    // The line that had the focus is on its way out: its successor takes it,
    // or the nearest one before it when the list got shorter
    const int last = static_cast<int>(this->views.size()) - 1;
    for (int i = std::min(focused, last); i <= last; i++)
        if (this->views[static_cast<size_t>(i)]->isFocusable())
        {
            aurore::Application::giveFocus(this->views[static_cast<size_t>(i)]);
            return;
        }
    for (int i = std::min(focused, last); i >= 0; i--)
        if (this->views[static_cast<size_t>(i)]->isFocusable())
        {
            aurore::Application::giveFocus(this->views[static_cast<size_t>(i)]);
            return;
        }
}

void RowList::grow(size_t until)
{
    until = std::min(until, this->places.size());
    for (size_t i = this->views.size(); i < until; i++)
    {
        const Place place                  = this->places[i];
        const ListSource::Section& section = this->source->sections[static_cast<size_t>(place.section)];

        aurore::View* view = nullptr;
        if (place.row < 0)
        {
            auto* title = new aurore::Label();
            kit::set_kicker(title, section.title);
            title->setSingleLine(true);
            title->setMargins(aurore::dp(i == 0 ? 4 : 26), 0, aurore::dp(10), aurore::dp(6));
            title->setShrink(0);
            view = title;
        }
        else
        {
            const Row& row = section.rows[static_cast<size_t>(place.row)];
            if (row.note)
                view = makeNote(row);
            else
            {
                const auto joins = [&section](int at)
                { return at >= 0 && at < static_cast<int>(section.rows.size()) && !section.rows[static_cast<size_t>(at)].note; };
                view = new RowView(row, !joins(place.row - 1), !joins(place.row + 1));
                view->registerClickAction([this, row](aurore::View*)
                    {
                    // By value: what is run may fill the list again
                    const auto select = this->source->onSelect;
                    const Row pressed = row;
                    if (select)
                        select(pressed);
                    return true; });
                view->addGestureRecognizer(new aurore::TapGestureRecognizer(view));
            }
        }
        this->column->addView(view);
        this->views.push_back(view);
    }
}

void RowList::frame(aurore::FrameContext* ctx)
{
    if (this->views.size() < this->places.size() &&
        this->getContentOffsetY() + this->getHeight() * 3.0f > this->column->getHeight())
        this->grow(this->views.size() + BATCH);
    aurore::ScrollingFrame::frame(ctx);
}

RowList* makeList(ListSource* source)
{
    return new RowList(source);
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

PageHeader::PageHeader(const std::string& title, const std::string& detail)
    : aurore::Box(aurore::Axis::ROW)
{
    this->setAlignItems(aurore::AlignItems::CENTER);
    this->setShrink(0);
    this->setPadding(aurore::dp(18), aurore::dp(SIDE), aurore::dp(14), aurore::dp(SIDE));

    auto* words = new aurore::Box(aurore::Axis::COLUMN);
    words->setGrow(1);
    words->setWidth(0);
    words->setGap(aurore::dp(4));
    aurore::Label* heading = kit::display(title, 30);
    heading->setSingleLine(true);
    words->addView(heading);
    this->detail = kit::label(detail, 16, "cadran/text2");
    this->detail->setSingleLine(true);
    words->addView(this->detail);
    this->addView(words);

    this->actions = new aurore::Box(aurore::Axis::ROW);
    this->actions->setAlignItems(aurore::AlignItems::CENTER);
    this->actions->setGap(aurore::dp(10));
    this->actions->setShrink(0);
    this->actions->setMarginLeft(aurore::dp(20));
    this->addView(this->actions);
}

void PageHeader::setDetail(const std::string& text)
{
    this->detail->setText(text);
}

void PageHeader::addAction(aurore::View* view)
{
    this->actions->addView(view);
}

Pill::Pill(const std::string& icon, const std::string& text, std::function<void()> run, bool primary)
    : aurore::Box(aurore::Axis::ROW)
{
    this->setAlignItems(aurore::AlignItems::CENTER);
    this->setJustifyContent(aurore::JustifyContent::CENTER);
    this->setHeight(aurore::dp(44));
    this->setPadding(0, aurore::dp(18), 0, aurore::dp(icon.empty() ? 18 : 14));
    this->setCornerRadius(aurore::dp(22));
    this->setHighlightCornerRadius(aurore::dp(22));
    this->setHideHighlightBackground(true);
    this->setFocusable(true);
    this->setShrink(0);
    this->setAccessibilityRole(aurore::AccessibilityRole::BUTTON);
    this->setThemeColor("backgroundColor", primary ? "cadran/teal_fill" : "cadran/surf2");

    const char* ink = primary ? "cadran/navy" : "cadran/text";
    if (!icon.empty())
    {
        aurore::View* glyph = kit::icon(icon.c_str(), 18, ink);
        glyph->setMarginRight(aurore::dp(8));
        this->addView(glyph);
    }
    this->label = kit::label(text, 17, ink);
    this->label->setSingleLine(true);
    this->label->setShrink(0);
    this->addView(this->label);

    this->registerClickAction([run = std::move(run)](aurore::View*)
        {
        run();
        return true; });
    this->addGestureRecognizer(new aurore::TapGestureRecognizer(this));
}

void Pill::setText(const std::string& text)
{
    this->label->setText(text);
}

CoverArt::CoverArt(float radius)
    : aurore::Box(aurore::Axis::COLUMN)
{
    this->setAlignItems(aurore::AlignItems::STRETCH);

    this->picture = new aurore::Image();
    this->picture->setScalingType(aurore::ImageScalingType::FILL);
    this->picture->setCornerRadius(aurore::dp(radius));
    this->picture->setGrow(1);
    this->picture->setHeight(0);
    this->picture->setVisibility(aurore::Visibility::GONE);
    this->addView(this->picture);

    this->letter = new LetterTile(radius);
    this->addView(this->letter);
}

CoverArt::~CoverArt()
{
    (*this->turn)++;
}

void CoverArt::showLetter(const std::string& name)
{
    static_cast<LetterTile*>(this->letter)->set(name);
    this->letter->setVisibility(aurore::Visibility::VISIBLE);
    this->picture->setVisibility(aurore::Visibility::GONE);
}

void CoverArt::showPixels(const std::vector<unsigned char>& pixels)
{
    if (pixels.size() < static_cast<size_t>(covers::SIZE) * covers::SIZE * 4)
        return;
    this->picture->setImageFromRGBA(pixels.data(), covers::SIZE, covers::SIZE);
    this->picture->setVisibility(aurore::Visibility::VISIBLE);
    this->letter->setVisibility(aurore::Visibility::GONE);
}

void CoverArt::showFile(const std::string& path, const std::string& name)
{
    if (path.empty())
    {
        this->shown.clear();
        this->showLetter(name);
        return;
    }
    if (this->shown == path)
        return;
    (*this->turn)++;
    this->shown = path;
    this->picture->setImageFromFileAsync(path);
    this->picture->setVisibility(aurore::Visibility::VISIBLE);
    this->letter->setVisibility(aurore::Visibility::GONE);
}

void CoverArt::showTitle(const std::string& titleId, const std::string& name, const std::string& art)
{
    if (this->shown == titleId && !titleId.empty())
        return;
    this->shown = titleId;
    this->showLetter(name);
    if (titleId.empty())
        return;

    // An installed title has its own icon on the card already
    const std::string icon = paths::join(paths::iconsDir(), titleId + ".jpg");
    if (!covers::ready(titleId) && files::exists(icon))
    {
        this->showFile(icon, name);
        this->shown = titleId;
        return;
    }

    // Read, or fetched, and decoded off the frame, on the thread kept for
    // pictures: a page of covers read in the frame it appears in stutters into
    // view, and one queued behind an install waits for the install. Skipped
    // when the tile has moved on to another title by the time its turn comes
    const std::string url = art.empty() ? covers::artFor(titleId) : art;
    const int mine        = ++*this->turn;
    aurore::Threading::asyncDecode([this, turn = this->turn, mine, titleId, url]()
        {
        if (*turn != mine)
            return;
        std::vector<unsigned char> pixels;
        const bool kept = covers::ready(titleId) && covers::read(titleId, pixels);
        if (!kept && !covers::load(titleId, url, pixels))
            return;
        aurore::sync([this, turn, mine, pixels = std::move(pixels)]()
            {
            if (*turn == mine)
                this->showPixels(pixels); }); });
}

void CoverArt::clear()
{
    (*this->turn)++;
    this->shown.clear();
    this->picture->clear();
    this->showLetter("");
}

CoverTile::CoverTile()
{
    this->setAxis(aurore::Axis::COLUMN);
    this->setAlignItems(aurore::AlignItems::STRETCH);
    this->setPadding(aurore::dp(TILE_PAD));
    this->setCornerRadius(aurore::dp(20));
    this->setHighlightCornerRadius(aurore::dp(20));
    this->setHideHighlightBackground(true);

    this->cover = new CoverArt(14.0f);
    this->cover->setGrow(1);
    this->addView(this->cover);

    this->name = kit::label("", 16, "cadran/text");
    this->name->setSingleLine(true);
    this->name->setMargins(aurore::dp(10), aurore::dp(4), 0, aurore::dp(4));
    this->addView(this->name);

    this->state = kit::label("", 14, "cadran/text2");
    this->state->setSingleLine(true);
    this->state->setMargins(aurore::dp(3), aurore::dp(4), aurore::dp(4), aurore::dp(4));
    this->addView(this->state);

    this->tick = new aurore::Box(aurore::Axis::ROW);
    this->tick->setPositionType(aurore::PositionType::ABSOLUTE);
    this->tick->setPositionTop(aurore::dp(TILE_PAD + 8));
    this->tick->setPositionRight(aurore::dp(TILE_PAD + 8));
    this->tick->setWidth(aurore::dp(34));
    this->tick->setHeight(aurore::dp(34));
    this->tick->setCornerRadius(aurore::dp(17));
    this->tick->setAlignItems(aurore::AlignItems::CENTER);
    this->tick->setJustifyContent(aurore::JustifyContent::CENTER);
    this->tick->setThemeColor("backgroundColor", "cadran/teal_fill");
    this->tick->addView(kit::icon("check", 20, "cadran/navy"));
    this->tick->setVisibility(aurore::Visibility::GONE);
    this->addView(this->tick);

    // As on the home menu: what the stick is on comes forward a little
    this->setTransition("scale 120ms ease-out");
    this->setStateStyle(aurore::StyleState::FOCUS, "scale", "1.04");
}

void CoverTile::say(const std::string& name, const std::string& line, Tone tone)
{
    this->name->setText(name);
    this->state->setText(line);
    this->state->setThemeColor("textColor", inkOf(tone));
}

void CoverTile::setPicked(bool picked)
{
    this->picked = picked;
    this->tick->setVisibility(picked ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
}

void CoverTile::draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
    aurore::FrameContext* ctx)
{
    if (this->picked)
    {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, aurore::dp(20));
        nvgFillColor(vg, this->a(ctx->theme["cadran/surf2"]));
        nvgFill(vg);
    }
    aurore::RecyclingGridItem::draw(vg, x, y, width, height, style, ctx);
}

void CoverTile::cacheForReuse()
{
    this->cover->clear();
}

CoverGrid::CoverGrid(int span)
    : span(span)
{
    this->setGrow(1);
    this->setSpanCount(span);
    this->setItemSpace(aurore::dp(GRID_SPACE));
    this->setPadding(aurore::dp(4), aurore::dp(SIDE - TILE_PAD), aurore::dp(24), aurore::dp(SIDE - TILE_PAD));
}

void CoverGrid::setSpan(int span)
{
    if (this->span == span)
        return;
    this->span = span;
    this->setSpanCount(span);
    this->fit();
}

void CoverGrid::fit()
{
    const float across = this->getWidth() - 2.0f * aurore::dp(SIDE - TILE_PAD) - aurore::dp(GRID_SPACE) * (this->span - 1);
    const float cover  = across / static_cast<float>(this->span) - 2.0f * aurore::dp(TILE_PAD);
    const float height = std::floor(cover + 2.0f * aurore::dp(TILE_PAD) + aurore::dp(TILE_WORDS));
    if (cover <= 1.0f || std::abs(height - this->tileHeight) < 1.0f)
        return;
    this->tileHeight = height;
    this->setItemHeight(height);
}

void CoverGrid::onLayout()
{
    aurore::RecyclingGrid::onLayout();
    this->fit();
}

} // namespace relay::ui
