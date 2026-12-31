// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the console: what it says about itself, and whether what it holds
// is whole

#pragma once

#include <aurore.hpp>

#include "ui/cells.hpp"

namespace relay::ui
{

class ConsoleTab : public Page
{
  public:
    ConsoleTab();
    static aurore::View* create() { return new ConsoleTab(); }

  private:
    void reload();
    void choose(const Row& row);
    void check();
    void refile();
    void verify();
    void findUpdates();
    void checkForUpdate();

    ListSource source;
    RowList* list      = nullptr;
    PageHeader* header = nullptr;
    bool busy          = false;
};

} // namespace relay::ui
