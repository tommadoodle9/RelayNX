// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the shell: the app's colours and mark, the rail and its tabs

#include "ui/activity/main_activity.hpp"

#include <aurore/cadran/ui/cadran_frame.hpp>
#include <aurore/cadran/ui/cadran_kit.hpp>
#include <aurore/cadran/ui/hooks.hpp>
#include <aurore/cadran/ui/motion.hpp>
#include <aurore/cadran/ui/prefs.hpp>

#include <algorithm>

namespace relay::ui
{

namespace
{

/// The app's mark: a relay's ring, open on the right, and two chevrons
/// climbing through it. Drawn rather than loaded, so it is sharp at any size
/// and sits on any ground
void drawMark(NVGcontext* vg, float w, float h)
{
    const float side = std::min(w, h);
    const float cx   = w / 2.0f;
    const float cy   = h / 2.0f;
    const float r    = side * 0.40f;

    nvgSave(vg);
    nvgStrokeColor(vg, aurore::Application::getTheme()["aurore/accent"]);
    nvgStrokeWidth(vg, side * 0.11f);
    nvgLineCap(vg, NVG_BUTT);
    nvgLineJoin(vg, NVG_ROUND);

    nvgBeginPath(vg);
    nvgArc(vg, cx, cy, r, NVG_PI * 0.18f, NVG_PI * 1.70f, NVG_CW);
    nvgStroke(vg);

    for (const float lift : { -0.12f, 0.21f })
    {
        const float peak = cy + side * lift - side * 0.10f;
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - side * 0.21f, peak + side * 0.19f);
        nvgLineTo(vg, cx, peak);
        nvgLineTo(vg, cx + side * 0.21f, peak + side * 0.19f);
        nvgStroke(vg);
    }
    nvgRestore(vg);
}

class MarkView : public aurore::View
{
  public:
    explicit MarkView(float side)
    {
        this->setWidth(aurore::dp(side));
        this->setHeight(aurore::dp(side));
        this->setShrink(0);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style, aurore::FrameContext*) override
    {
        nvgSave(vg);
        nvgTranslate(vg, x, y);
        nvgGlobalAlpha(vg, this->getAlpha());
        drawMark(vg, width, height);
        nvgRestore(vg);
    }
};

/// What the window opens on: the mark and the name, over the first screen
/// while it fills in, then gone. A cover over the app rather than a screen
/// under it, so nothing is left behind for B to go back to
class Splash : public aurore::Box
{
  public:
    Splash()
        : aurore::Box(aurore::Axis::COLUMN)
    {
        this->setId("relay/splash");
        this->setPositionType(aurore::PositionType::ABSOLUTE);
        this->setPositionTop(0);
        this->setPositionLeft(0);
        this->setWidthPercentage(100);
        this->setHeightPercentage(100);
        this->setAlignItems(aurore::AlignItems::CENTER);
        this->setJustifyContent(aurore::JustifyContent::CENTER);
        this->setThemeColor("backgroundColor", "aurore/background");
        // It holds the focus while it is up: no ring showing through it, and
        // no press landing on a screen that cannot be seen yet
        this->setFocusable(true);
        this->setHideHighlight(true);
        this->addView(new MarkView(148));
        aurore::Label* name = cadran::kit::display("Relay NX", 40);
        name->setMarginTop(aurore::dp(26));
        this->addView(name);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height, aurore::Style style,
        aurore::FrameContext* ctx) override
    {
        if (!this->since)
            this->since = ::motion::now();
        const float past = static_cast<float>(::motion::now() - this->since);
        this->setAlpha(1.0f - ::motion::ease_out(std::clamp((past - HOLD) / FADE, 0.0f, 1.0f)));
        aurore::Box::draw(vg, x, y, width, height, style, ctx);
        if (past >= HOLD + FADE && !this->leaving)
        {
            this->leaving = true;
            aurore::sync([this]()
                {
                aurore::Box* frame = this->getParent();
                aurore::Application::giveFocus(frame->getView("relay/tabs"));
                frame->removeView(this); });
        }
    }

  private:
    static constexpr float HOLD = 900000.0f; ///< µs
    static constexpr float FADE = 260000.0f;
    aurore::Time since = 0;
    bool leaving       = false;
};

} // namespace

void dressShell()
{
    // One accent, the teal of the mark, for what is selected, focused and
    // filling; the three inks a state is said in. The light theme carries the
    // same hues as dark as they have to be to read on white
    const auto put = [](aurore::Theme& theme, bool night)
    {
        const NVGcolor accent = night ? nvgRGB(0x30, 0xD6, 0xB0) : nvgRGB(0x0D, 0x6B, 0x5A);
        for (const char* key : { "aurore/accent", "aurore/sidebar/active_item", "aurore/button/highlight_enabled_text",
                 "cadran/teal" })
            theme.addColor(key, accent);
        theme.addColor("relay/ok", night ? nvgRGB(0x3E, 0xD1, 0x8B) : nvgRGB(0x16, 0x73, 0x46));
        theme.addColor("relay/warn", night ? nvgRGB(0xE8, 0xB3, 0x4C) : nvgRGB(0x8A, 0x52, 0x00));
        theme.addColor("relay/bad", night ? nvgRGB(0xF0, 0x74, 0x6B) : nvgRGB(0xB7, 0x1C, 0x1C));
    };
    put(aurore::Theme::getDarkTheme(), true);
    put(aurore::Theme::getLightTheme(), false);

    ::ui::hooks::Hooks& hooks = ::ui::hooks::get();
    hooks.mark                = drawMark;
    hooks.version             = []() { return std::string(RELAYNX_VERSION); };
    hooks.is_release          = []() { return true; };
    // In the order of MAIN_XML, "" for the separator
    hooks.rail_icons = []()
    { return std::vector<std::string> { "download", "shelf", "folder", "save", "chip", "", "globe" }; };

    // The rail stays open: the names beside the icons are what a tab is found
    // by, and a page that shifts as the focus crosses into it is harder to read
    ::ui::prefs().rail = "open";
    cadran::apply_rail();
}

MainActivity::MainActivity(bool splash)
    : splash(splash)
{
}

void MainActivity::onContentAvailable()
{
    auto* tabs = dynamic_cast<aurore::TabFrame*>(this->getView("relay/tabs"));
    if (tabs)
        tabs->setKeepTabs(true);

    auto* frame = dynamic_cast<aurore::AppletFrame*>(this->getContentView());
    if (!frame)
        return;

    // The job in hand, in the foot of the rail: what is being installed and
    // how fast, on whatever tab is open, pressable to go to it
    auto* card   = new JobCard();
    card->setId("relay/job");
    card->onOpen = [tabs]()
    {
        if (tabs)
            tabs->focusTab(0);
    };
    card->setPositionType(aurore::PositionType::ABSOLUTE);
    card->setPositionLeft(aurore::dp(16));
    card->setPositionBottom(aurore::dp(88));
    frame->addView(card);

    if (this->splash)
    {
        auto* cover = new Splash();
        frame->addView(cover);
        frame->setLastFocusedView(cover);
    }
}

void registerViews()
{
    aurore::Application::registerXMLView("RelayInstallTab", InstallTab::create);
    aurore::Application::registerXMLView("RelayLibraryTab", LibraryTab::create);
    aurore::Application::registerXMLView("RelayFilesTab", FilesTab::create);
    aurore::Application::registerXMLView("RelaySavesTab", SavesTab::create);
    aurore::Application::registerXMLView("RelayConsoleTab", ConsoleTab::create);
    aurore::Application::registerXMLView("RelaySourcesTab", SourcesTab::create);
}

} // namespace relay::ui
