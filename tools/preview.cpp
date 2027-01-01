// SPDX-License-Identifier: GPL-3.0-or-later
// relaynx-preview — the app's screens drawn offscreen to PNGs, by Aurore's
// test harness, so the interface can be looked at without a console:
//
//   relaynx-preview [output folder]      (docs/img by default)
//
// Needs a desktop build: scripts/preview.sh does it on a Linux box.

#include <aurore.hpp>
#include <aurore/test/harness.hpp>

#include "core/config.hpp"
#include "ui/activity/main_activity.hpp"
#include "core/http.hpp"
#include "core/install.hpp"
#include "core/job.hpp"
#include "core/covers.hpp"
#include "core/keys.hpp"
#include "core/ncz.hpp"
#include "core/package.hpp"
#include "core/sources.hpp"
#include "ui/cells.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace
{

bool save(aurore::test::Harness& harness, const std::string& folder, const std::string& name)
{
    aurore::test::Image image = harness.screenshot();
    if (image.empty())
    {
        std::fprintf(stderr, "%s: nothing drawn\n", name.c_str());
        return false;
    }
    std::string path = folder + "/" + name + ".png";
    if (!image.savePng(path))
    {
        std::fprintf(stderr, "%s: could not be written\n", path.c_str());
        return false;
    }
    std::printf("%s (%dx%d)\n", path.c_str(), image.width, image.height);
    std::fflush(stdout);
    return true;
}

void openTab(aurore::test::Harness& harness, const std::string& label)
{
    if (aurore::View* tab = harness.findText(label))
        harness.tapView(tab);
    harness.settle();
    // After a touch, the first press only brings the focus ring back
    harness.tap(aurore::BUTTON_LEFT);
}

/// Presses a direction, with a few frames between presses as a thumb has
void walk(aurore::test::Harness& harness, aurore::ControllerButton button, int times)
{
    for (int i = 0; i < times; i++)
        harness.tap(button);
}

/// Work on other threads (a catalogue read, covers decoded) takes wall time,
/// which the simulated clock does not wait for
void breathe(aurore::test::Harness& harness, int rounds = 20)
{
    for (int i = 0; i < rounds; i++)
    {
        harness.settle();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    harness.settle();
}

/// RELAY_PREVIEW_TOUR=1: every screen, reached with the pad as a person would,
/// with where the focus is said beside each picture
int tour(aurore::test::Harness& harness, const std::string& folder)
{
    const auto shot = [&](const std::string& name)
    {
        aurore::View* focus = aurore::Application::getCurrentFocus();
        std::printf("%-22s focus=%s \"%s\"\n", name.c_str(), focus ? focus->describe().c_str() : "none",
            harness.focusText().c_str());
        save(harness, folder, name);
    };

    breathe(harness);
    shot("01-install-rail");
    harness.tap(aurore::BUTTON_RIGHT);
    shot("02-install");
    walk(harness, aurore::BUTTON_DOWN, 1);
    if (aurore::View* row = harness.findText("Stardew Valley"))
    {
        harness.tapView(row);
        breathe(harness);
        shot("03-package");
        harness.tap(aurore::BUTTON_B);
    }

    openTab(harness, "Library");
    breathe(harness);
    harness.tap(aurore::BUTTON_RIGHT);
    shot("04-library");
    walk(harness, aurore::BUTTON_DOWN, 5);
    shot("05-library-down");
    walk(harness, aurore::BUTTON_UP, 9);
    shot("06-library-up");
    harness.tap(aurore::BUTTON_X);
    breathe(harness, 5);
    shot("07-library-rows");
    harness.tap(aurore::BUTTON_X);

    for (const char* tab : { "Files", "Saves", "Console" })
    {
        openTab(harness, tab);
        breathe(harness, 5);
        shot(std::string("08-") + tab);
    }

    openTab(harness, "Console");
    harness.tap(aurore::BUTTON_RIGHT);
    harness.tap(aurore::BUTTON_A);
    breathe(harness, 20);
    shot("08-missing");
    harness.tap(aurore::BUTTON_A);
    harness.tap(aurore::BUTTON_DOWN);
    shot("08-missing-left-out");
    harness.tap(aurore::BUTTON_B);
    shot("08-missing-back");

    openTab(harness, "Files");
    harness.tap(aurore::BUTTON_RIGHT);
    harness.tap(aurore::BUTTON_A);
    shot("08-Files-inside");
    harness.tap(aurore::BUTTON_B);
    shot("08-Files-back");
    harness.tap(aurore::BUTTON_B);
    shot("08-Files-rail");
    harness.tap(aurore::BUTTON_B);
    shot("08-exit");
    harness.tap(aurore::BUTTON_B);

    openTab(harness, "Sources");
    breathe(harness, 5);
    harness.tap(aurore::BUTTON_RIGHT);
    shot("09-sources");
    walk(harness, aurore::BUTTON_DOWN, 9);
    shot("10-sources-down");
    walk(harness, aurore::BUTTON_UP, 12);
    shot("11-sources-up");

    if (aurore::View* row = harness.findText("notUltraNX catalogue"))
    {
        harness.tapView(row);
        breathe(harness, 60);
        harness.tap(aurore::BUTTON_LEFT);
        shot("12-catalogue");
        walk(harness, aurore::BUTTON_DOWN, 4);
        breathe(harness);
        shot("13-catalogue-down");
        walk(harness, aurore::BUTTON_UP, 8);
        shot("14-catalogue-up");
        walk(harness, aurore::BUTTON_DOWN, 1);
        harness.tap(aurore::BUTTON_A);
        breathe(harness, 5);
        shot("15-catalogue-options");
        harness.tap(aurore::BUTTON_B);
        harness.tap(aurore::BUTTON_X);
        harness.tap(aurore::BUTTON_RIGHT);
        harness.tap(aurore::BUTTON_X);
        harness.tap(aurore::BUTTON_RB);
        breathe(harness, 20);
        harness.tap(aurore::BUTTON_X);
        walk(harness, aurore::BUTTON_DOWN, 2);
        harness.tap(aurore::BUTTON_X);
        breathe(harness, 5);
        shot("19-picked");
        harness.tap(aurore::BUTTON_START);
        breathe(harness, 5);
        shot("20-picked-sheet");
        harness.tap(aurore::BUTTON_B);
        harness.tap(aurore::BUTTON_LB);
        breathe(harness, 20);
        shot("21-picked-first-page");
        harness.tap(aurore::BUTTON_B);
        shot("22-picked-cleared");

        // Ticked, tried, refused: the ticks have to outlive it, and leaving
        harness.tap(aurore::BUTTON_X);
        harness.tap(aurore::BUTTON_START);
        breathe(harness, 5);
        harness.tap(aurore::BUTTON_A);
        breathe(harness, 260);
        shot("24-set-failed");
        harness.tap(aurore::BUTTON_A);
        breathe(harness, 5);
        shot("25-still-picked");
        harness.tap(aurore::BUTTON_B);
        harness.tap(aurore::BUTTON_X);
        harness.tap(aurore::BUTTON_Y);
        breathe(harness, 5);
        shot("16-catalogue-search");
        harness.tap(aurore::BUTTON_B);
        harness.tap(aurore::BUTTON_B);
        shot("23-catalogue-left");
    }

    {
        auto* dialog = new relay::ui::ProgressDialog("Stardew Valley");
        dialog->setStage("Installing as it arrives", 0.0f, 1.0f);
        dialog->open();
        relay::job::started("Stardew Valley");
        relay::job::staged("Installing as it arrives");
        relay::job::progress(0.46f, 7.4 * 1024 * 1024);
        for (int i = 0; i < 30; i++)
        {
            dialog->setTransfer((40ull + i) << 22, 640ull << 20, (6.0 + 2.0 * std::sin(i * 0.5)) * 1024 * 1024);
            dialog->setDetail("276 MB of 640 MB");
            std::this_thread::sleep_for(std::chrono::milliseconds(1005));
        }
        harness.settle();
        shot("17-progress");
        dialog->close();
        breathe(harness, 3);
        shot("18-job-card");
        relay::job::finished();
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    std::string folder = argc > 1 ? argv[1] : "docs/img";

    aurore::Logger::setLogLevel(aurore::LogLevel::LOG_WARNING);

    // RELAY_PREVIEW_SELFTEST=1: the cipher and digest against published values
    if (std::getenv("RELAY_PREVIEW_SELFTEST"))
    {
        std::string report;
        const bool ok = relay::ncz::selfTest(report);
        std::fprintf(stderr, "selftest: %s\n%s", ok ? "ok" : "FAILED", report.c_str());
    }

    // RELAY_PREVIEW_NCZ="in.ncz out.nca": one conversion, and its digest
    if (const char* pair = std::getenv("RELAY_PREVIEW_NCZ"))
    {
        const std::string both  = pair;
        const size_t space      = both.find(' ');
        const std::string from  = both.substr(0, space);
        const std::string to    = space == std::string::npos ? both + ".nca" : both.substr(space + 1);
        relay::ncz::Result result = relay::ncz::decompress(from, to);
        std::fprintf(stderr, "ncz: ok=%d bytes=%llu hash=%s error=%s\n", result.ok ? 1 : 0,
            static_cast<unsigned long long>(result.bytes), result.hash.c_str(), result.error.c_str());
        std::fprintf(stderr, "ncz note: %s\n", result.note.c_str());
    }

    // RELAY_PREVIEW_DEPACK=<file.nsz>: take a package apart, as the app does
    if (const char* target = std::getenv("RELAY_PREVIEW_DEPACK"))
    {
        relay::package::Converted made = relay::package::depack(target);
        std::fprintf(stderr, "depack: ok=%d verified=%d bytes=%llu path=%s error=%s\n", made.ok ? 1 : 0,
            made.verified ? 1 : 0, static_cast<unsigned long long>(made.bytes), made.path.c_str(),
            made.error.c_str());
    }

    // RELAY_PREVIEW_META=<file.nsp>: the install entry a package describes
    if (const char* target = std::getenv("RELAY_PREVIEW_META"))
    {
        relay::install::Meta meta = relay::install::readMeta(target);
        std::fprintf(stderr, "meta: ok=%d id=%016llx version=%u type=0x%02x contents=%d patch=%016llx error=%s\n",
            meta.ok ? 1 : 0, static_cast<unsigned long long>(meta.id), meta.version, meta.type,
            static_cast<int>(meta.contents.size()), static_cast<unsigned long long>(meta.patchId),
            meta.error.c_str());
        for (const relay::install::Content& content : meta.contents)
            std::fprintf(stderr, "  type=%u %s size=%llu keygen=%u hash=%s…\n", content.type, content.id.c_str(),
                static_cast<unsigned long long>(content.size), content.keyGeneration,
                content.hash.substr(0, 16).c_str());

        if (meta.ok)
        {
            // The entry an install would write for it, in the same shape the
            // console keeps its own entries in
            const std::vector<unsigned char> blob = relay::install::metaBlob(meta);
            std::fprintf(stderr, "entry: %u bytes\n  ", static_cast<unsigned>(blob.size()));
            for (size_t i = 0; i < blob.size(); i++)
            {
                std::fprintf(stderr, "%02x", blob[i]);
                if (i % 32 == 31 && i + 1 < blob.size())
                    std::fprintf(stderr, "\n  ");
            }
            std::fprintf(stderr, "\n");
        }
    }

    relay::paths::ensureDirs();
    relay::Config::get().load();
    relay::ui::registerViews();

    aurore::test::Options options;
    options.width  = 1280;
    options.height = 720;
    options.title  = "Relay NX";

    // RELAY_PREVIEW_PACK="<package>": take a package apart, as an install does
    if (const char* target = std::getenv("RELAY_PREVIEW_PACK"))
    {
        relay::package::Converted made = relay::package::depack(target,
            [](const std::string& line) { std::fprintf(stderr, "  %s\n", line.c_str()); });
        std::fprintf(stderr, "depack: ok=%d path=%s bytes=%llu verified=%d error=%s\n", made.ok ? 1 : 0,
            made.path.c_str(), static_cast<unsigned long long>(made.bytes), made.verified ? 1 : 0,
            made.error.c_str());
    }

    // RELAY_PREVIEW_SLICE="<url>|<path>": a file fetched over four streams and
    // handed on in order, as a streaming install takes it
    if (const char* pair = std::getenv("RELAY_PREVIEW_SLICE"))
    {
        const std::string line = pair;
        const size_t bar       = line.find('|');
        const std::string url  = bar == std::string::npos ? line : line.substr(0, bar);
        const std::string path = bar == std::string::npos ? "/tmp/slice.bin" : line.substr(bar + 1);

        std::FILE* out = std::fopen(path.c_str(), "w+b");
        relay::http::ByteConsumer consume = [out](uint64_t at, const unsigned char* bytes, size_t size)
        {
            if (!out || fseek(out, static_cast<long>(at), SEEK_SET) != 0)
                return false;
            return std::fwrite(bytes, 1, size, out) == size;
        };

        const auto began = std::chrono::steady_clock::now();
        relay::http::Download got = relay::http::downloadStream(url, { 0, UINT64_MAX }, consume, {}, nullptr, {}, 4);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        if (out)
            std::fclose(out);
        std::fprintf(stderr, "slice: ok=%d status=%ld bytes=%llu in %.1fs (%.2f MB/s) error=%s\n", got.ok() ? 1 : 0,
            got.status, static_cast<unsigned long long>(got.bytes), seconds,
            got.bytes / (seconds > 0.001 ? seconds : 0.001) / (1024.0 * 1024.0), got.error.c_str());
    }

    // RELAY_PREVIEW_STREAM="<ncz>|<out.nca>": plan a compressed content from a
    // file and stream it out again, as an install would
    if (const char* pair = std::getenv("RELAY_PREVIEW_STREAM"))
    {
        const std::string line = pair;
        const size_t bar       = line.find('|');
        const std::string from = bar == std::string::npos ? line : line.substr(0, bar);
        const std::string to   = bar == std::string::npos ? line + ".out" : line.substr(bar + 1);

        relay::ncz::ByteSource source = [from](uint64_t at, size_t length, std::vector<unsigned char>& out, std::string& error)
        {
            std::FILE* file = std::fopen(from.c_str(), "rb");
            if (!file)
            {
                error = "cannot open " + from;
                return false;
            }
            if (fseek(file, static_cast<long>(at), SEEK_SET) != 0)
            {
                std::fclose(file);
                error = "cannot seek";
                return false;
            }
            out.resize(length);
            const size_t got = std::fread(out.data(), 1, length, file);
            std::fclose(file);
            if (got != length)
            {
                error = "the file is shorter than asked";
                return false;
            }
            return true;
        };

        std::FILE* out = std::fopen(to.c_str(), "wb");
        relay::ncz::ByteSink sink = [out](const unsigned char* data, size_t length, std::string& error)
        {
            if (!out || std::fwrite(data, 1, length, out) != length)
            {
                error = "cannot write";
                return false;
            }
            return true;
        };

        relay::ncz::Plan plan = relay::ncz::plan(source, relay::files::size(from));
        std::fprintf(stderr, "plan: ok=%d compressed=%d blocked=%d sections=%zu body=%llu streamAt=%llu error=%s\n",
            plan.ok ? 1 : 0, plan.compressed ? 1 : 0, plan.blocked ? 1 : 0, plan.sections.size(),
            static_cast<unsigned long long>(plan.bodySize), static_cast<unsigned long long>(plan.streamAt),
            plan.error.c_str());

        if (plan.ok)
        {
            relay::ncz::Streamed done = relay::ncz::unpack(plan, source, sink);
            if (out)
                std::fclose(out);
            std::fprintf(stderr, "unpack: ok=%d bytes=%llu hash=%s truncated=%d error=%s\n", done.ok ? 1 : 0,
                static_cast<unsigned long long>(done.bytes), done.hash.c_str(), done.truncated ? 1 : 0,
                done.error.c_str());
        }
        else if (out)
            std::fclose(out);
    }

    // RELAY_PREVIEW_PIECES="<url>|<path>": the same file over four
    // connections, timed, and the sizes the server promised it
    if (const char* pair = std::getenv("RELAY_PREVIEW_PIECES"))
    {
        const std::string line = pair;
        const size_t bar       = line.find('|');
        const std::string url  = bar == std::string::npos ? line : line.substr(0, bar);
        const std::string path = bar == std::string::npos ? "/tmp/pieces.bin" : line.substr(bar + 1);

        const auto began = std::chrono::steady_clock::now();
        relay::http::Download got;
        double last = 0;
        auto progress = [&last](const relay::http::Progress& state)
        {
            const double seconds = static_cast<double>(state.done) / (state.rate > 1 ? state.rate : 1);
            (void)seconds;
            if (state.rate > 1 && std::abs(state.rate - last) > 500000)
            {
                last = state.rate;
                std::fprintf(stderr, "  %llu / %llu at %.2f MB/s\n", static_cast<unsigned long long>(state.done),
                    static_cast<unsigned long long>(state.total), state.rate / (1024.0 * 1024.0));
            }
        };
        got = relay::http::downloadInPieces(url, path, 0, progress, nullptr, {}, 4);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        std::fprintf(stderr, "pieces: ok=%d status=%ld bytes=%llu in %.1fs (%.2f MB/s) error=%s\n", got.ok() ? 1 : 0,
            got.status, static_cast<unsigned long long>(got.bytes), seconds,
            got.bytes / (seconds > 0.001 ? seconds : 0.001) / (1024.0 * 1024.0), got.error.c_str());
    }

    // RELAY_PREVIEW_SOURCE="<url>": what a source answers, as a catalogue
    if (const char* url = std::getenv("RELAY_PREVIEW_SOURCE"))
    {
        relay::Source source;
        source.name = "preview";
        source.url  = url;
        source.adapter = "auto";
        relay::sources::Catalog catalog = relay::sources::fetch(source);
        std::fprintf(stderr, "source %s: adapter=%s titles=%d items=%zu error=%s\n", url, catalog.adapter.c_str(),
            catalog.titles, catalog.items.size(), catalog.error.c_str());
        for (size_t i = 0; i < catalog.items.size() && i < 5; i++)
            std::fprintf(stderr, "  %-50s %10llu  %s\n", catalog.items[i].title.substr(0, 50).c_str(),
                static_cast<unsigned long long>(catalog.items[i].size), catalog.items[i].url.c_str());
    }

    // RELAY_PREVIEW_COVER="<url>|<title id>": one cover, fetched, decoded and
    // kept — the whole path a catalogue grid takes
    if (const char* pair = std::getenv("RELAY_PREVIEW_COVER"))
    {
        const std::string line = pair;
        const size_t bar       = line.find('|');
        const std::string url  = bar == std::string::npos ? line : line.substr(0, bar);
        const std::string tid  = bar == std::string::npos ? "cover" : line.substr(bar + 1);

        std::vector<unsigned char> pixels;
        const bool ok = relay::covers::load(tid, url, pixels);
        unsigned long sum = 0;
        for (size_t i = 0; i < pixels.size(); i += 4093)
            sum += pixels[i];
        std::fprintf(stderr, "cover %s: %s, %zu bytes, checksum %lu, kept at %s\n", tid.c_str(),
            ok ? "ok" : "FAILED", pixels.size(), sum, relay::covers::pathFor(tid).c_str());
    }

    // The cipher, against its published vector: no keys, no package, no console
    if (std::getenv("RELAY_PREVIEW_AES"))
        std::fprintf(stderr, "aes-xts self test: %s\n", relay::keys::selfTest() ? "ok" : "FAILED");

    // RELAY_PREVIEW_NCA="<prod.keys>|<file.nca>": one archive's header, straight
    // out of the card, to tell a wrong key from a wrong cipher
    if (const char* pair = std::getenv("RELAY_PREVIEW_NCA"))
    {
        std::string line = pair, keysPath, ncaPath;
        const size_t bar = line.find('|');
        if (bar != std::string::npos)
        {
            keysPath = line.substr(0, bar);
            ncaPath  = line.substr(bar + 1);
        }

        const relay::keys::Set set = relay::keys::load(keysPath);
        std::fprintf(stderr, "keys: %d in the dump (%s)\n", static_cast<int>(set.items.size()),
            set.loaded ? "loaded" : set.error.c_str());

        FILE* file = std::fopen(ncaPath.c_str(), "rb");
        if (!file)
        {
            std::fprintf(stderr, "cannot open %s\n", ncaPath.c_str());
        }
        else
        {
            std::vector<unsigned char> head(0xC00);
            const size_t got = std::fread(head.data(), 1, head.size(), file);
            std::fclose(file);

            const relay::keys::NcaHeader header = relay::keys::readHeader(set, head.data(), got);
            std::fprintf(stderr, "%s: ok=%d type=%u keygen=%u title=%016llx section0 crypt=%u size=%llu error=%s\n",
                ncaPath.c_str(), header.ok ? 1 : 0, header.contentType, header.keyGeneration,
                static_cast<unsigned long long>(header.titleId), header.section[0].cryptType,
                static_cast<unsigned long long>(header.section[0].size), header.error.c_str());
        }
    }

    // RELAY_PREVIEW_KEYS="<prod.keys> <package.nsp>": the meta read out of the
    // package's own NCAs, which is how packages without an XML are installed
    if (const char* pair = std::getenv("RELAY_PREVIEW_KEYS"))
    {
        std::string line = pair, keysPath, packagePath;
        // "keys|package": both are paths, and both can hold spaces
        const size_t bar = line.find('|');
        if (bar != std::string::npos)
        {
            keysPath    = line.substr(0, bar);
            packagePath = line.substr(bar + 1);
        }

        relay::install::Meta meta = relay::install::readMetaFromCnmt(packagePath, keysPath);
        std::fprintf(stderr, "cnmt meta: ok=%d id=%016llx version=%u type=0x%02x contents=%d error=%s\n",
            meta.ok ? 1 : 0, static_cast<unsigned long long>(meta.id), meta.version, meta.type,
            static_cast<int>(meta.contents.size()), meta.error.c_str());
        for (const relay::install::Content& content : meta.contents)
            std::fprintf(stderr, "  type=%u %s size=%llu\n", content.type, content.id.c_str(),
                static_cast<unsigned long long>(content.size));
        if (meta.ok)
        {
            const std::vector<unsigned char> blob = relay::install::metaBlob(meta);
            std::fprintf(stderr, "entry: %u bytes\n  ", static_cast<unsigned>(blob.size()));
            for (size_t i = 0; i < blob.size(); i++)
                std::fprintf(stderr, "%02x", blob[i]);
            std::fprintf(stderr, "\n");
        }
    }

    // RELAY_PREVIEW_LOGIN="<base> <user> <password>": the sign-in itself,
    // against a server of your own
    if (const char* creds = std::getenv("RELAY_PREVIEW_LOGIN"))
    {
        std::string line = creds, base, user, password;
        size_t a = line.find(' ');
        size_t b = line.rfind(' ');
        if (a != std::string::npos && b != std::string::npos && a != b)
        {
            base     = line.substr(0, a);
            user     = line.substr(a + 1, b - a - 1);
            password = line.substr(b + 1);
            relay::sources::SignIn attempt = relay::sources::signIn(base, user, password);
            std::fprintf(stderr, "sign in: ok=%d error=%s cookie=%s\n", attempt.ok ? 1 : 0,
                attempt.error.c_str(), attempt.authorization.empty() ? "(none)" : "(set)");

            // RELAY_PREVIEW_FETCH=<url>: a download with the session the
            // sign-in left, as the app would make it
            if (const char* fetch = std::getenv("RELAY_PREVIEW_FETCH"))
            {
                std::vector<std::string> headers;
                if (!attempt.authorization.empty())
                    headers.push_back(attempt.authorization);
                std::atomic<bool> cancel(false);
                relay::http::Download got = relay::http::download(fetch, "/tmp/relay-signed.bin", {}, &cancel, headers);
                std::fprintf(stderr, "fetch: ok=%d status=%ld bytes=%llu error=%s\n", got.ok() ? 1 : 0, got.status,
                    static_cast<unsigned long long>(got.bytes), got.error.c_str());
            }
        }
    }

    // RELAY_PREVIEW_INSPECT=<url>: what a remote package holds
    if (const char* target = std::getenv("RELAY_PREVIEW_INSPECT"))
    {
        relay::package::Remote remote = relay::package::readRemote(target);
        std::fprintf(stderr, "inspect: ok=%d kind=%s contents=%d ticket=%d bytes=%llu error=%s\n",
            remote.ok ? 1 : 0, remote.kind.c_str(), remote.contents, remote.ticket ? 1 : 0,
            static_cast<unsigned long long>(remote.bytes), remote.error.c_str());
        for (const relay::package::RemoteEntry& entry : remote.entries)
            std::fprintf(stderr, "  %-24s %-6s offset=%-8llu size=%llu\n", entry.name.c_str(), entry.magic.c_str(),
                static_cast<unsigned long long>(entry.offset), static_cast<unsigned long long>(entry.size));
    }

    aurore::test::Harness harness(options);
    relay::ui::dressShell();
    if (std::getenv("RELAY_PREVIEW_TOUR"))
    {
        harness.push(new relay::ui::MainActivity(true), aurore::TransitionAnimation::NONE);
        harness.advance(500);
        save(harness, folder, "00-splash");
        harness.advance(1500);
        return tour(harness, folder);
    }
    harness.push(new relay::ui::MainActivity(), aurore::TransitionAnimation::NONE);
    if (!harness.settle(8000.0))
        std::fprintf(stderr, "the main screen did not settle: it may still be reading the card\n");

    bool ok = save(harness, folder, "main");

    // RELAY_PREVIEW_INSPECT_UI=<url>: the inspector screen itself, on the
    // harness, so the layout path is exercised without a console
    if (const char* target = std::getenv("RELAY_PREVIEW_INSPECT_UI"))
    {
        relay::ui::inspectRemote(target);
        harness.settle(8000.0);
        ok = save(harness, folder, "inside") && ok;
    }

    if (std::getenv("RELAY_DEBUG_LAYOUT"))
    {
        auto print = [](const char* what, aurore::View* view)
        {
            if (!view)
            {
                std::fprintf(stderr, "%s: none\n", what);
                return;
            }
            aurore::Rect frame = view->getFrame();
            std::fprintf(stderr, "%s: x=%.1f y=%.1f w=%.1f h=%.1f\n", what, frame.getMinX(), frame.getMinY(),
                frame.getWidth(), frame.getHeight());
        };
        print("tabs", harness.find("relay/tabs"));
        print("sidebar", harness.find("aurore/tab_frame/sidebar"));
        print("status", harness.find("relay/status"));
        if (aurore::View* content = harness.find("relay/status"))
            if (aurore::View* parent = content->getParent())
                print("status parent", parent);
    }

    openTab(harness, "Library");
    ok = save(harness, folder, "library") && ok;

    openTab(harness, "Files");
    ok = save(harness, folder, "files") && ok;

    openTab(harness, "Saves");
    ok = save(harness, folder, "saves") && ok;

    openTab(harness, "Sources");
    ok = save(harness, folder, "sources") && ok;

    // The catalogue itself (RELAY_PREVIEW_GRID=1): what the covers look like
    if (std::getenv("RELAY_PREVIEW_GRID"))
    {
        openTab(harness, "Sources");
        if (aurore::View* row = harness.findText("notUltraNX catalogue"))
        {
            harness.tapView(row);
            // The catalogue is read whole, page by page: give it wall time,
            // not frames, while the pages arrive
            for (int i = 0; i < 200; i++)
            {
                harness.settle();
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            ok = save(harness, folder, "catalogue") && ok;
        }
    }

    // DBI's own server list, imported (RELAY_PREVIEW_IMPORT=1): the Sources
    // screen as it reads /switch/DBI/dbi.locations
    if (std::getenv("RELAY_PREVIEW_IMPORT"))
    {
        openTab(harness, "Sources");
        if (aurore::View* row = harness.findText("Reload DBI's servers"))
        {
            harness.tapView(row);
            harness.settle(4000.0);
            ok = save(harness, folder, "sources-imported") && ok;
        }
        else
            std::fprintf(stderr, "the sources tab has no import row\n");
    }

    // The pairing row opens the console's keyboard (RELAY_PREVIEW_PAIR=1): an
    // empty code makes the handler return without a request to the server
    if (std::getenv("RELAY_PREVIEW_PAIR"))
    {
        openTab(harness, "Sources");
        if (aurore::View* row = harness.findText("Pair this console…"))
        {
            harness.setKeyboardAnswer("");
            harness.tapView(row);
            harness.settle(2000.0);
            ok = save(harness, folder, "pair") && ok;
        }
        else
            std::fprintf(stderr, "the sources tab has no pairing row\n");
    }

    // A link pasted into the install tab, against a server of your own
    // (RELAY_PREVIEW_LINK=http://127.0.0.1:8099/): the picker it opens
    if (const char* link = std::getenv("RELAY_PREVIEW_LINK"))
    {
        openTab(harness, "Install");
        if (aurore::View* row = harness.findText("Install from a link…"))
        {
            harness.setKeyboardAnswer(link);
            harness.tapView(row);
            harness.settle(20000.0);
            ok = save(harness, folder, "link") && ok;

            // A search inside the listing (RELAY_PREVIEW_SEARCH=zelda)
            if (const char* term = std::getenv("RELAY_PREVIEW_SEARCH"))
            {
                // The row sits under the page: walk the focus down to it
                for (int step = 0; step < 300 && !harness.findText("Search…"); step++)
                    harness.tap(aurore::BUTTON_DOWN, 1);
                if (aurore::View* search = harness.findText("Search…"))
                {
                    harness.setKeyboardAnswer(term);
                    harness.tapView(search);
                    harness.settle(20000.0);
                    ok = save(harness, folder, "search") && ok;
                }
            }
        }
        else
            std::fprintf(stderr, "the install tab has no link row\n");
    }

    return ok ? 0 : 1;
}
