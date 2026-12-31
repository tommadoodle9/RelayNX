// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the rows the tabs share, and the dialogs they open

#pragma once

#include <atomic>

#include <aurore.hpp>

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/sources.hpp"
#include "ui/rows.hpp"

namespace relay::ui
{

/// A message with a "Close" button.
void notify(const std::string& title, const std::string& text);

/// A success, said and gone: a strip that needs no button.
void toast(const std::string& text);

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

/// The art a title without a cover gets: its first letter on a tile of its
/// own colour, so a shelf of games is never a shelf of holes.
class LetterTile : public aurore::View
{
  public:
    explicit LetterTile(float radius = 14.0f);

    /// What the tile is for: the letter, and the colour it is drawn in, both
    /// come from the name.
    void set(const std::string& name);
    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override;

  private:
    std::string letter = "?";
    int shade          = 0;
    float radius       = 14.0f;
};

/// A ring filled by how far one task is (0 to 1), its share written in the
/// middle of it: how much is left, at a glance, in one place.
class Ring : public aurore::View
{
  public:
    Ring();
    void setFraction(float value);
    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override;

  private:
    float fraction = 0.0f;
};

/// The last thirty seconds of a transfer, one sample a second, newest at the
/// right: the one thing a single rate cannot say, which is whether it is
/// getting better or worse.
class Sparkline : public aurore::View
{
  public:
    Sparkline();
    /// A second's rate, kept in a window of thirty.
    void add(double bytesPerSecond);
    void clear();
    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override;

  private:
    std::deque<double> samples;
};

/// The dialog for work that runs in stages — download, then take apart, then
/// install: a ring for the stage in hand, a bar for the whole of it.
class ProgressDialog : public aurore::Dialog
{
  public:
    explicit ProgressDialog(const std::string& title);

    /// A new stage, and the slice of the whole it covers (0 to 1 each).
    void setStage(const std::string& label, float from, float to);
    /// How far the stage in hand is.
    void setStageFraction(float value);
    /// The bytes of the stage in hand: how many arrived, how many there are
    /// and how fast — what the rate, the time left and the last thirty
    /// seconds are read from. A stage that counts in contents rather than
    /// bytes leaves them as they were.
    void setTransfer(uint64_t done, uint64_t total, double rate);
    /// A line under the ring: bytes, a filename, a count.
    void setDetail(const std::string& text);

    /// Whatever is running should stop when it next can: the download aborts,
    /// an install in progress is allowed to finish (half a title is worse).
    /// The work holds its own copy of this, so it survives the dialog being
    /// put away — and the dialog writes into it, not into a flag of its own.
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    /// Whether the dialog is still on screen. The work checks it before it
    /// writes anything here: hidden, the job goes on without a dialog.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    bool askedToStop = false;

    ~ProgressDialog() override;

  private:
    aurore::Label* stageLabel = nullptr;
    aurore::Label* speed      = nullptr;
    aurore::Label* detail     = nullptr;
    aurore::Label* overall    = nullptr;
    Ring* ring                = nullptr;
    Sparkline* spark          = nullptr;
    Bar* overallBar           = nullptr;
    float from = 0.0f, to = 1.0f;

    /// When the strip last took a sample, so its thirty samples are thirty
    /// seconds and not thirty progress callbacks
    std::chrono::steady_clock::time_point sampledAt;
    bool sampled = false;
};
/// What the work says about itself, from its own thread: the job's own record,
/// which the rail's card reads from any tab, and the dialog while it is open.
void say(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, const std::string& line);
void sayStage(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, const std::string& label, float from,
    float to);
void sayProgress(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, float fraction);
void sayTransfer(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, uint64_t done, uint64_t total,
    double rate);

/// The job in hand, in the rail's foot: what is being installed, how far, and
/// how fast, on whatever tab is open. Pressing it goes to the job.
class JobCard : public aurore::Box
{
  public:
    JobCard();
    ~JobCard() override;
    /// What the job is doing now. Called each frame; it says nothing new
    /// unless there is something new to say.
    void refresh();
    /// Where it goes: the tab the job belongs to.
    std::function<void()> onOpen;

  private:
    aurore::Label* title = nullptr;
    aurore::Label* stage = nullptr;
    aurore::Label* facts = nullptr;
    Bar* bar             = nullptr;
    std::string titleShown;
    std::string stageShown;
    std::string factsShown;
    aurore::VoidEvent::Subscription eachFrame;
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

/// What a request to `url` proves itself with: the session kept for that site,
/// or the console's own device header where a site knows consoles by it.
std::vector<std::string> headersFor(const std::string& url);

/// Installs several packages one after the other, as one job with one dialog:
/// a game, its update and its add-ons. `onDone` is handed the ones that are
/// not in at the end, whether they failed or were never reached.
void installSet(const std::string& title, const std::vector<sources::Item>& parts,
    std::function<void(const std::vector<sources::Item>& left)> onDone = {});

} // namespace relay::ui
