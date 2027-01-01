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
#include "core/titles.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <map>
#include <set>
#include <thread>

namespace relay::ui
{

namespace kit = cadran::kit;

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
    const NVGcolor track = ctx->theme["cadran/track"];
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

LetterTile::LetterTile(float radius)
    : radius(radius)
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
    const float radius = aurore::dp(this->radius);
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

    const NVGcolor track = ctx->theme["cadran/track"];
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
    nvgFontSize(vg, radius * 0.62f);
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
            // Everything goes in the box the dialog is given: what is added to
            // the dialog afterwards lands under its buttons
            auto* box = new aurore::Box(aurore::Axis::COLUMN);
            box->setId("relay/progress");
            box->setAlignItems(aurore::AlignItems::STRETCH);
            box->setPadding(aurore::dp(28), aurore::dp(32), aurore::dp(24), aurore::dp(32));
            aurore::Label* heading = kit::display(title, 24);
            heading->setSingleLine(true);
            box->addView(heading);
            return box;
        }())
{
    auto* content = static_cast<aurore::Box*>(this->getView("relay/progress"));

    // The ring, and beside it what is happening: the stage, how fast and how
    // long it has left, and the bytes
    auto* row = new aurore::Box(aurore::Axis::ROW);
    row->setGap(aurore::dp(28));
    row->setMarginTop(aurore::dp(22));
    row->setAlignItems(aurore::AlignItems::CENTER);

    this->ring = new Ring();
    row->addView(this->ring);

    auto* words = new aurore::Box(aurore::Axis::COLUMN);
    words->setGrow(1);
    words->setWidth(0);
    words->setGap(aurore::dp(6));
    this->stageLabel = kit::label("", 20, "cadran/text");
    this->stageLabel->setSingleLine(true);
    words->addView(this->stageLabel);
    this->speed = kit::label("", 18, "aurore/accent");
    this->speed->setSingleLine(true);
    words->addView(this->speed);
    this->detail = kit::label("", 16, "cadran/text2");
    words->addView(this->detail);
    row->addView(words);
    content->addView(row);

    // The last thirty seconds: whether it is getting better or worse
    this->spark = new Sparkline();
    this->spark->setMarginTop(aurore::dp(20));
    content->addView(this->spark);

    // The whole of the job, said only when the stage in hand is a part of it
    this->overall = kit::label("", 15, "cadran/text2");
    this->overall->setMarginTop(aurore::dp(18));
    this->overall->setVisibility(aurore::Visibility::GONE);
    content->addView(this->overall);
    this->overallBar = new Bar();
    this->overallBar->setMarginTop(aurore::dp(8));
    this->overallBar->setVisibility(aurore::Visibility::GONE);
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
                this->detail->setText("Press Cancel again to stop. What is already going in is finished first.");
            return;
        }

        this->cancel->store(true);
        if (this->detail)
            this->detail->setText("Stopping as soon as it can…");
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

    const aurore::Visibility parts = from > 0.0f || to < 1.0f ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE;
    this->overall->setVisibility(parts);
    this->overallBar->setVisibility(parts);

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
        std::snprintf(line, sizeof(line), "%d%% of everything", static_cast<int>(whole * 100.0f));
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
    onFrame(dialog, alive, [line](ProgressDialog& view) { view.setDetail(line); });
}

void sayStage(ProgressDialog* dialog, const std::shared_ptr<bool>& alive, const std::string& label, float from,
    float to)
{
    relay::job::staged(label);
    onFrame(dialog, alive, [label, from, to](ProgressDialog& view) { view.setStage(label, from, to); });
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
    this->setCornerRadius(aurore::dp(16));
    this->setHighlightCornerRadius(aurore::dp(16));
    this->setHideHighlightBackground(true);
    this->setWidth(aurore::dp(208));
    this->setFocusable(true);
    this->setVisibility(aurore::Visibility::GONE);
    this->setThemeColor("backgroundColor", "cadran/surf2");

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
    this->addGestureRecognizer(new aurore::TapGestureRecognizer(this));

    // Hidden, it is not drawn and hears of no frame: it asks for them itself
    this->eachFrame = aurore::Application::getPostFrameEvent()->subscribe([this]() { this->refresh(); });
}

JobCard::~JobCard()
{
    aurore::Application::getPostFrameEvent()->unsubscribe(this->eachFrame);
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

/// The game a file belongs to, as its cover is kept: by the id in its name
std::string coverIdOf(const std::string& file)
{
    const uint64_t id = titles::idInName(file);
    return id == 0 ? std::string() : titles::hexOf(titles::baseOf(id));
}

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
    sayStage(dialog, alive, "Unpacking", 0.55f, 0.75f);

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
            sayStage(dialog, alive, "Unpacking", 0.55f, 0.75f);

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
                relay::recent::remember(relay::recent::nameOfFile(path), coverIdOf(path));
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
    if (const std::string clock = console::clockProblem(); !clock.empty() && url.compare(0, 6, "https:") == 0)
    {
        notify("The console's clock is wrong", clock);
        return;
    }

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
    const std::vector<std::string> base = headersFor(url);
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
                        [dialog, alive](uint64_t got, uint64_t total, double rate)
                        { sayTransfer(dialog, alive, got, total, rate); });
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
                    relay::recent::remember(relay::recent::nameOfFile(name), coverIdOf(name));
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

            auto source = std::make_unique<ListSource>();
            std::string header = std::to_string(remote.entries.size()) + " files";
            if (remote.bytes > 0)
                header += "  ·  " + files::human(remote.bytes);

            int section = source->addSection(header);
            for (const package::RemoteEntry& entry : remote.entries)
            {
                const std::string kind = relay::paths::extension(entry.name);
                Row row;
                row.title  = entry.name;
                row.badge  = files::human(entry.size);
                row.detail = kind == "nca" || kind == "ncz" ? "Game data"
                             : kind == "tik"                ? "The right to play it"
                             : kind == "cert"               ? "Who signed that right"
                                                            : "About the package";
                row.glyph  = kind == "tik" ? "key" : kind == "cert" ? "shield" : kind == "xml" ? "info" : "file";
                source->add(section, row);
            }

            aurore::Logger::info("package read: {} files, {} contents", static_cast<int>(remote.entries.size()),
                remote.contents);
            auto* page = new aurore::Box(aurore::Axis::COLUMN);
            page->setGrow(1);
            auto* list = new RowList(source.get());
            list->own(std::move(source));
            list->reloadData();
            page->addView(list);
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

std::vector<std::string> headersFor(const std::string& url)
{
    std::vector<std::string> headers = storedAuthorization(url);
    if (headers.empty())
        if (const std::string device = console::deviceHeaderFor(relay::http::host(url)); !device.empty())
            headers.push_back(device);
    return headers;
}

void installSet(const std::string& title, const std::vector<sources::Item>& parts,
    std::function<void(const std::vector<sources::Item>& left)> onDone)
{
    if (parts.empty())
        return;
    if (const std::string clock = console::clockProblem(); !clock.empty())
    {
        notify("The console's clock is wrong", clock);
        return;
    }

    auto* dialog = new ProgressDialog(title);
    dialog->open();

    const std::shared_ptr<bool> alive               = dialog->alive;
    const std::shared_ptr<std::atomic<bool>> cancel = dialog->cancel;
    relay::job::started(title);

    aurore::async([parts, dialog, alive, cancel, onDone]()
        {
        relay::app::keepAwake(true);
        std::vector<sources::Item> left;
        std::string failures;
        std::string trail;
        std::set<std::string> seen;    // the titles tried so far
        std::set<std::string> missing; // the ones whose first part failed
        bool cutOff  = false;          // the site itself is out of reach
        bool limited = false;          // or has had enough of us for now

        const auto says = [](const std::string& error, std::initializer_list<const char*> words)
        {
            return std::any_of(words.begin(), words.end(),
                [&error](const char* word) { return error.find(word) != std::string::npos; });
        };

        for (size_t i = 0; i < parts.size(); i++)
        {
            const sources::Item& part = parts[i];
            if (cutOff || cancel->load())
            {
                left.push_back(part);
                continue;
            }

            const float each = 1.0f / static_cast<float>(parts.size());
            sayStage(dialog, alive, part.title + "  ·  " + std::to_string(i + 1) + " of " + std::to_string(parts.size()),
                each * static_cast<float>(i), each * static_cast<float>(i + 1));

            // An update or an add-on has nothing to go on without its game
            if (!part.titleId.empty() && missing.contains(part.titleId))
            {
                failures += part.title + ": skipped, since the game did not go in\n";
                left.push_back(part);
                continue;
            }

            // A site that drops a range gets one more go after a breath. One
            // that says it is asked too often is left alone for a while, which
            // a long list of games will meet sooner or later
            install::Installed made;
            for (int attempt = 0; attempt < 4 && !cancel->load(); attempt++)
            {
                made = install::installFromUrl(part.url, headersFor(part.url),
                    [dialog, alive](const std::string& line) { say(dialog, alive, line); }, true,
                    [dialog, alive](uint64_t got, uint64_t total, double rate)
                    { sayTransfer(dialog, alive, got, total, rate); });
                trail += part.title + ": " + (made.ok ? "ok" : made.error) + "\n" + made.steps + "\n";

                const bool busy = says(made.error, { "429", "Too Many Requests" });
                if (made.ok || attempt == (busy ? 3 : 1))
                    break;
                const int wait = busy ? 30 * (attempt + 1) : 3;
                for (int second = wait; second > 0 && !cancel->load(); second--)
                {
                    say(dialog, alive, (busy ? "The site asked for a pause. Trying again in " : "That did not work. Trying again in ") +
                                           std::to_string(second) + " s");
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
            }

            // Kept as it goes: a list this long is worth reading even when
            // the app did not live to finish it
            files::writeFile(paths::join(paths::logsDir(), "set.txt"), trail);

            const bool leads = part.titleId.empty() || seen.insert(part.titleId).second;
            if (made.ok)
            {
                recent::remember(recent::nameOfFile(part.filename), coverIdOf(part.filename));
                continue;
            }
            left.push_back(part);
            failures += part.title + ": " + (made.error.empty() ? "stopped" : made.error) + "\n";
            if (leads && !part.titleId.empty() && !sources::isUpdate(part) && !sources::isAddOn(part))
                missing.insert(part.titleId);
            // Still asked to wait after several minutes: every game after this
            // one would only be another request it does not want
            limited = says(made.error, { "429", "Too Many Requests" });
            cutOff  = limited || says(made.error, { "certificate", "resolve host", "Couldn't connect", "Could not connect" });
        }
        relay::app::keepAwake(false);
        relay::job::finished();

        aurore::sync([dialog, alive, cancel, cutOff, limited, failures, left, total = parts.size(), onDone]()
            {
            if (*alive)
            {
                *alive = false;
                dialog->close();
            }
            const std::string done = std::to_string(total - left.size()) + " of " + std::to_string(total);
            if (limited)
                notify("The site has asked for a break",
                    "It says there have been too many downloads for now, so Relay NX stopped, with " + done +
                        " installed. Whatever was selected still is. Leave it a few hours before trying again.");
            else if (cutOff)
                notify("The site could not be reached", "Stopped there, with " + done + " installed.\n\n" + failures);
            else if (cancel->load())
                toast("Stopped, with " + done + " installed");
            else if (!failures.empty())
                notify("Some of it did not go in", failures + "\n" + done + " installed.");
            else
                toast("Everything is installed");
            if (onDone)
                onDone(left); }); });
}

} // namespace relay::ui
