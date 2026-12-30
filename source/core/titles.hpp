// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the installed applications, as the library tab shows them

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace relay::titles
{

struct Title
{
    uint64_t id = 0;
    std::string name;
    std::string author;
    std::string version;
    uint64_t size = 0;      ///< bytes on the card, 0 when it could not be read
    std::string iconPath;   ///< the icon, decoded to the card once and kept
    /// Whether this NAND has the title's entry at all. An emuMMC cloned from
    /// the console arrives with the other NAND's records too, and those are
    /// listed here so they can be told apart rather than deleted.
    bool here = true;

    /// "0100ABCD12340000": the title id as the console writes it.
    std::string hex() const;
};

/// "0100ABCD12340000", as the console writes an id and the card names files.
std::string hexOf(uint64_t id);

/// The three things that can be filed under a game: a game's own id ends in
/// 0000 (or 2000, 4000…), its update is that plus 0x800, and its add-ons are
/// numbered from 0x1000 above it.
enum class Part
{
    Game,
    Update,
    AddOn,
};
Part partOf(uint64_t id);
/// The game an id belongs to, whichever part of it the id is.
uint64_t baseOf(uint64_t id);
/// The title id a package's name carries in brackets, 0 when it has none.
uint64_t idInName(const std::string& file);

/// Every application on the console, by name. Blocking: run it off the frame.
std::vector<Title> applications();

/// A title's name alone, for the saves tab where the icon is not needed.
std::string nameOf(uint64_t id);

/// Starts an application.
bool launch(uint64_t id, std::string& error);

/// Writes the icon of `title` (taken from its control data) into the cache,
/// and returns the path; "" when the console gave none.
std::string cacheIcon(uint64_t id);

} // namespace relay::titles
