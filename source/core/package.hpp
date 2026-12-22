// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the packages on the card, and the hand-off to DBI for installing
// them (DBI is closed source: the only way in is the loader's next-load
// environment, exactly as hbmenu hands an app to the next one)

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace relay::package
{

struct Package
{
    std::string path;
    std::string name;
    uint64_t size = 0;
    /// "NSP", "XCI", "NSZ", "NRO" or "" when the file does not say
    std::string kind;
    /// The files inside an NSP: its contents, its ticket, its certificate
    int contents = 0;
    bool ticket  = false;
    std::string error;
};

/// One file inside a package that is still on a server.
struct RemoteEntry
{
    std::string name;
    uint64_t offset = 0; ///< from the start of the file
    uint64_t size   = 0;
    /// The first four bytes: "NCA3" for a content, "NCZS"/"NCZ " for one that
    /// is still compressed (an NSZ), "" when they were not read
    std::string magic;
};

/// A package read where it lives: the index only, with range requests, so a
/// 20 GB title costs a few kilobytes to look inside. This is the first step
/// of installing without writing the package to the card.
struct Remote
{
    bool ok = false;
    std::string kind;  ///< NSP (also NSZ, which keeps the same index), XCI
    std::string error;
    std::vector<RemoteEntry> entries;
    int contents = 0;  ///< how many NCAs
    bool ticket  = false;
    uint64_t bytes = 0; ///< the package's size, when the server says
};

struct Converted
{
    bool ok = false;
    std::string path;   ///< the .nsp written
    std::string error;
    uint64_t bytes = 0;
    bool verified  = true; ///< every content's digest matched its name
};

/// Takes the `.nsz` at `path` apart into the `.nsp` it stands for: each
/// compressed content is decompressed and the package index is written again.
/// The contents' digests are checked against their names, which is the
/// format's own test that nothing was lost. Blocking.
Converted depack(const std::string& path, const std::function<void(const std::string&)>& progress = {},
    const std::function<void(float)>& fraction = {});

/// Reads the index of a package at `url`. Blocking.
Remote readRemote(const std::string& url, const std::vector<std::string>& headers = {});

/// Reads a package's own header: what it is, how much is in it. Blocking.
Package inspect(const std::string& path);
/// The packages in `folder`, by name.
std::vector<Package> scan(const std::string& folder);

} // namespace relay::package

namespace relay::dbi
{

/// Where the app looks for DBI unless the configuration says otherwise.
std::string defaultPath();

/// The dbi.nro on the card: the configured path first, then the places
/// DBI installs and hbmenu's own app folders. "" when it is nowhere.
std::string find();

/// A server DBI itself is configured with, from a dbi.locations file
struct Location
{
    std::string name;
    std::string url;
    /// DBI's own word for it: ApacheHTTP, GitHub, MTPStorage, Local
    std::string type;
};

/// The servers in DBI's own locations file: DBI browses these with its own
/// session, so a repo that cannot be listed from here can still be reached by
/// the app once DBI has it (docs/sources.md).
std::vector<Location> locations();

struct Handoff
{
    bool ok = false;
    std::string error;
};

/// Points the loader at `nroPath` for the next start and asks the app to
/// quit: hbmenu then starts DBI, which sees the card as it is. `argument`,
/// when it is not empty, is what the next app is started with (its argv),
/// for a build of DBI that takes the package to install that way.
Handoff chainload(const std::string& nroPath, const std::string& argument = "");

} // namespace relay::dbi
