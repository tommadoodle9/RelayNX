// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — save data: what an app has saved, backed up to the card

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace relay::saves
{

struct Save
{
    uint64_t titleId = 0;
    std::string name;
    uint64_t size = 0;   ///< the save's own size on the console
    bool account = true; ///< false for device saves, which need the console's owner
};

/// The saves on the console, by the name of their application. Blocking.
std::vector<Save> list();

struct Backup
{
    std::string titleId; ///< hex
    std::string folder;  ///< where on the card it lives
    std::string when;    ///< "2026-12-16 01:44"
    uint64_t size = 0;
};

/// The backups on the card.
std::vector<Backup> backups();

/// Copies a save off the console into a new folder under saves/.
bool backup(const Save& save, std::string& error, const std::function<void(const std::string&)>& progress = {});

/// Puts a backup back on the console, replacing what the app has saved.
bool restore(const Backup& backup, std::string& error, const std::function<void(const std::string&)>& progress = {});

} // namespace relay::saves
