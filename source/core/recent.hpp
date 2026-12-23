// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the last few titles that went in, for the strip on Install

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace relay::recent
{

struct Entry
{
    std::string name;   ///< the title as the card or the catalogue called it
    std::string titleId;
    uint64_t at = 0;    ///< seconds since the epoch
};

/// Newest first, at most six.
std::vector<Entry> all();
/// `name` goes to the front; the same title is not listed twice.
void remember(const std::string& name, const std::string& titleId = "");

/// "Some Game [0100ABCD12340000][v0][US].nsp" is "Some Game": what a person
/// calls the thing, out of the card's own naming.
std::string nameOfFile(const std::string& file);

} // namespace relay::recent
