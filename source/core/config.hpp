// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — where the app keeps its files, and the sources it reads them from

#pragma once

#include <string>
#include <vector>

namespace relay
{

/// A place Relay NX can list packages from: an HTTP(S) server, ours or
/// someone else's. `adapter` picks how its listing is read (docs/sources.md).
struct Source
{
    std::string name;
    std::string url;
    std::string adapter = "auto"; // auto, index-json or html-links
    /// Headers every request to this source carries, for a server that wants
    /// a token: "Authorization: Bearer …"
    std::vector<std::string> headers;
    /// The name to ask the server as, for a backend that only answers the
    /// installer it was written for
    std::string userAgent;
};

struct Config
{
    std::vector<Source> sources;
    /// Where downloads land, and where the app looks for packages
    std::string downloadDir;
    /// DBI, the installer Relay NX hands large installs to
    std::string dbiPath;
    /// Start DBI with the package path as its argument, for a build that
    /// takes it (docs/sources.md)
    bool dbiPassPath = false;
    /// Whether Relay NX writes titles into the console at all. The reader that
    /// makes it safe — the package's own content meta, decrypted from its key
    /// dump — is verified against a real package before this is on.
    bool installEnabled = true;
    /// The look: "system", "light" or "dark", handed to Cadran at start-up
    std::string theme = "dark";
    /// How tightly the library's covers sit: "comfortable" (the default) or
    /// "compact", which fits two more across
    std::string gridDensity = "comfortable";
    /// Keeps a compressed content that failed its digest check on the card, so
    /// the file itself can be looked at. Off unless the config asks for it
    bool keepFailed = false;

    static Config& get();

    void load();
    void save() const;

  private:
    void addDefaults();
};

namespace paths
{
/// sdmc:/switch/relaynx (a folder beside the app on this machine when built
/// for the desktop, so the previews and the tests have somewhere to write)
std::string appDir();
std::string configFile();
std::string downloadsDir();

/// The console's key dump, from whichever of the usual places it is in.
std::string keysFile();
std::string savesDir();
std::string cacheDir();
std::string logsDir();
std::string iconsDir();
std::string tempDir();

/// Makes the folders above exist, when the filesystem is there.
void ensureDirs();

/// Joins a folder and an entry ("sdmc:/a" + "b" = "sdmc:/a/b").
std::string join(const std::string& folder, const std::string& entry);
/// The folder holding `path` ("sdmc:/a/b" = "sdmc:/a"), "" at the root.
std::string parent(const std::string& path);
/// The last part of `path` ("sdmc:/a/b.nsp" = "b.nsp").
std::string filename(const std::string& path);
/// The extension of `path` without its dot, in lower case ("nsp").
std::string extension(const std::string& path);
/// The path with `/` for the console's own sdmc: paths, as the UI shows them.
std::string display(const std::string& path);
} // namespace paths

} // namespace relay
