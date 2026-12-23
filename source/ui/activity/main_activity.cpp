// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the tab screens, registered for the main screen's XML

#include "ui/activity/main_activity.hpp"

namespace relay::ui
{

namespace
{

/// The app's mark at the head of the rail, in place of the frame's generic
/// glyph, and the title beside it. Cadran dresses the main frame itself the
/// first time it takes the focus, so this goes in behind it rather than first
void dressHeader(aurore::AppletFrame* frame)
{
    if (!frame || frame->getView("relay/mark"))
        return;

    auto* title       = frame->getView("aurore/applet_frame/title_label");
    aurore::Box* left = title ? dynamic_cast<aurore::Box*>(title->getParent()) : nullptr;
    if (!left)
        return;

    if (aurore::View* glyph = frame->getView("cadran_mark"))
        glyph->setVisibility(aurore::Visibility::GONE);

    auto* mark = new aurore::Image();
    mark->setId("relay/mark");
    mark->setImageFromFile(MARK_PATH);
    mark->setWidth(aurore::dp(34));
    mark->setHeight(aurore::dp(34));
    mark->setCornerRadius(aurore::dp(9));
    mark->setMarginRight(aurore::dp(12));

    // Before the title, which stays last in the box
    left->addView(mark, left->getChildren().size() - 1);
}

/// The main frame is the one holding the rail: a page pushed over it has an
/// applet frame too, and none of its own business here
bool holdsRail(aurore::AppletFrame* frame)
{
    return frame && frame->getView("aurore/tab_frame/sidebar");
}

void markMainFrame(aurore::View* focused)
{
    if (!focused)
        return;
    while (focused->hasParent())
        focused = focused->getParent();

    auto* frame = dynamic_cast<aurore::AppletFrame*>(focused);
    if (holdsRail(frame) && !frame->getView("relay/mark") && frame->getView("cadran_mark"))
        dressHeader(frame);
}

} // namespace

void MainActivity::onContentAvailable()
{
    if (auto* tabs = dynamic_cast<aurore::TabFrame*>(this->getView("relay/tabs")))
        tabs->setKeepTabs(true);

    static bool watching = false;
    if (!watching)
    {
        watching = true;
        aurore::Application::getGlobalFocusChangeEvent()->subscribe(markMainFrame);
    }

    // The job in hand, in the foot of the rail: what is being installed and
    // how fast, on whatever tab is open, pressable to go to it
    if (auto* frame = dynamic_cast<aurore::AppletFrame*>(this->getContentView()))
    {
        auto* card = new JobCard();
        card->setId("relay/job");
        card->onOpen = [this]()
        {
            if (auto* tabs = dynamic_cast<aurore::TabFrame*>(this->getView("relay/tabs")))
                tabs->focusTab(0);
        };
        card->setPositionType(aurore::PositionType::ABSOLUTE);
        card->setPositionLeft(aurore::dp(8));
        card->setPositionBottom(aurore::dp(76));
        frame->addView(card);

        aurore::Application::getPostFrameEvent()->subscribe([frame]()
            {
            if (auto* found = dynamic_cast<JobCard*>(frame->getView("relay/job")))
                found->refresh(); });
    }
}

SplashActivity::SplashActivity()
    : aurore::Activity(new aurore::AppletFrame())
{
    auto* frame = dynamic_cast<aurore::AppletFrame*>(this->getContentView());
    if (!frame)
        return;
    frame->setHeaderVisibility(aurore::Visibility::GONE);
    frame->setFooterVisibility(aurore::Visibility::GONE);

    auto* column = new aurore::Box(aurore::Axis::COLUMN);
    column->setGrow(1);
    column->setAlignItems(aurore::AlignItems::CENTER);
    column->setJustifyContent(aurore::JustifyContent::CENTER);

    // The app's own wide cover: the mark and the name together, as the
    // repository's front page has them
    auto* cover = new aurore::Image();
    cover->setImageFromFile(WIDE_PATH);
    cover->setWidth(aurore::dp(880));
    cover->setHeight(aurore::dp(293));
    cover->setCornerRadius(aurore::dp(18));
    column->addView(cover);

    auto* note = new aurore::Label();
    note->setText("Getting the console ready…");
    note->setFontSize(19);
    note->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
    note->setMarginTop(aurore::dp(10));
    NVGcolor quiet = aurore::Application::getTheme().getColor("aurore/text");
    quiet.a        = 0.7f;
    note->setTextColor(quiet);
    column->addView(note);

    frame->pushContentView(column);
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
