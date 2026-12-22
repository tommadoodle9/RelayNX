// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the library: the applications on the console, started from here

#pragma once

#include <aurore.hpp>

#include "core/titles.hpp"
#include "ui/cells.hpp"

namespace relay::ui
{

class LibraryTab : public Page
{
  public:
    LibraryTab();
    static aurore::View* create() { return new LibraryTab(); }

  private:
    void reload();
    void choose(int index);
    void addRow(int section, size_t index);
    void clean();

    ListSource source;
    aurore::RecyclerFrame* list   = nullptr;
    aurore::Label* status         = nullptr;
    std::vector<titles::Title> items;
    bool loading = false;
};

} // namespace relay::ui
