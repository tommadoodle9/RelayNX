// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the tab screens, registered for the main screen's XML

#include "ui/activity/main_activity.hpp"

namespace relay::ui
{

void MainActivity::onContentAvailable()
{
    if (auto* tabs = dynamic_cast<aurore::TabFrame*>(this->getView("relay/tabs")))
        tabs->setKeepTabs(true);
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
