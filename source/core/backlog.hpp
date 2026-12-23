// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the backlog: packages seen in a catalogue and kept for later,
// so a browse is not a decision

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace relay::backlog
{

struct Item
{
    std::string title;
    std::string url;
    std::string filename;
    uint64_t size = 0;
};

/// What is kept, in the order it was added.
std::vector<Item> all();

bool contains(const std::string& url);
/// Added, or moved to the end if it was already there.
void add(const Item& item);
void remove(const std::string& url);

} // namespace relay::backlog
