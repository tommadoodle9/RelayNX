// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — start-up: the services the console gives an app, then the UI

#include "app.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/covers.hpp"
#include "ui/activity/main_activity.hpp"
#include "ui/cells.hpp"

#include "core/http.hpp"
#include "core/install.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <thread>
#include <vector>

#include "core/files.hpp"

#include <aurore/cadran/ui/live_prefs.hpp>
#include <aurore/cadran/ui/prefs.hpp>
#include <aurore/cadran/ui/cadran_frame.hpp>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::app
{

namespace
{

bool appletMode = true;

/// The app's one accent: the teal of its own mark (its icon's #30D6B0), for
/// what is selected, focused, filling and counted. On the light theme the same
/// hue is carried as dark as it has to be to read on white.
void applyAccent()
{
    const NVGcolor dark  = nvgRGB(0x30, 0xD6, 0xB0);
    const NVGcolor light = nvgRGB(0x0D, 0x6B, 0x5A);

    const std::pair<aurore::Theme*, NVGcolor> themes[] = {
        { &aurore::Theme::getDarkTheme(), dark },
        { &aurore::Theme::getLightTheme(), light },
    };

    for (const auto& [theme, accent] : themes)
    {
        theme->addColor("aurore/accent", accent);
        theme->addColor("aurore/highlight/color1", accent);
        theme->addColor("aurore/highlight/color2", accent);
        theme->addColor("aurore/sidebar/active_item", accent);
        theme->addColor("aurore/button/primary_enabled_background", accent);
        theme->addColor("aurore/button/highlight_enabled_text", accent);
        theme->addColor("cadran/teal", accent);
        // What a title's state is worth, said in the same three inks
        // everywhere: on the card and fine, something newer, something wrong
        const bool night = theme == &aurore::Theme::getDarkTheme();
        theme->addColor("relay/ok", nvgRGB(0x3E, 0xD1, 0x8B));
        theme->addColor("relay/warn", night ? nvgRGB(0xE8, 0xB3, 0x4C) : nvgRGB(0x8A, 0x52, 0x00));
        theme->addColor("relay/bad", night ? nvgRGB(0xF0, 0x74, 0x6B) : nvgRGB(0xB7, 0x1C, 0x1C));
    }
}

void startServices()
{
#ifdef __SWITCH__
    // Aurore's switch entry point (lib/platforms/switch/switch_wrapper.c) has
    // already brought up sockets, romfs, the system fonts and the settings.
    fsInitialize();
    fsdevMountSdmc();
    splInitialize();
    ncmInitialize();
    nsInitialize();
    accountInitialize(AccountServiceType_Application);

    appletMode = appletGetAppletType() != AppletType_Application &&
                 appletGetAppletType() != AppletType_SystemApplication;
#endif
}

void stopServices()
{
#ifdef __SWITCH__
    keepAwake(false);
    accountExit();
    nsExit();
    ncmExit();
    fsdevUnmountAll();
    splExit();
    fsExit();
#endif
}

} // namespace

bool titleMode()
{
    return !appletMode;
}

void keepAwake(bool on)
{
#ifdef __SWITCH__
    // A screen that sleeps closes the applet, and a download dies with it
    appletSetMediaPlaybackState(on);
    // And while it runs, the fast clock: the copies and the card writes are
    // this core's work even when the crypto is not (an applet may refuse it,
    // in which case nothing happens)
    appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
#else
    (void)on;
#endif
}

namespace
{

std::FILE* logFile = nullptr;

void openLog()
{
    relay::files::makeDirs(relay::paths::logsDir());
    const std::string path = relay::paths::join(relay::paths::logsDir(), "relaynx.log");
    logFile                = std::fopen(path.c_str(), "w");
    if (!logFile)
        return;
    aurore::Logger::setLogLevel(aurore::LogLevel::LOG_DEBUG);
    aurore::Logger::setLogOutput(logFile);
}

} // namespace

#ifdef __SWITCH__
extern "C" int relaySocketBuffers(void) __attribute__((weak));
#endif

/// Where the time goes, written once a launch to logs/speed.txt: the network
/// it is on, how fast the card takes a file, and how fast a fast server is.
/// A download that reads 1.5 MB/s looks the same whether the console is on
/// 2.4 GHz, the card is the wall, or the site is throttling — this says which.
void writeSpeedReport()
{
    // Once every few hours, not every launch: the rounds move 128 MiB, and a
    // console on a 1 MB/s link is not the place to spend it while somebody is
    // trying to use the app
    {
        const std::string previous = relay::paths::join(relay::paths::logsDir(), "speed.txt");
        const uint64_t when        = relay::files::modified(previous);
        const uint64_t now         = static_cast<uint64_t>(time(nullptr));
        if (when != 0 && now > when && now - when < 6ull * 60 * 60)
            return;
    }

    aurore::async([]()
        {
        // The console's own view of every title, written here rather than at
        // launch: the application list is not ready in the first moments. It
        // is a diagnosis, so it is written once an hour at most
        const std::string dump = relay::paths::join(relay::paths::logsDir(), "library.txt");
        const uint64_t dumped  = relay::files::modified(dump);
        const uint64_t clock   = static_cast<uint64_t>(time(nullptr));
        if (dumped == 0 || (clock > dumped && clock - dumped > 60ull * 60))
        {
            std::string library;
            for (int attempt = 0; attempt < 3 && library.empty(); attempt++)
            {
                library.clear();
                if (install::dumpLibrary(library) == 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(400));
            }
            if (!library.empty())
                relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "library.txt"), library);
        }

        std::string out = std::string("build: ") + __DATE__ " " __TIME__ + "\n";
        out += "wifi: " + relay::http::link() + "\n";
        out += std::string("mode: ") + (titleMode() ? "application" : "applet") + "\n";
#ifdef __SWITCH__
        out += std::string("socket buffers: ") +
               (!relaySocketBuffers ? "not patched into this toolkit"
                                    : (relaySocketBuffers() ? "1 MiB accepted" : "refused, defaults kept")) +
               "\n";
#endif

        // The card: 32 MiB written, then read back
        {
            const std::string path = relay::paths::join(relay::paths::tempDir(), "probe.bin");
            std::vector<char> block(1024 * 1024, 1);
            std::string line = "storage: ";

            const auto began = std::chrono::steady_clock::now();
            uint64_t written = 0;
            std::FILE* file = std::fopen(path.c_str(), "wb");
            if (file)
            {
                for (int i = 0; i < 32; i++)
                    if (std::fwrite(block.data(), 1, block.size(), file) == block.size())
                        written += block.size();
                std::fflush(file);
                std::fclose(file);
            }
            const double writeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            line += "write " + relay::files::humanRate(written / (writeSeconds > 0.001 ? writeSeconds : 0.001));

            uint64_t read = 0;
            const auto readBegan = std::chrono::steady_clock::now();
            if (std::FILE* in = std::fopen(path.c_str(), "rb"))
            {
                while (std::fread(block.data(), 1, block.size(), in) > 0)
                    read += block.size();
                std::fclose(in);
            }
            const double readSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - readBegan).count();
            line += ", read " + relay::files::humanRate(read / (readSeconds > 0.001 ? readSeconds : 0.001));
            relay::files::remove(path);
            out += line + "\n";
        }

        // A server known to be fast, in memory so the card is out of it. Each
        // round moves the same number of bytes, and the last one repeats the
        // first: a link that drifts inside one launch shows up as a spread
        // rather than as a single number somebody has to trust
        const std::string fast = "https://download.thinkbroadband.com/100MB.zip";

        auto pull = [&fast](const std::string& range, uint64_t& bytes, int salt)
        {
            // The range goes in the header alone: a salt inside it makes the
            // header invalid and the server answers nothing at all
            relay::http::Response got =
                relay::http::get(fast + "?s=" + std::to_string(salt), { "Range: bytes=" + range }, 90);
            if (got.ok())
                bytes += got.body.size();
        };

        auto round = [&out, &pull](const char* name, int streams, uint64_t each, int salt)
        {
            std::atomic<uint64_t> bytes{ 0 };
            const auto began = std::chrono::steady_clock::now();

            std::vector<std::thread> workers;
            for (int i = 0; i < streams; i++)
            {
                const uint64_t from = static_cast<uint64_t>(i) * each;
                const uint64_t to   = from + each - 1;
                workers.emplace_back([&pull, &bytes, from, to, salt]()
                    {
                    uint64_t got = 0;
                    pull(std::to_string(from) + "-" + std::to_string(to), got, salt);
                    bytes += got;
                    });
            }
            for (std::thread& worker : workers)
                worker.join();

            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            out += std::string(name) + ": " +
                   relay::files::humanRate(bytes.load() / (seconds > 0.001 ? seconds : 0.001)) + " (" +
                   std::to_string(bytes.load()) + " bytes in " + std::to_string(static_cast<int>(seconds * 1000 + 0.5)) +
                   " ms)\n";
        };

        constexpr uint64_t MB = 1024 * 1024;
        round("one stream", 1, 8 * MB, 1);
        round("four streams", 4, 4 * MB, 2);

        relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "speed.txt"), out);
        });
}

namespace
{

/// A last line in the log for what would otherwise be a bare crash screen:
/// the console has no debugger attached when the app is started from hbmenu.
void installTerminateHandler()
{
    std::set_terminate([]()
        {
        const std::exception_ptr failure = std::current_exception();
        if (failure)
        {
            try
            {
                std::rethrow_exception(failure);
            }
            catch (const std::exception& error)
            {
                aurore::Logger::error("terminating: {}", error.what());
            }
            catch (...)
            {
                aurore::Logger::error("terminating: an unknown exception");
            }
        }
        else
            aurore::Logger::error("terminating");
        if (logFile)
            std::fflush(logFile);
        std::_Exit(EXIT_FAILURE); });
}

} // namespace

int run()
{
    paths::ensureDirs();
    Config::get().load();
    openLog();
    installTerminateHandler();

    aurore::Logger::info("Relay NX starting ({} build)", __DATE__ " " __TIME__);

    // A record with no application behind it is a nameless tile on the home
    // menu; an add-on filed as an app used to leave one
    {
        std::string report;
        if (install::repairRecords(report) > 0)
            aurore::Logger::info("records repaired: {}", report);
    }

    startServices();

    aurore::Logger::info("launched as a {}", titleMode() ? "title" : "applet");

    // The screen stays on for as long as Relay NX is open: a transfer or an
    // unpack that outlives the screen is a transfer that dies with it
    keepAwake(true);

    ui::registerCells();
    ui::registerViews();

    if (!aurore::Application::init())
    {
        std::fprintf(stderr, "Relay NX: Aurore could not start\n");
        stopServices();
        return EXIT_FAILURE;
    }

    aurore::Application::createWindow("Relay NX");
    aurore::Application::setGlobalQuit(false);

    // After Cadran has put its palette on the themes: the app's own teal over
    // the parts of it that are the app's, not the shell's
    applyAccent();

    if (!titleMode())
        aurore::Logger::info("Relay NX runs in applet mode: saves and large installs want title mode");

    // Covers brought over from another console, taken in before the first screen
    // The rail stays open: this app is a rail and a page, not a console menu
    // that hides its sections, and a rail that folds to its icons when the
    // focus moves into the page reads as a blank strip
    {
        ::ui::Prefs& prefs = ::ui::prefs();
        prefs.rail         = "open";
        cadran::apply_rail();
    }

    // The mark first, then the rail: covers brought over from another console
    // are taken in and the speed report written while the first screen says
    // what it is, rather than before the window has drawn anything
    const auto shownAt = std::chrono::steady_clock::now();
    aurore::Application::pushActivity(new ui::SplashActivity());
    aurore::async([shownAt]()
        {
        relay::covers::importFolder();
        writeSpeedReport();

        // A mark that comes and goes inside a frame reads as a flicker
        const auto held = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - shownAt);
        if (held < std::chrono::milliseconds(700))
            std::this_thread::sleep_for(std::chrono::milliseconds(700) - held);

        aurore::sync([]() { aurore::Application::pushActivity(new ui::MainActivity()); }); });

    while (aurore::Application::mainLoop())
        ;

    stopServices();
    return EXIT_SUCCESS;
}

} // namespace relay::app
