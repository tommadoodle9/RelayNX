// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the rows the tabs share, and the dialogs they open

#pragma once

#include <atomic>

#include <aurore.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace relay::ui
{

/// A line of a list: a title, what it is, and a value on the right.
struct Row
{
    std::string title;
    std::string detail;
    std::string badge;
    /// What the tab attached to this line: a position in its own vector
    int payload = -1;
    /// A line that opens a screen of its own: the chevron
    bool opens = false;
    /// A picture for the line, when it has one (an application's icon)
    std::string icon;
};

/// The rows of a tab, in the order it wants them, under section headers.
class ListSource : public aurore::RecyclerDataSource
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
    /// A section (the first one is made when there is none).
    int addSection(const std::string& title);
    void add(int section, Row row);

    int numberOfSections(aurore::RecyclerFrame* recycler) override;
    int numberOfRows(aurore::RecyclerFrame* recycler, int section) override;
    aurore::RecyclerCell* cellForRow(aurore::RecyclerFrame* recycler, aurore::IndexPath index) override;
    std::string titleForHeader(aurore::RecyclerFrame* recycler, int section) override;
    void didSelectRowAt(aurore::RecyclerFrame* recycler, aurore::IndexPath index) override;
};

/// An application in the library: its icon, its name, its version.
class TitleCell : public aurore::RecyclerCell
{
  public:
    TitleCell();

    void setTitleRow(const std::string& title, const std::string& detail, const std::string& badge, const std::string& iconPath);
    static aurore::RecyclerCell* create();

    bool setBoundText(const std::string& text) override;

  protected:
    std::string getDefaultAccessibilityLabel() override;

  private:
    aurore::Label* title  = nullptr;
    aurore::Label* detail = nullptr;
    aurore::Label* badge  = nullptr;
    aurore::Image* icon   = nullptr;
    std::string iconShown;
};

/// A tab's screen: a column that keeps its content clear of the rail.
///
/// Aurore lays a tab out beside its sidebar, but the default theme's sidebar
/// draws wider than the space the frame reserves for it, so a page that takes
/// the frame at its word slides under the rail. The page measures the rail
/// from its own siblings on the first layout and pads itself by what is left,
/// which holds as the theme, the text size or the screen change.
class Page : public aurore::Box
{
  public:
    Page();
    ~Page() override;

    void willAppear(bool resetState = false) override;

    void onLayout() override;

    /// For work started on another thread: the tab can be gone while the
    /// work is still running, and the tab frame deletes it when it is.
    std::shared_ptr<bool> token() const { return this->alive; }

  private:
    bool cleared = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

/// A list for `source`, with the cells the app registers on every list.
aurore::RecyclerFrame* makeList(ListSource* source);
/// The cells the app's lists ask for, registered once at start-up.
void registerCells();

/// A message with a "Close" button.
void notify(const std::string& title, const std::string& text);

/// A success, said and gone: a strip that needs no button.
void toast(const std::string& text);

/// A page's heading: its name large, a line under it in the console's voice.
aurore::View* pageHeader(const std::string& title, const std::string& detail);
/// A question with "Cancel" and `yes`.
void confirm(const std::string& title, const std::string& text, const std::string& yes, std::function<void()> onYes);
/// A dialog that stays open while work runs: give it a line as it moves, and
/// close() it when the work is done.
aurore::Dialog* working(const std::string& text);

/// A bar of one task, filled by how far that task is (0 to 1).
class Bar : public aurore::View
{
  public:
    Bar();
    void setFraction(float value);
    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override;

  private:
    float fraction = 0.0f;
};

/// The dialog for work that runs in stages — download, then take apart, then
/// install: one bar for the stage in hand, one for the whole of it.
class ProgressDialog : public aurore::Dialog
{
  public:
    explicit ProgressDialog(const std::string& title);

    /// A new stage, and the slice of the whole it covers (0 to 1 each).
    void setStage(const std::string& label, float from, float to);
    /// How far the stage in hand is.
    void setStageFraction(float value);
    /// A line under the bars: bytes, a filename, a count.
    void setDetail(const std::string& text);

    /// Whatever is running should stop when it next can: the download aborts,
    /// an install in progress is allowed to finish (half a title is worse).
    std::atomic<bool> cancelled { false };
    bool askedToStop = false;

  private:
    aurore::Label* stageLabel = nullptr;
    aurore::Label* detail     = nullptr;
    aurore::Label* overall    = nullptr;
    Bar* stageBar             = nullptr;
    Bar* overallBar           = nullptr;
    float from = 0.0f, to = 1.0f;
};
/// The console's password keyboard, for a sign-in.
void askPassword(const std::string& header, const std::string& sub, std::function<void(const std::string&)> onText);

/// The console's keyboard, for a URL or a folder.
void askText(const std::string& header, const std::string& sub, const std::string& initial,
    std::function<void(const std::string&)> onText);

/// Puts a screen of its own on the stack, over the tabs.
void pushScreen(aurore::View* content, const std::string& title);

/// Signs in to the site behind `base` — username, then the console's password
/// keyboard — and keeps the session for that site's sources. `done` hears
/// whether it took.
void signIn(const std::string& base,
    std::function<void(bool ok, const std::string& why, const std::string& cookie)> done = {});

/// Reads a package's index where it lives and shows what is inside it: the
/// first step of installing without writing it to the card.
void inspectRemote(const std::string& url);

/// Fetches `url` into the packages folder with a progress dialog, then says
/// where it landed and offers the hand-off to DBI, which installs it. `name`
/// is what the file is called on the card, when the URL does not carry one
/// (a catalogue route like `…/download/<id>/base`).
void download(const std::string& url, const std::string& name = "", uint64_t size = 0,
    std::function<void()> onDone = {});

} // namespace relay::ui
