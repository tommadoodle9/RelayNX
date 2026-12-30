// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — files: the card, as folders and packages

#pragma once

#include <aurore.hpp>

#include "core/files.hpp"
#include "ui/cells.hpp"

namespace relay::ui
{

class FilesTab : public Page
{
  public:
    FilesTab();
    static aurore::View* create() { return new FilesTab(); }

  private:
    void open(const std::string& path);
    void reload();
    bool goUp();
    void choose(const Row& row);

    ListSource source;
    RowList* list      = nullptr;
    PageHeader* header = nullptr;
    std::string folder          = "sdmc:/";
    std::vector<files::Entry> entries;
    bool atRoot = true;
};

} // namespace relay::ui
