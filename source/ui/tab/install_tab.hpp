// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — install: the packages on the card, and the hand-off that
// installs them (DBI is closed source; the loader's next-load environment is
// the whole of the interface, the one hbmenu itself uses)

#pragma once

#include <aurore.hpp>

#include "core/package.hpp"
#include "ui/cells.hpp"

namespace relay::ui
{

class InstallTab : public Page
{
  public:
    InstallTab();
    static aurore::View* create() { return new InstallTab(); }

  private:
    void reload();
    void choose(const Row& row);
    void handOff(const std::string& packagePath = "");
    /// A link the user pasted: a package to fetch, or a page of them to pick from
    void fromLink();
    /// Takes the compressed packages in the folder apart, one .nsp each
    void convert();
    /// Writes the packages on the card into the console
    void installHere();
    /// What a package's page says about it, and what can be done with it
    void openTitle(size_t index);
    /// The last few installs, as a strip under the heading
    void showRecent();
    /// `onDone` hears that the last package went in, for a page that was
    /// only there to offer it
    void runInstall(const std::vector<std::string>& targets, bool notify,
        std::function<void()> onDone = {});

    ListSource source;
    aurore::RecyclerFrame* list = nullptr;
    aurore::Label* status       = nullptr;
    aurore::View* empty          = nullptr;
    aurore::Box* recent          = nullptr;
    std::vector<package::Package> packages;
};

} // namespace relay::ui
