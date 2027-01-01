// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — installing a package ourselves.
//
// The console's own content manager takes a package in two halves: the content
// files, and one entry in the content meta database that names them and says
// what they are. DBI and the rest do the same thing; this is that step.
//
// The meta entry is normally read out of the `.cnmt.nca` inside the package,
// which is encrypted with the console's keys. Most packages also carry the
// same information as a plain `.cnmt.xml` beside it, and both agree on the
// content ids, the sizes and the SHA-256 of every content — which is the part
// this needs, and the part the converter has already verified.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace relay::install
{

struct Content
{
    std::string id;   ///< 32 hex digits
    uint64_t size = 0;
    std::string hash; ///< sha256 of the content, 64 hex digits
    uint8_t type  = 0; ///< NcmContentType
    uint8_t keyGeneration = 0;
    /// Where a split content sits in its sequence: 0 for the whole thing, 1..n
    /// for the parts of a title too big for one archive
    uint8_t idOffset = 0;
};

struct Meta
{
    bool ok = false;
    std::string error;
    uint64_t id = 0;
    uint32_t version = 0;
    /// 0x80 = Application, 0x81 = Patch, 0x82 = AddOnContent
    uint8_t type = 0;
    uint64_t patchId = 0;
    uint32_t requiredSystemVersion = 0;
    uint32_t requiredApplicationVersion = 0;
    std::string digest; ///< sha256 of the entry, 64 hex digits
    std::vector<Content> contents;
    /// Rows the package lists but does not carry (delta fragments), left out
    int deltaFragments = 0;
    /// The meta's own extended header, as the package writes it: copied rather
    /// than rebuilt, because every field in it is the package's own business
    std::vector<uint8_t> extendedHeader;
    /// And the data that follows the contents, for a patch
    std::vector<uint8_t> extendedData;
};

/// One file inside a package: its name, where its bytes start, and how many
/// there are — the index `listPackage` reads, in the shape everything past it
/// walks.
struct Entry
{
    std::string name;
    uint64_t at   = 0;
    uint64_t size = 0;
};

/// A package's index, and the only way to the bytes it names. Everything that
/// reads a package goes through `readAt`, so what carries it — a file on the
/// card, an index fetched over HTTP — is the caller's business, and the code
/// past this does not know the difference.
struct Source
{
    std::vector<Entry> entries;
    /// The bytes at an absolute offset in the package. `out` comes back with
    /// what was there, fewer than `length` when the package ends early, which
    /// is also what `false` says.
    std::function<bool(uint64_t at, std::vector<unsigned char>& out, size_t length)> readAt;
};

/// The package at `path` on the card, read the way `listPackage` reads it, with
/// a `readAt` over the open file. `error` carries the words a caller already
/// answers to.
bool openFile(const std::string& path, Source& source, std::string& error);

/// Reads the meta of the package at `path` — the plain `.cnmt.xml` when the
/// package carries one.
Meta readMeta(const std::string& path);

/// What the console itself says about a package's meta, and why, without
/// touching anything: the answer an install would work from.
std::string describeMeta(const std::string& path);

/// The same, read out of the package's own `.cnmt.nca` with the console's keys:
/// the archive carries the content list, each content's type included, so a
/// package without an XML is read exactly like one with.
Meta readMetaFromCnmt(const std::string& path, const std::string& keysPath);

/// The same meta through any source: a package that was fetched rather than
/// opened is read by the same words as one on the card, and nothing of it is
/// written to be read.
Meta readMetaFromCnmt(const Source& source, const std::string& keysPath);

struct Installed
{
    bool ok = false;
    std::string error;
    /// What the content manager said, step by step, for a failure to be
    /// readable rather than mysterious
    std::string steps;
    int registered = 0;
    bool ticket    = false;
};

struct Removed
{
    bool ok = false;
    std::string error;
    std::string steps;  ///< what the console answered, step by step
    int contents = 0;   ///< content files deleted
};

/// Takes a title back out: the application record, then the meta entry, then
/// its contents — the reverse of installing it, and the thing that has to
/// exist before anything is installed. The card is always cleaned; the
/// console's own memory only when `internal` is set, which is how the games an
/// emuMMC was cloned with get cleared out.
Removed remove(uint64_t titleId, const std::function<void(const std::string&)>& progress = {},
    bool internal = false);

/// The same for every title the console knows about, in one pass.
Removed removeAll(const std::function<void(const std::string&)>& progress = {}, bool internal = false);

/// The entry the content manager keeps for a title: its header, the type's own
/// extended header, then one 24-byte info per content — the meta's own content
/// first, since it is the lowest type. Built without the console, so the shape
/// can be checked against a real entry without one.
std::vector<unsigned char> metaBlob(const Meta& meta);

/// form this file builds them — the console's own entry beside the shape an
/// install has to produce. Reading only, whatever the title is.
std::string describeEntry(uint64_t titleId);

/// Writes a package into the console: every content registered with the
/// content manager, then the meta entry committed, which is the moment the
/// title exists. `path` is an `.nsp` on the card.
/// `notify` pushes the application record, which is what makes the title show
/// up without a reboot. The console builds the same records itself at boot, so
/// an install can leave it out and let the console do it.
/// Deletes application records that have no application behind them. An
/// add-on filed as an app leaves a nameless tile on the home menu: it cannot be
/// opened and nothing in the console's own menus explains it. Returns how many
/// were taken out; `report` names them.
int repairRecords(std::string& report);

/// Every game installed here with its update and its add-ons, each by its own
/// title id, and its version. A game card is not installed.
std::map<uint64_t, uint32_t> installedVersions();

/// Files again every game whose record leaves out an update or an add-on that
/// is installed or names a part somewhere it is not (a game card, say), and brings down a launch version nothing here can meet.
/// Returns how many records were filled in; `report` says what was found.
int refileUpdates(std::string& report);

/// Writes what the console believes about every title it lists — the entries
/// by type and their versions — into `out`. Read when a game insists on an
/// update that was just installed.
int dumpLibrary(std::string& out);

/// What the console says about itself, a line at a time: firmware, storage,
/// network. Fast enough to ask every time the screen is drawn.
std::string consoleSummary();

/// The last few crash reports Atmosphère left on the card, in short form.
std::string crashReports();

/// Looks for the states that stop a title starting � records with no
/// application behind them, applications whose contents are missing from the
/// card � and repairs the ones that can be repaired. `problems` counts what it
/// found.
std::string checkConsole(int& problems);

/// Re-reads every installed title's contents and says which are missing.
/// The whole library, so it takes a few seconds.
std::string verifyConsole(int& problems);

/// True when every one of these content ids is already on the card: a package
/// whose contents are all present has nothing to download, whatever its name
bool allContentsPresent(const std::vector<std::string>& ids);

Installed install(const std::string& path, const std::function<void(const std::string&)>& progress = {},
    bool notify = true, const std::function<void(float)>& fraction = {}, const Source* given = nullptr);

/// Installs a package that is still on a server: the index is read over HTTP,
/// the content meta comes out of it, and every content is streamed into the
/// console as it arrives. Nothing of the package is written to the card, so
/// there is no "unpacking" step after the download: it is the install.
/// `transfer` hears once a second how much of the package has been used, of how
/// much, and how many bytes a second that is lately.
Installed installFromUrl(const std::string& url, const std::vector<std::string>& headers,
    const std::function<void(const std::string&)>& progress = {}, bool notify = true,
    const std::function<void(uint64_t done, uint64_t total, double rate)>& transfer = {});

} // namespace relay::install
