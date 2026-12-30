// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — files: the card, as folders and packages

#include "ui/tab/files_tab.hpp"

#include "core/config.hpp"
#include "core/package.hpp"

#include <aurore/cadran/ui/ui.hpp>

namespace relay::ui
{

namespace
{

constexpr int ROW_UP = -1;

} // namespace

FilesTab::FilesTab()
{
    this->header = new PageHeader("Files", "");
    this->addView(this->header);

    this->list = makeList(&this->source);
    this->addView(this->list);
    this->setDefaultFocusedIndex(1); // the rows, before the heading

    // B climbs back out of a folder; at the top it is the app's own
    this->list->registerAction("Up one folder", aurore::BUTTON_B, [this](aurore::View*) { return this->goUp(); });

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

#ifdef __SWITCH__
    this->open("sdmc:/");
#else
    // The desktop build looks at the folder it keeps beside the app
    this->open(paths::appDir());
#endif
}

bool FilesTab::goUp()
{
    if (this->atRoot)
        return false;
    this->open(paths::parent(this->folder));
    return true;
}

void FilesTab::open(const std::string& target)
{
    this->folder = target;
    this->atRoot = target == "sdmc:/" || target == "sdmc:" || target == "/" || target == paths::appDir();

    this->entries = files::list(this->folder);
    this->source.clear();

    const int section = this->source.addSection("");
    if (!this->atRoot)
    {
        Row up;
        up.title   = "Up one folder";
        up.glyph   = "caret-up";
        up.payload = ROW_UP;
        this->source.add(section, up);
    }

    for (size_t i = 0; i < this->entries.size(); i++)
    {
        const files::Entry& entry = this->entries[i];
        const std::string ext     = paths::extension(entry.name);
        const bool package        = ext == "nsp" || ext == "xci" || ext == "nsz" || ext == "xcz";

        // A folder is not measured: walking the whole card to say how big it
        // is took longer than opening it
        Row row;
        row.title   = entry.name;
        row.detail  = entry.directory ? "" : package ? "Package" : ext == "nro" ? "Homebrew" : "";
        row.badge   = entry.directory ? "" : files::human(entry.size);
        row.glyph   = entry.directory ? "folder" : package ? "download" : ext == "nro" ? "gamepad" : "file";
        row.payload = static_cast<int>(i);
        row.opens   = true;
        this->source.add(section, row);
    }

    if (this->entries.empty())
    {
        Row note;
        note.note   = true;
        note.glyph  = "folder";
        note.title  = "Nothing in here";
        note.detail = "This folder is empty, or it cannot be read.";
        this->source.add(section, note);
    }

    this->header->setDetail(paths::display(this->folder) + "  ·  " + std::to_string(this->entries.size()) +
                            (this->entries.size() == 1 ? " item" : " items"));
    this->list->reloadData();
}

void FilesTab::reload()
{
    this->open(this->folder);
}

void FilesTab::choose(const Row& row)
{
    if (row.payload < 0)
    {
        if (row.payload == ROW_UP)
            this->goUp();
        return;
    }

    const files::Entry entry = this->entries[static_cast<size_t>(row.payload)];
    if (entry.directory)
    {
        this->open(entry.path);
        return;
    }

    package::Package info = package::inspect(entry.path);
    std::string about          = files::human(info.size);
    if (info.contents > 0)
        about += "  ·  " + std::to_string(info.contents) + (info.contents == 1 ? " file inside" : " files inside");

    const std::string path = entry.path;
    ::ui::pick_actions(entry.name,
        { ::ui::Choice("Delete", [this, path, name = entry.name]()
            {
            ::ui::confirm_danger("Delete " + name + "?\n\nThis cannot be undone.", "Delete", [this, path]()
                {
                files::remove(path);
                toast("Deleted");
                this->reload(); }); },
            "trash", "", "", ::ui::Choice::Tone::DANGER) },
        about);
}

} // namespace relay::ui
