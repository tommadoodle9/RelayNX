// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the backlog, kept on the card one package a line

#include "core/backlog.hpp"

#include "core/config.hpp"
#include "core/files.hpp"

#include <cstdlib>

namespace relay::backlog
{

namespace
{

std::string filePath()
{
    return relay::paths::join(relay::paths::cacheDir(), "backlog.tsv");
}

std::vector<std::string> split(const std::string& line)
{
    std::vector<std::string> parts;
    size_t at = 0;
    while (true)
    {
        const size_t tab = line.find('\t', at);
        parts.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
        if (tab == std::string::npos)
            break;
        at = tab + 1;
    }
    return parts;
}

void save(const std::vector<Item>& items)
{
    std::string text;
    for (const Item& item : items)
        text += item.title + "\t" + item.url + "\t" + item.filename + "\t" + std::to_string(item.size) + "\n";
    relay::files::writeFile(filePath(), text);
}

} // namespace

std::vector<Item> all()
{
    std::vector<Item> items;
    std::string text;
    if (!relay::files::readFile(filePath(), text))
        return items;

    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string line = text.substr(at, end - at);
        at                     = end + 1;
        if (line.empty())
            continue;

        const std::vector<std::string> parts = split(line);
        if (parts.size() < 3 || parts[1].empty())
            continue;

        Item item;
        item.title    = parts[0];
        item.url      = parts[1];
        item.filename = parts[2];
        item.size     = parts.size() > 3 ? std::strtoull(parts[3].c_str(), nullptr, 10) : 0;
        items.push_back(std::move(item));
    }
    return items;
}

bool contains(const std::string& url)
{
    for (const Item& item : all())
        if (item.url == url)
            return true;
    return false;
}

void add(const Item& item)
{
    std::vector<Item> items = all();
    for (auto it = items.begin(); it != items.end();)
    {
        if (it->url == item.url)
            it = items.erase(it);
        else
            ++it;
    }
    items.push_back(item);
    save(items);
}

void remove(const std::string& url)
{
    std::vector<Item> items = all();
    for (auto it = items.begin(); it != items.end();)
    {
        if (it->url == url)
            it = items.erase(it);
        else
            ++it;
    }
    save(items);
}

} // namespace relay::backlog
