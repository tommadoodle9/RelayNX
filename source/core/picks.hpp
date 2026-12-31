// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the games ticked in a catalogue, kept on the card until they are
// in: choosing twenty of them takes longer than anything that can go wrong

#pragma once

#include <set>
#include <string>

namespace relay::picks
{

/// The title ids ticked in the source at `url`.
std::set<std::string> of(const std::string& url);
void keep(const std::string& url, const std::set<std::string>& ids);

} // namespace relay::picks
