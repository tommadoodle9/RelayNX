// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the last few installs, kept on the card

#include "core/recent.hpp"

#include "core/config.hpp"
#include "core/files.hpp"

#include <cstdlib>
#include <ctime>

namespace relay::recent
{

namespace
{

std::string filePath()
{
    return relay::paths::join(relay::paths::cacheDir(), "recent.tsv");
}

void save(const std::vector<Entry>& entries)
{
    std::string text;
    for (const Entry& entry : entries)
        text += entry.name + "\t" + entry.titleId + "\t" + std::to_string(entry.at) + "\n";
    relay::files::writeFile(filePath(), text);
}

} // namespace

std::vector<Entry> all()
{
    std::vector<Entry> entries;
    std::string text;
    if (!relay::files::readFile(filePath(), text))
        return entries;

    size_t at = 0;
    while (at < text.size() && entries.size() < 6)
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string line = text.substr(at, end - at);
        at                     = end + 1;
        if (line.empty())
            continue;

        const size_t first = line.find('\t');
        const size_t last  = line.rfind('\t');
        if (first == std::string::npos || last == std::string::npos || last == first)
            continue;

        Entry entry;
        entry.name    = line.substr(0, first);
        entry.titleId = line.substr(first + 1, last - first - 1);
        entry.at      = std::strtoull(line.substr(last + 1).c_str(), nullptr, 10);
        if (!entry.name.empty())
            entries.push_back(std::move(entry));
    }
    return entries;
}

void remember(const std::string& name, const std::string& titleId)
{
    if (name.empty())
        return;

    std::vector<Entry> entries;
    Entry entry;
    entry.name    = name;
    entry.titleId = titleId;
    entry.at      = static_cast<uint64_t>(std::time(nullptr));
    entries.push_back(entry);

    for (const Entry& older : all())
    {
        if (older.name == name || entries.size() >= 6)
            continue;
        entries.push_back(older);
    }
    save(entries);
}

std::string nameOfFile(const std::string& file)
{
    std::string name = relay::paths::filename(file);

    // The card names a package for its tags: keep what is before the first
    const size_t tag = name.find('[');
    if (tag != std::string::npos)
        name.resize(tag);

    // Then the extension, if the tags were not there
    const std::string extension = relay::paths::extension(name);
    if (!extension.empty() && name.size() > extension.size())
        name.resize(name.size() - extension.size() - 1);

    while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        name.pop_back();
    while (!name.empty() && name.front() == ' ')
        name.erase(name.begin());
    return name;
}

} // namespace relay::recent
