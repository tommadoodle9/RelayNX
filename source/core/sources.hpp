// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — source adapters: how a server's listing becomes a list of
// packages (docs/sources.md)

#pragma once

#include "core/config.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace relay::sources
{

/// One package a source offers.
struct Item
{
    std::string title;
    std::string url;      ///< absolute, ready to fetch
    std::string filename;
    uint64_t size = 0;    ///< 0 when the source does not say
    std::string version;
    std::string art;     ///< a cover picture, absolute, when the source has one
    std::string titleId; ///< the console's title id, when the source names it
};

struct Catalog
{
    std::string sourceName;
    std::vector<Item> items;
    std::string error;
    std::string adapter; ///< the adapter that answered: index-json, html-links
    int titles = 0;      ///< how many games the page held (a catalogue pages by game)
};

/// What to ask a source for: a page of its listing, and what to look for in
/// it when the server can search (a catalogue of 2115 titles needs it).
struct Query
{
    std::string search;
    int offset = 0;
    int limit  = 100;
};

/// Reads a source's listing. Blocking: run it off the frame.
Catalog fetch(const Source& source, const Query& query = {});

/// A catalogue's every page in one list, sorted by title: a service that
/// pages 20 at a time and ignores sorting needs one order for the whole
/// library, not one per page. Kept on the card for a day, so the second open
/// is instant; `refresh` fetches it again. `progress` gets the page number and
/// the titles gathered so far. Blocking: run it off the frame.
Catalog catalogue(const Source& source, bool refresh,
    const std::function<void(int page, size_t titles)>& progress = {});

struct SignIn
{
    bool ok = false;
    std::string error;
    /// The header to keep: "Authorization: Bearer <token>"
    std::string authorization;
};

/// Signs in to the site behind `base` with a plain form POST (the site's own
/// /en/login), leaving the session in the cookie jar every request shares.
/// Blocking: run it off the frame.
SignIn signIn(const std::string& base, const std::string& username, const std::string& password);

/// Whether a source is a catalogue read whole by `catalogue()`, rather than a
/// listing that answers in one request.
bool isCatalogue(const Source& source);

/// Which part of a game a catalogue's item is.
bool isUpdate(const Item& item);
bool isAddOn(const Item& item);
/// "Cuphead [DLC The Delicious Last Course][0100…].nsz" is what is between the
/// brackets, after DLC; "" when the name does not say.
std::string addOnName(const std::string& file);

/// The updates and add-ons a catalogue has for installed games that are not
/// installed, or are older here. `installed` is install::installedVersions().
std::vector<Item> missingParts(const std::vector<Item>& items, const std::map<uint64_t, uint32_t>& installed);

/// The extensions the app treats as a package to download.
bool isPackage(const std::string& filename);

} // namespace relay::sources
