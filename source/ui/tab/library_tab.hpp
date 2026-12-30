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
    /// What was read, as covers and as rows
    void fill();
    void remove(const titles::Title& title);
    void choose(int index);
    void addRow(int section, size_t index);
    void clean();
    /// Covers, or the list with its sections and its clean-up
    void applyView();
    void toggleView();
    /// How many covers fit across, as the configuration remembers it
    void applyDensity();
    void toggleDensity();

    ListSource source;
    RowList* list      = nullptr;
    CoverGrid* grid    = nullptr;
    PageHeader* header = nullptr;
    Pill* toggle       = nullptr;
    Pill* density      = nullptr;
    std::vector<titles::Title> items;
    /// What each of them is, in a word and a colour, for the covers and rows
    std::vector<Verdict> verdicts;
    bool loading = false;
    bool covers  = true;
};

} // namespace relay::ui
