// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the ticked games, a source and a title id a line

#include "core/picks.hpp"

#include "core/config.hpp"
#include "core/files.hpp"

#include <sstream>

namespace relay::picks
{

namespace
{

std::string filePath()
{
    return paths::join(paths::cacheDir(), "picked.tsv");
}

} // namespace

std::set<std::string> of(const std::string& url)
{
    std::set<std::string> ids;
    std::string text;
    files::readFile(filePath(), text);
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);)
        if (const size_t tab = line.rfind('\t'); tab != std::string::npos && line.compare(0, tab, url) == 0)
            ids.insert(line.substr(tab + 1));
    return ids;
}

void keep(const std::string& url, const std::set<std::string>& ids)
{
    std::string text;
    std::string kept;
    files::readFile(filePath(), text);
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);)
        if (const size_t tab = line.rfind('\t'); tab != std::string::npos && line.compare(0, tab, url) != 0)
            kept += line + "\n";
    for (const std::string& id : ids)
        kept += url + "\t" + id + "\n";
    files::writeFile(filePath(), kept);
}

} // namespace relay::picks
