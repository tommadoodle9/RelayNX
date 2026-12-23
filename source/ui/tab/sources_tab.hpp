// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — sources: the servers the app lists packages from

#pragma once

#include <aurore.hpp>

#include "core/config.hpp"
#include "ui/cells.hpp"

namespace relay::ui
{

class SourcesTab : public Page
{
  public:
    SourcesTab();
    static aurore::View* create() { return new SourcesTab(); }

  private:
    void reload();
    void choose(const Row& row);
    void openCatalog(size_t index);
    void addSource();

    ListSource source;
    aurore::RecyclerFrame* list = nullptr;
    aurore::Label* status       = nullptr;
    aurore::View* empty          = nullptr;
};

/// A source's listing, on a screen of its own: a configured source, or one
/// the user just pasted a link to.
aurore::View* catalogScreen(const Source& source);

} // namespace relay::ui
