// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the furniture every tab is made of: its heading, its rows, and
// the pills that act on them

#pragma once

#include <aurore.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace relay::ui
{

/// What a line is worth, in colour: on the card and fine, something newer,
/// or something wrong.
enum class Tone
{
    None,
    Ok,
    Warn,
    Bad,
};

/// The theme key a tone is written in.
const char* inkOf(Tone tone);

/// What a thing is, in a line and a colour: the state its badge says.
struct Verdict
{
    Tone tone = Tone::Ok;
    std::string badge;
};

/// A line of a list: a picture or an icon, a title over what it is, and its
/// state on the right.
struct Row
{
    std::string title;
    std::string detail;
    std::string badge;
    /// What the tab attached to this line: a position in its own vector
    int payload = -1;
    /// A line that opens something: the chevron
    bool opens = false;
    /// One of Cadran's icons, for a line that is a thing to do
    std::string glyph;
    /// A picture on the card, for a line that is an application
    std::string icon;
    /// A title id whose cover heads the line; its letter until there is one
    std::string thumb;
    /// The colour of its badge: the state of the thing the line names
    Tone tone = Tone::None;
    /// Not a line but a card that says why there are none, and what to do
    bool note = false;
};

/// The rows of a tab, in the order it wants them, under section titles.
class ListSource
{
  public:
    struct Section
    {
        std::string title;
        std::vector<Row> rows;
    };

    std::vector<Section> sections;
    /// The line pressed, as it was given.
    std::function<void(const Row&)> onSelect;

    void clear();
    int addSection(const std::string& title);
    void add(int section, Row row);
};

/// The rows of a ListSource, drawn as the console's settings are: a title,
/// then a card with its lines in it.
///
/// Every line is a view of its own in one column, so each can be reached from
/// its neighbour. Lines past the first screens are made as the focus nears
/// them, which keeps a folder of a thousand files as quick to open as one of
/// ten.
class RowList : public aurore::ScrollingFrame
{
  public:
    explicit RowList(ListSource* source);

    /// The source changed: the lines are made again, and the focus stays on
    /// the line it was on, or the nearest one left.
    void reloadData();

    /// The line the focus is on, nullptr when it is elsewhere.
    const Row* focusedRow();

    /// For a list that is the only owner of what it shows.
    void own(std::unique_ptr<ListSource> source);

    void frame(aurore::FrameContext* ctx) override;

  private:
    struct Place
    {
        int section = 0;
        int row     = 0; ///< -1 for the section's title
    };

    void grow(size_t until);
    int focusedPlace();

    ListSource* source = nullptr;
    std::unique_ptr<ListSource> owned;
    aurore::Box* column = nullptr;
    std::vector<Place> places;
    std::vector<aurore::View*> views; ///< one per place made so far
};

RowList* makeList(ListSource* source);

/// A tab's screen: a column that fills what the rail leaves.
class Page : public aurore::Box
{
  public:
    Page();
    ~Page() override;

    /// For work started on another thread: the tab can be gone while the
    /// work is still running, and the tab frame deletes it when it is.
    std::shared_ptr<bool> token() const { return this->alive; }

  private:
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

/// A page's heading: its name, one line under it that says how things stand,
/// and room on the right for what can be done with the whole page.
class PageHeader : public aurore::Box
{
  public:
    PageHeader(const std::string& title, const std::string& detail);
    void setDetail(const std::string& text);
    void addAction(aurore::View* view);

  private:
    aurore::Label* detail = nullptr;
    aurore::Box* actions  = nullptr;
};

/// A small rounded button: an icon, a word. `primary` is the one a page
/// expects to be pressed.
class Pill : public aurore::Box
{
  public:
    Pill(const std::string& icon, const std::string& text, std::function<void()> run, bool primary = false);
    void setText(const std::string& text);

  private:
    aurore::Label* label = nullptr;
};

/// A picture of a title: its cover, read from the card or fetched once, and
/// its first letter on a tile of its own colour until there is one.
class CoverArt : public aurore::Box
{
  public:
    explicit CoverArt(float radius = 10.0f);
    ~CoverArt() override;

    /// `titleId` as the console writes it; `art` an address to fetch from
    /// when the card has nothing, "" for the one a catalogue gave.
    void showTitle(const std::string& titleId, const std::string& name, const std::string& art = "");
    /// A picture file on the card.
    void showFile(const std::string& path, const std::string& name);
    void clear();

  private:
    void showLetter(const std::string& name);
    void showPixels(const std::vector<unsigned char>& pixels);

    aurore::Image* picture = nullptr;
    aurore::View* letter   = nullptr;
    std::string shown;
    /// Which title the picture is for: work under way for an older one stops
    std::shared_ptr<std::atomic<int>> turn = std::make_shared<std::atomic<int>>(0);
};

/// A title on a shelf: its cover, its name, and a line that says its state.
class CoverTile : public aurore::RecyclingGridItem
{
  public:
    CoverTile();
    CoverArt* art() { return this->cover; }
    void say(const std::string& name, const std::string& line, Tone tone);
    /// Ticked: one of several to act on together.
    void setPicked(bool picked);
    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override;
    void cacheForReuse() override;

  private:
    CoverArt* cover      = nullptr;
    aurore::Label* name  = nullptr;
    aurore::Label* state = nullptr;
    aurore::Box* tick    = nullptr;
    bool picked          = false;
};

/// A shelf of square covers, as many across as asked, each tile as tall as
/// its cover and the two lines under it need.
class CoverGrid : public aurore::RecyclingGrid
{
  public:
    explicit CoverGrid(int span);
    void setSpan(int span);
    void onLayout() override;

  private:
    void fit();
    int span         = 5;
    float tileHeight = 0.0f;
};

} // namespace relay::ui
