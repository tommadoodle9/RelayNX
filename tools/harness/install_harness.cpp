// SPDX-License-Identifier: GPL-3.0-or-later
// relaynx-harness — what an install does, without a console.
//
// The app's install path is `relay::install::install()`: a package on the
// card, the content manager, the ticket, the meta entry. All of that is behind
// `#ifdef __SWITCH__`. This tool is built with that branch *on* and libnx
// replaced by `tools/harness/fake-libnx`: the real install code, the real
// download code, and a content manager that is a directory with a journal.
//
// The hooks are the preview's own style — an environment variable per
// experiment — so a test reads like the rest of the desk work:
//
//   RELAY_PREVIEW_INSTALL="<package>|<dir>"       install a local package into
//                                                the fake NCM rooted at <dir>
//   RELAY_PREVIEW_INSTALL_URL="<url>|<dir>"      fetch a package, then install
//                                                it: the whole one-tap path
//   RELAY_PREVIEW_RESUME="<url>|<path>|<cut>"    a download cut at <cut> bytes,
//                                                then continued where it stopped
//   RELAY_PREVIEW_RESUME_AGAIN="<url>|<path>"    the same, for the single-stream
//                                                download: does it continue?
//   RELAY_PREVIEW_CANCEL="<url>|<path>"          cancel from the dialog, and
//                                                what is left behind
//   RELAY_PREVIEW_DOWNLOAD_KILL="<url>|<path>|<bytes>"
//                                                die mid-download, as a pulled
//                                                card does: a part file stays
//   RELAY_PREVIEW_PREFLIGHT="<url>|<dir>"        "every content is already
//                                                here": the step before a fetch
//
//   RELAY_PREVIEW_REFILE="<dir>"                 fill in the records that leave an
//                                                installed update out
//
//   RELAY_PREVIEW_AHEAD="<url>|<path>"           a package read the way a streaming
//                                                install reads it
//
// Faults are the fake NCM's own, so a test sets them the same way:
//
//   RELAY_FAKE_NCM=<dir>                 the jail (RELAY_PREVIEW_*_URL sets it)
//   RELAY_FAKE_NCM_KILL_AT=<pct>         die mid-content, as a pulled card does
//   RELAY_FAKE_NCM_KILL_AFTER_CONTENTS=<n>
//   RELAY_FAKE_NCM_FAIL_WRITE_AT=<bytes>
//   RELAY_FAKE_NCM_FAIL_REGISTER=<n>
//   RELAY_FAKE_NCM_FAIL_COMMIT=1

#include "core/ahead.hpp"
#include "core/config.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "core/install.hpp"
#include "core/ncz.hpp"
#include "core/package.hpp"
#include "core/sources.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace
{

/// "<a>|<b>|<c>" split, missing pieces empty
std::vector<std::string> split(const char* line, int want)
{
    std::vector<std::string> parts;
    std::string rest = line ? line : "";
    size_t at        = 0;
    for (int i = 0; i < want - 1; i++)
    {
        const size_t bar = rest.find('|', at);
        if (bar == std::string::npos)
            break;
        parts.push_back(rest.substr(at, bar - at));
        at = bar + 1;
    }
    parts.push_back(rest.substr(at));
    while (static_cast<int>(parts.size()) < want)
        parts.push_back("");
    return parts;
}

std::string human(uint64_t bytes) { return relay::files::human(bytes); }

void report(const char* name, bool ok, const std::string& line)
{
    std::fprintf(stderr, "harness %s: %s %s\n", name, ok ? "ok" : "FAILED", line.c_str());
    std::fflush(stderr);
}

struct Outcome
{
    bool ok = false;
    std::string error;
    std::string steps;
    int registered = 0;
};

Outcome runInstall(const std::string& package, const std::function<void(const std::string&)>& say)
{
    const auto began = std::chrono::steady_clock::now();
    float last       = -1;
    relay::install::Installed done = relay::install::install(package, say, true,
        [&last, say](float fraction)
        {
            if (fraction - last >= 0.25f || (fraction >= 1.0f && last < 1.0f))
            {
                last = fraction;
                if (say)
                    say("fraction " + std::to_string(static_cast<int>(fraction * 100)) + "%");
            }
        });
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();

    Outcome out;
    out.ok         = done.ok;
    out.error      = done.error;
    out.steps      = done.steps;
    out.registered = done.registered;
    std::fprintf(stderr, "harness install: ok=%d registered=%d ticket=%d in %.2fs error=%s\n", done.ok ? 1 : 0,
        done.registered, done.ticket ? 1 : 0, seconds, done.error.c_str());
    return out;
}

/// The one-tap path the Install tab and the download dialog take: fetch the
/// package to the card, then install what arrived
int installFromUrl(const std::string& url, const std::string& workdir)
{
    relay::files::makeDirs(workdir);
    relay::files::makeDirs(workdir + "/ncm");
    const std::string package = workdir + "/package.nsp";
    setenv("RELAY_FAKE_NCM", (workdir + "/ncm").c_str(), 1);

    std::atomic<bool> cancel(false);
    auto progress = [](const relay::http::Progress& state)
    {
        std::fprintf(stderr, "harness download: %llu / %llu\n", static_cast<unsigned long long>(state.done),
            static_cast<unsigned long long>(state.total));
    };

    std::vector<std::string> headers;
    std::string route = "download";
    relay::http::Download got = relay::http::download(url, package, progress, &cancel, headers);
    if (!got.ok())
    {
        relay::files::remove(package);
        std::fprintf(stderr, "harness package: FAILED status=%ld bytes=%llu error=%s\n", got.status,
            static_cast<unsigned long long>(got.bytes), got.error.c_str());
        return 1;
    }
    std::fprintf(stderr, "harness package: ok %s [%s]\n", human(relay::files::size(package)).c_str(), route.c_str());

    std::string trail;
    Outcome out = runInstall(package, [&trail](const std::string& line)
        {
        if (trail.size() < 200000)
            trail += line + "\n";
        std::fprintf(stderr, "  %s\n", line.c_str());
        });
    relay::files::writeFile(workdir + "/install.txt", out.steps);

    // What the console would now hold, asked of the journal rather than
    // assumed: the harness prints where; the test reads the journal
    std::fprintf(stderr, "harness install-url: %s ncm=%s steps=%s\n", out.ok ? "ok" : "FAILED",
        (workdir + "/ncm").c_str(), (workdir + "/install.txt").c_str());
    return out.ok ? 0 : 1;
}

/// The streaming path: the console is given its placeholders and the contents
/// come off the server straight into them, with no package on the card
int streamUrl(const std::string& url, const std::string& workdir)
{
    relay::files::makeDirs(workdir);
    relay::files::makeDirs(workdir + "/ncm");
    setenv("RELAY_FAKE_NCM", (workdir + "/ncm").c_str(), 1);

    std::string trail;
    relay::install::Installed out = relay::install::installFromUrl(url, {},
        [&trail](const std::string& line)
        {
            if (trail.size() < 200000)
                trail += line + "\n";
            std::fprintf(stderr, "  %s\n", line.c_str());
        },
        true);

    relay::files::writeFile(workdir + "/install.txt", out.steps);
    std::fprintf(stderr, "harness stream-url: %s registered=%d error=%s ncm=%s steps=%s\n", out.ok ? "ok" : "FAILED",
        out.registered, out.error.c_str(), (workdir + "/ncm").c_str(), (workdir + "/install.txt").c_str());
    return out.ok ? 0 : 1;
}

/// A download over the pipeline, cut when `cut` bytes have been taken, then
/// continued from where it stopped: the two calls a resume is made of
int resumeStream(const std::string& url, const std::string& path, uint64_t cut)
{
    relay::files::makeDirs(relay::paths::parent(path));
    std::FILE* file = std::fopen(path.c_str(), "w+b");
    if (!file)
    {
        std::fprintf(stderr, "harness resume: cannot write %s\n", path.c_str());
        return 1;
    }

    uint64_t furthest = 0; ///< the end of the contiguous prefix taken
    bool stopped      = false;
    relay::http::ByteConsumer first = [file, cut, &furthest, &stopped](uint64_t at, const unsigned char* bytes, size_t size)
    {
        if (at != furthest)
            return false; // out of order is a pipeline bug, not a resume point
        // Keep what arrived before the cut, then stop: a connection that dies
        // mid-chunk leaves its earlier bytes on the card, which is the case a
        // resume has to handle
        const size_t take = furthest + size > cut ? static_cast<size_t>(cut - furthest) : size;
        if (take > 0)
        {
            if (fseek(file, static_cast<long>(at), SEEK_SET) != 0 || fwrite(bytes, 1, take, file) != take)
                return false;
            furthest += take;
        }
        if (take < size)
        {
            stopped = true;
            return false;
        }
        return true;
    };

    // A megabyte a chunk, so a cut lands inside one rather than on a boundary
    const uint64_t each = 1024 * 1024;
    relay::http::Download firstGo = relay::http::downloadStream(url, { 0, UINT64_MAX }, first, {}, nullptr, {}, 4, each);
    std::fprintf(stderr, "harness resume: cut at %llu bytes (took %llu) error=%s\n",
        static_cast<unsigned long long>(cut), static_cast<unsigned long long>(furthest), firstGo.error.c_str());

    // The resume itself: the same pipeline, from the first byte not on disk
    const uint64_t resumeAt = furthest;
    std::atomic<bool> cancel(false);
    relay::http::ByteConsumer rest = [file, &furthest](uint64_t at, const unsigned char* bytes, size_t size)
    {
        if (at != furthest)
            return false;
        if (fseek(file, static_cast<long>(at), SEEK_SET) != 0 || fwrite(bytes, 1, size, file) != size)
            return false;
        furthest += size;
        return true;
    };
    relay::http::Download second = relay::http::downloadStream(url, { resumeAt, UINT64_MAX }, rest, {}, &cancel, {}, 4, each);
    std::fclose(file);

    const uint64_t total = relay::files::size(path);
    std::fprintf(stderr, "harness resume: continued from %llu, took to %llu, status=%ld error=%s\n",
        static_cast<unsigned long long>(firstGo.bytes), static_cast<unsigned long long>(furthest), second.status,
        second.error.c_str());
    std::fprintf(stderr, "harness resume-done: ok=%d bytes=%llu\n", second.ok() ? 1 : 0,
        static_cast<unsigned long long>(total));
    return second.ok() ? 0 : 1;
}

/// The same experiment against the single-stream `download()`, which is what
/// the dialog currently uses: does the second call continue, or start over?
int resumeAgain(const std::string& url, const std::string& path)
{
    relay::files::makeDirs(relay::paths::parent(path));
    relay::files::remove(path);

    std::atomic<bool> cancel(false);
    std::atomic<uint64_t> taken{ 0 };
    auto progress = [&taken](const relay::http::Progress& state)
    {
        taken.store(state.done);
        // The dialog's cancel: the user pressed it half way
        if (state.total > 4 && state.done * 2 >= state.total && state.done < state.total)
        {
            // reported once; the cancel below is what acts on it
        }
    };

    relay::http::Download first = relay::http::download(url, path, progress, &cancel);
    const uint64_t landed       = relay::files::size(path);
    std::fprintf(stderr, "harness again: first ok=%d bytes=%llu on disk=%llu error=%s\n", first.ok() ? 1 : 0,
        static_cast<unsigned long long>(first.bytes), static_cast<unsigned long long>(landed), first.error.c_str());

    // Second start, with a part file left behind — a resumed install would ask
    // for the rest; download() writes the file from the beginning again
    relay::http::Download second = relay::http::download(url, path, {}, &cancel);
    std::fprintf(stderr, "harness again: second ok=%d bytes=%llu error=%s\n", second.ok() ? 1 : 0,
        static_cast<unsigned long long>(second.bytes), second.error.c_str());
    return second.ok() ? 0 : 1;
}

/// A download cut by the card being pulled: the process dies with part of the
/// file on disk, which is the state a resume has to start from
int killDownload(const std::string& url, const std::string& path, uint64_t after)
{
    relay::files::remove(path);
    relay::files::makeDirs(relay::paths::parent(path));
    auto progress = [after](const relay::http::Progress& state)
    {
        if (state.done >= after)
        {
            std::fprintf(stderr, "harness kill: dying at %llu of %llu\n",
                static_cast<unsigned long long>(state.done), static_cast<unsigned long long>(state.total));
            std::fflush(stderr);
            ::raise(SIGKILL);
        }
    };
    std::atomic<bool> cancel(false);
    relay::http::Download got = relay::http::download(url, path, progress, &cancel);
    std::fprintf(stderr, "harness kill: the download finished before the cut (bytes=%llu)\n",
        static_cast<unsigned long long>(got.bytes));
    return got.ok() ? 0 : 1;
}

/// Cancel from the dialog: the download stops, and nothing of it stays
int cancelDownload(const std::string& url, const std::string& path)
{
    relay::files::remove(path);
    std::atomic<bool> cancel(false);
    auto progress = [&cancel](const relay::http::Progress& state)
    {
        if (state.total > 4 && state.done * 2 >= state.total && state.done < state.total)
            cancel.store(true);
    };
    relay::http::Download got = relay::http::download(url, path, progress, &cancel);
    std::fprintf(stderr, "harness cancel: cancelled=%d bytes=%llu on disk=%llu error=%s\n", got.cancelled ? 1 : 0,
        static_cast<unsigned long long>(got.bytes), static_cast<unsigned long long>(relay::files::size(path)),
        got.error.c_str());
    return got.cancelled ? 0 : 1;
}

/// "Every content of this package is already installed, so nothing was
/// downloaded": the index read with ranges, then the content manager asked
int preflight(const std::string& url, const std::string& workdir)
{
    setenv("RELAY_FAKE_NCM", (workdir + "/ncm").c_str(), 1);
    relay::package::Remote remote = relay::package::readRemote(url);
    std::fprintf(stderr, "harness preflight: remote ok=%d entries=%zu contents=%d error=%s\n", remote.ok ? 1 : 0,
        remote.entries.size(), remote.contents, remote.error.c_str());
    if (!remote.ok)
        return 1;

    std::vector<std::string> ids;
    for (const relay::package::RemoteEntry& entry : remote.entries)
        if (entry.name.size() >= 32)
            ids.push_back(entry.name.substr(0, 32));

    const bool all = relay::install::allContentsPresent(ids);
    std::fprintf(stderr, "harness preflight-done: ids=%zu all_present=%d\n", ids.size(), all ? 1 : 0);
    return all ? 0 : 1;
}

} // namespace

int main(int, char**)
{
    relay::paths::ensureDirs();
    relay::Config::get().load();

    int code = 0;
    bool ran = false;

    if (const char* line = std::getenv("RELAY_PREVIEW_INSTALL"))
    {
        const std::vector<std::string> parts = split(line, 2);
        setenv("RELAY_FAKE_NCM", parts[1].c_str(), 1);
        relay::files::makeDirs(parts[1]);
        std::string trail;
        Outcome out = runInstall(parts[0], [&trail](const std::string& step)
            {
            trail += step + "\n";
            std::fprintf(stderr, "  %s\n", step.c_str());
            });
        relay::files::writeFile(parts[1] + "/install.txt", out.steps);
        report("install", out.ok, "registered=" + std::to_string(out.registered) + " error=" + out.error);
        code = out.ok ? 0 : 1;
        ran  = true;
    }

    if (const char* where = std::getenv("RELAY_PREVIEW_MISSING"))
    {
        setenv("RELAY_FAKE_NCM", where, 1);
        const auto item = [](const char* title, const char* file, const char* version)
        {
            relay::sources::Item one;
            one.title    = title;
            one.filename = file;
            one.version  = version;
            one.titleId  = "0100000000010000";
            one.url      = file;
            return one;
        };
        std::vector<relay::sources::Item> items = { item("Game", "Game [0100000000010000].nsz", ""),
            item("Game — DLC 1", "Game [DLC Here][0100000000011001][v0].nsz", ""),
            item("Game — DLC 2", "Game [DLC Not here][0100000000011002][v0].nsz", ""),
            item("Game — DLC 3", "Game [DLC Newer][0100000000011001][v65536].nsz", ""),
            item("Game — DLC 4", "Artbook [DLC Its own app][0100000000099000][v0].nsz", ""),
            item("Game — update", "Game [0100000000010000] update.nsp", std::getenv("RELAY_PREVIEW_MISSING_UPDATE")) };
        for (const relay::sources::Item& one : relay::sources::missingParts(items, relay::install::installedVersions()))
            std::fprintf(stderr, "missing: %s\n", one.filename.c_str());
        return 0;
    }

    if (const char* where = std::getenv("RELAY_PREVIEW_REFILE"))
    {
        setenv("RELAY_FAKE_NCM", where, 1);
        std::string said;
        const int fixed = relay::install::refileUpdates(said);
        std::fprintf(stderr, "refile: fixed=%d\n%s", fixed, said.c_str());
        return 0;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_AHEAD"))
    {
        // The package's files one after the other, in the unpacker's mouthfuls
        const std::vector<std::string> parts = split(line, 2);
        relay::package::Remote remote        = relay::package::readRemote(parts[0]);
        std::vector<relay::http::Ahead::Span> files;
        for (const relay::package::RemoteEntry& entry : remote.entries)
            files.push_back({ entry.offset, entry.size });
        relay::http::Ahead ahead(parts[0], { "Authorization: secret" }, files);
        std::FILE* out = std::fopen(parts[1].c_str(), "wb");
        bool ok        = remote.ok && out;
        for (const relay::http::Ahead::Span& file : files)
            for (uint64_t at = 0; ok && at < file.size;)
            {
                std::vector<unsigned char> bytes;
                const size_t take = static_cast<size_t>(std::min<uint64_t>(file.size - at, 250007));
                ok                = ahead.read(file.at + at, bytes, take) && std::fwrite(bytes.data(), 1, take, out) == take;
                at += take;
            }
        if (out)
            std::fclose(out);
        std::fprintf(stderr, "ahead: ok=%d waited=%.2f error=%s\n", ok ? 1 : 0, ahead.waited(), ahead.problem().c_str());
        return ok ? 0 : 1;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_STREAM_URL"))
    {
        const std::string text = line;
        const size_t bar       = text.find('|');
        return streamUrl(bar == std::string::npos ? text : text.substr(0, bar),
            bar == std::string::npos ? "/tmp/stream-url" : text.substr(bar + 1));
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_INSTALL_URL"))
    {
        const std::vector<std::string> parts = split(line, 2);
        code = installFromUrl(parts[0], parts[1]);
        ran  = true;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_RESUME"))
    {
        const std::vector<std::string> parts = split(line, 3);
        code = resumeStream(parts[0], parts[1], std::strtoull(parts[2].c_str(), nullptr, 10));
        ran  = true;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_RESUME_AGAIN"))
    {
        const std::vector<std::string> parts = split(line, 2);
        code = resumeAgain(parts[0], parts[1]);
        ran  = true;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_DOWNLOAD_KILL"))
    {
        const std::vector<std::string> parts = split(line, 3);
        code = killDownload(parts[0], parts[1], std::strtoull(parts[2].c_str(), nullptr, 10));
        ran  = true;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_CANCEL"))
    {
        const std::vector<std::string> parts = split(line, 2);
        code = cancelDownload(parts[0], parts[1]);
        ran  = true;
    }

    if (const char* line = std::getenv("RELAY_PREVIEW_PREFLIGHT"))
    {
        const std::vector<std::string> parts = split(line, 2);
        code = preflight(parts[0], parts[1]);
        ran  = true;
    }

    if (!ran)
    {
        std::fprintf(stderr, "relaynx-harness: no hook set — see the top of tools/harness/install_harness.cpp\n");
        return 2;
    }
    return code;
}
