// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the main screen: the tabs, and the application as a whole

#pragma once

#include <aurore.hpp>

#include "ui/tab/console_tab.hpp"
#include "ui/tab/files_tab.hpp"
#include "ui/tab/install_tab.hpp"
#include "ui/tab/library_tab.hpp"
#include "ui/tab/saves_tab.hpp"
#include "ui/tab/sources_tab.hpp"

namespace relay::ui
{

// A rail of tabs, the way the console lays one out: the tab on the left, its
// screen beside it, the footer's hints under it.
constexpr const char* MAIN_XML = R"xml(
    <aurore:AppletFrame footerHidden="false">
        <aurore:TabFrame id="relay/tabs" title="Relay NX">
            <aurore:Tab label="Install"><RelayInstallTab /></aurore:Tab>
            <aurore:Tab label="Library"><RelayLibraryTab /></aurore:Tab>
            <aurore:Tab label="Files"><RelayFilesTab /></aurore:Tab>
            <aurore:Tab label="Saves"><RelaySavesTab /></aurore:Tab>
            <aurore:Tab label="Console"><RelayConsoleTab /></aurore:Tab>
            <aurore:Separator />
            <aurore:Tab label="Sources"><RelaySourcesTab /></aurore:Tab>
        </aurore:TabFrame>
    </aurore:AppletFrame>
)xml";

/// The app's own mark, as its own resources carry it.
constexpr const char* MARK_PATH = "romfs:/img/relaynx_icon.jpg";
/// And the wide cover, drawn by tools/make_banner.py
constexpr const char* WIDE_PATH = "romfs:/img/banner.png";

class MainActivity : public aurore::Activity
{
  public:
    CONTENT_FROM_XML_STR(MAIN_XML);

    /// Each tab is built once and kept: switching back is instant, and a tab
    /// is never deleted while its reading of the console is still running.
    void onContentAvailable() override;
};

/// The mark, centred, while the app brings itself up: the first screen is
/// Relay NX's own rather than a black one.
class SplashActivity : public aurore::Activity
{
  public:
    SplashActivity();
};

/// The tab screens, for the XML above.
void registerViews();

} // namespace relay::ui
