// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — install: the packages on the card, and the hand-off that
// installs them

#include "ui/tab/install_tab.hpp"

#include "core/config.hpp"
#include "core/package.hpp"
#include "core/files.hpp"
#include "core/http.hpp"
#include "app.hpp"

#include "core/install.hpp"
#include "core/ncz.hpp"
#include "core/sources.hpp"
#include "ui/tab/sources_tab.hpp"

namespace relay::ui
{

namespace
{

constexpr int ROW_PACKAGE = 1;
constexpr int ROW_LINK    = 2;
constexpr int ROW_DBI     = 3;
constexpr int ROW_RESCAN  = 4;
constexpr int ROW_INSPECT = 5;
constexpr int ROW_CONVERT = 6;
constexpr int ROW_INSTALL = 7;

std::string kindLine(const package::Package& item)
{
    std::string line = files::human(item.size);
    if (!item.kind.empty())
        line += "   ·   " + item.kind;
    if (item.contents > 0)
        line += "   ·   " + std::to_string(item.contents) + " contents";
    if (item.ticket)
        line += "   ·   ticket";
    return line;
}

} // namespace

InstallTab::InstallTab()
{
    this->addView(pageHeader("Install", "Packages on the card, and anything behind a link"));

    this->status = new aurore::Label();
    this->status->setId("relay/status");
    this->status->setFontSize(20);
    this->status->setMarginLeft(24);
    this->status->setMarginTop(12);
    this->status->setMarginBottom(8);
    this->addView(this->status);

    this->list = makeList(&this->source);
    this->addView(this->list);

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

    this->reload();
}

void InstallTab::reload()
{
    Config& config = Config::get();
    this->packages = package::scan(config.downloadDir);

    this->source.clear();

    int section = this->source.addSection("Packages on the card");
    if (this->packages.empty())
    {
        Row empty;
        empty.title  = "Nothing downloaded yet";
        empty.detail = "Pick a package from a source, or fetch one by URL";
        empty.payload = -1;
        this->source.add(section, empty);
    }
    for (size_t i = 0; i < this->packages.size(); i++)
    {
        const package::Package& item = this->packages[i];
        Row row;
        row.title   = item.name;
        row.detail  = kindLine(item);
        row.badge   = "";
        row.payload = ROW_PACKAGE * 1000 + static_cast<int>(i);
        row.opens   = true;
        this->source.add(section, row);
    }

    int actions = this->source.addSection("Install");
    Row link;
    link.title   = "Install from a link…";
    link.detail  = "Paste a link from the DBI site, or any server of yours";
    link.payload = ROW_LINK;
    link.opens   = true;
    this->source.add(actions, link);

    const std::string found = dbi::find();
    Row dbiRow;
    dbiRow.title   = "Open DBI";
    dbiRow.detail  = found.empty() ? "DBI is not on the card: put dbi.nro in /switch/"
                                   : paths::display(found);
    dbiRow.badge   = found.empty() ? "missing" : "ready";
    dbiRow.payload = ROW_DBI;
    dbiRow.opens   = true;
    this->source.add(actions, dbiRow);

    Row install;
    install.title   = "Install the packages on the card…";
    install.detail  = "Writes them into the console, no DBI";
    install.payload = ROW_INSTALL;
    install.opens   = true;
    this->source.add(actions, install);

    Row convert;
    convert.title   = "Convert NSZ packages…";
    convert.detail  = "Take the compressed packages apart, one .nsp each";
    convert.badge   = std::to_string(std::count_if(this->packages.begin(), this->packages.end(),
                                    [](const package::Package& item)
                                    { return relay::paths::extension(item.path) == "nsz"; })) + " to do";
    convert.payload = ROW_CONVERT;
    convert.opens   = true;
    this->source.add(actions, convert);

    Row inspect;
    inspect.title   = "What is inside a package?";
    inspect.detail  = "Read a link's index without downloading the file";
    inspect.payload = ROW_INSPECT;
    inspect.opens   = true;
    this->source.add(actions, inspect);

    Row rescan;
    rescan.title   = "Look again";
    rescan.detail  = "Rescan the packages folder";
    rescan.payload = ROW_RESCAN;
    rescan.opens   = true;
    this->source.add(actions, rescan);

    this->status->setText("Relay NX   ·   " + std::to_string(this->packages.size()) +
                          (this->packages.size() == 1 ? " package in " : " packages in ") +
                          paths::display(config.downloadDir));
    this->list->reloadData();
}

void InstallTab::choose(const Row& row)
{
    if (row.payload == ROW_LINK)
    {
        this->fromLink();
        return;
    }
    if (row.payload == ROW_DBI)
    {
        this->handOff();
        return;
    }
    if (row.payload == ROW_INSTALL)
    {
        this->installHere();
        return;
    }
    if (row.payload == ROW_CONVERT)
    {
        this->convert();
        return;
    }
    if (row.payload == ROW_INSPECT)
    {
        askText("Inspect a package", "A link to a .nsp or .nsz", "", [](std::string text)
            {
                while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
                    text.pop_back();
                if (text.empty())
                    return;
                if (text.find("://") == std::string::npos)
                    text = "https://" + text;
                inspectRemote(text);
            });
        return;
    }
    if (row.payload == ROW_RESCAN)
    {
        this->reload();
        return;
    }

    int index = row.payload % 1000;
    if (row.payload / 1000 != ROW_PACKAGE || static_cast<size_t>(index) >= this->packages.size())
        return;

    const package::Package item = this->packages[static_cast<size_t>(index)];
    const std::string path      = item.path;
    const bool pass             = Config::get().dbiPassPath;

    auto* dialog = new aurore::Dialog(item.name + "\n\n" + kindLine(item) + "\n\n" +
        paths::display(path));
    dialog->addButton("Close", [] {});
    dialog->addButton("Delete", [this, path]()
        {
            files::remove(path);
            this->reload(); });
    dialog->addButton("Read meta", [this, path]()
        {
            // A read-only question to the console: what does it make of this
            // package, and if it refuses, why
            auto* reading = working("Reading the meta…");
            aurore::async([this, path, reading]()
                {
                const std::string report = install::describeMeta(path);
                aurore::sync([this, path, reading, report]()
                    {
                    reading->close();
                    relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "meta.txt"),
                        relay::paths::filename(path) + "\n" + report);
                    notify("Meta written to logs", "meta.txt");
                    }); });
        });
    dialog->addButton("Open DBI", [this, path, pass]() { this->handOff(pass ? path : ""); });
    dialog->open();
}

void InstallTab::installHere()
{
    std::vector<std::string> targets;
    for (const package::Package& item : this->packages)
        if (relay::paths::extension(item.path) == "nsp")
            targets.push_back(item.path);

    if (targets.empty())
    {
        notify("Nothing to install", "A .nsp in the packages folder is what this works on — "
                                     "convert an .nsz first.");
        return;
    }

    // This writes to the console, so it asks first — and offers the quieter
    // way in, which is to let the console build its own records at boot
    std::string text = std::to_string(targets.size()) + " package(s) will be written into this NAND's content storage.\n\n"
                       "Normally the title is announced to the console afterwards, which is what makes it "
                       "appear straight away. \"Let the console decide\" writes everything but skips that step, "
                       "and the console builds the record itself on the next boot.";
    auto* dialog = new aurore::Dialog("Install from the card?\n\n" + text);
    dialog->addButton("Cancel", [] {});
    dialog->addButton("Install", [this, targets]()
        { this->runInstall(targets, true); });
    dialog->addButton("Let the console decide", [this, targets]()
        { this->runInstall(targets, false); });
    dialog->open();
}

void InstallTab::runInstall(const std::vector<std::string>& targets, bool notify)
{
    auto* dialog = working("Installing…");
    auto steps   = std::make_shared<std::string>();
    aurore::async([this, targets, notify, dialog, steps]()
        {
        std::string summary;
        for (const std::string& path : targets)
        {
            relay::install::Installed done = install::install(path, [dialog](const std::string& line)
                { aurore::sync([dialog, line]() { dialog->setText(line); }); }, notify);

            // A package that would not go in as it is gets taken apart and
            // tried again: the compressed one and the plain one are the same
            // title, written differently
            if (!done.ok && relay::paths::extension(path) == "nsz")
            {
                relay::package::Converted made = relay::package::depack(path);
                if (made.ok)
                {
                    relay::install::Installed second = install::install(made.path,
                        [dialog](const std::string& line) { aurore::sync([dialog, line]() { dialog->setText(line); }); },
                        notify);
                    if (second.ok)
                    {
                        done = second;
                        done.steps = "unpacked second\n" + done.steps;
                    }
                    relay::files::remove(made.path);
                }
            }
            summary += relay::paths::filename(path) + ": " +
                       (done.ok ? "installed (" + std::to_string(done.registered) + " contents)"
                                : done.error) +
                       "\n" + done.steps;
            if (done.ok)
                relay::files::remove(path);
        }

        aurore::sync([this, dialog, summary]()
            {
            dialog->close();
            relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "install.txt"), summary);
            this->reload();
            std::string line = summary;
            for (char& c : line)
                if (c == '\n')
                    c = ' ';
            if (line.size() > 200)
                line.resize(200);
            this->status->setText(line);
            });
        });
}

void InstallTab::convert()
{
    // By name, not by what the header says: an NSZ is a PFS0 like any other
    std::vector<std::string> targets;
    for (const package::Package& item : this->packages)
        if (relay::paths::extension(item.path) == "nsz")
            targets.push_back(item.path);
    if (targets.empty())
    {
        notify("Nothing to convert", "A .nsz in the packages folder is what this works on.");
        return;
    }

    auto remaining = std::make_shared<size_t>(0);
    auto report    = std::make_shared<std::string>();

    for (const std::string& path : targets)
    {
        (*remaining)++;
        auto* dialog = working("Taking apart " + relay::paths::filename(path));
        aurore::async([this, path, dialog, remaining, report]()
            {
            // The NSP is made beside the package: a PFS0 that names each of
            // its contents, so the same index reader works on the result
            const std::string name = relay::paths::filename(path);
            relay::package::Converted made = package::depack(path,
                [dialog, name](const std::string& line)
                { aurore::sync([dialog, name, line]()
                      { dialog->setText(name + "\n\n" + line); }); });

            aurore::sync([this, path, dialog, remaining, report, made]()
                {
                dialog->close();
                if (!made.ok)
                {
                    *report += made.error + "\n";
                    (*remaining)--;
                    return;
                }
                *report += relay::paths::filename(made.path) + " — " + files::human(made.bytes) +
                           (made.verified ? " (verified)" : " (digest not checked)") + "\n";

                // The archive it came from is done with, and the scratch the
                // decompressor streamed through is large: neither is left over
                relay::files::remove(path);
                relay::files::remove(relay::paths::join(relay::paths::tempDir(), "stream.tmp"));
                if (--(*remaining) == 0)
                {
                    // A dialog opened this close to the last one is dismissed
                    // with it: the answer goes where it stays readable, and in
                    // a file as well
                    relay::files::writeFile(relay::paths::join(relay::paths::logsDir(), "convert.txt"), *report);
                    this->reload();
                    std::string line = "Converted: ";
                    for (char c : *report)
                        line += (c == '\n') ? ' ' : c;
                    if (line.size() > 150)
                        line.resize(150);
                    this->status->setText(line);
                }
                });
            });
    }
}

void InstallTab::fromLink()
{
    askText("Install from a link", "A package (.nsp, .xci, .nsz) or a page of them", "",
        [this](std::string text)
        {
            while (!text.empty() && (text.back() == ' ' || text.back() == '\n'))
                text.pop_back();
            if (text.empty())
                return;
            if (text.find("://") == std::string::npos)
                text = "https://" + text;

            if (sources::isPackage(text))
            {
                download(text);
                return;
            }

            // A page: the files it lists, to pick from
            Source source;
            source.name    = http::host(text);
            source.url     = text;
            source.adapter = "auto";
            if (source.name.empty())
                source.name = text;
            pushScreen(catalogScreen(source), source.name);
        });
}

void InstallTab::handOff(const std::string& packagePath)
{
    Config& config = Config::get();
    const std::string found = dbi::find();
    if (found.empty())
    {
        askText("Where is DBI?", "The dbi.nro Relay NX hands installs to", config.dbiPath,
            [this](const std::string& text)
            {
                if (text.empty())
                    return;
                Config::get().dbiPath = text;
                Config::get().save();
                this->handOff(); });
        return;
    }

    dbi::Handoff handoff = dbi::chainload(found, packagePath);
    if (!handoff.ok)
    {
        notify("DBI not started", handoff.error);
        return;
    }

    // The loader starts DBI when this app is gone
    aurore::Application::quit();
}

} // namespace relay::ui
