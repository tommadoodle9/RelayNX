// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — saves: what the console has, what the card holds

#pragma once

#include <aurore.hpp>

#include "core/saves.hpp"
#include "ui/cells.hpp"

namespace relay::ui
{

class SavesTab : public Page
{
  public:
    SavesTab();
    static aurore::View* create() { return new SavesTab(); }

  private:
    void reload();
    void choose(const Row& row);

    ListSource source;
    aurore::RecyclerFrame* list = nullptr;
    aurore::Label* status       = nullptr;
    std::vector<saves::Save> onConsole;
    std::vector<saves::Backup> onCard;
    bool busy = false;
};

} // namespace relay::ui
