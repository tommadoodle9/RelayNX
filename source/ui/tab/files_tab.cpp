// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — files: the card, as folders and packages

#include "ui/tab/files_tab.hpp"

#include "core/config.hpp"
#include "core/package.hpp"

namespace relay::ui
{

namespace
{

constexpr int ROW_UP = -1;

} // namespace

FilesTab::FilesTab()
{
    this->path = new aurore::Label();
    this->path->setFontSize(20);
    this->path->setMarginLeft(24);
    this->path->setMarginTop(12);
    this->path->setMarginBottom(8);
    this->addView(this->path);

    this->list = makeList(&this->source);
    this->addView(this->list);

    this->source.onSelect = [this](const Row& row)
    { this->choose(row); };

#ifdef __SWITCH__
    this->open("sdmc:/");
#else
    // The desktop build looks at the folder it keeps beside the app
    this->open(paths::appDir());
#endif
}

void FilesTab::open(const std::string& target)
{
    this->folder = target;
    this->atRoot = target == "sdmc:/" || target == "sdmc:" || target == "/" || target == paths::appDir();

    this->entries = files::list(this->folder);
    this->source.clear();

    std::string header = std::to_string(this->entries.size()) +
                         (this->entries.size() == 1 ? " entry" : " entries");
    int section = this->source.addSection(header);
    if (!this->atRoot)
    {
        Row up;
        up.title   = "..";
        up.detail  = "Up one folder";
        up.payload = ROW_UP;
        this->source.add(section, up);
    }

    for (size_t i = 0; i < this->entries.size(); i++)
    {
        const files::Entry& entry = this->entries[i];
        Row row;
        row.title   = entry.name + (entry.directory ? "/" : "");
        row.payload = static_cast<int>(i);
        row.opens   = entry.directory;

        if (entry.directory)
        {
            uint64_t inside = files::totalSize(entry.path);
            row.detail      = inside > 0 ? files::human(inside) : "Folder";
            row.badge       = "";
        }
        else
        {
            std::string ext = paths::extension(entry.name);
            row.detail      = files::human(entry.size);
            if (ext == "nsp" || ext == "xci" || ext == "nsz" || ext == "xcz")
                row.badge = "install";
            else if (ext == "nro")
                row.badge = "homebrew";
        }
        this->source.add(section, row);
    }

    if (this->entries.empty() && this->atRoot)
    {
        Row empty;
        empty.title  = "This folder is empty or cannot be read";
        empty.payload = -2;
        this->source.add(section, empty);
    }

    if (this->path)
        this->path->setText(paths::display(this->folder));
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
            this->open(paths::parent(this->folder));
        return;
    }

    const files::Entry entry = this->entries[static_cast<size_t>(row.payload)];
    if (entry.directory)
    {
        this->open(entry.path);
        return;
    }

    package::Package info = package::inspect(entry.path);
    std::string text      = files::human(info.size);
    if (!info.kind.empty())
        text += "   ·   " + info.kind;
    if (info.contents > 0)
        text += "\n" + std::to_string(info.contents) + " contents";
    if (info.ticket)
        text += ", with a ticket";

    std::string path = entry.path;
    confirm(entry.name, text, "Delete", [this, path]()
        {
            files::remove(path);
            this->reload(); });
}

} // namespace relay::ui
