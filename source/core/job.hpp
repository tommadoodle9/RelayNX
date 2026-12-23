// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the job in hand: what is being installed or fetched right now,
// so the rail can say so on any tab

#pragma once

#include <cstdint>
#include <string>

namespace relay::job
{

struct State
{
    bool active = false;
    std::string title;  ///< the package, as the list calls it
    std::string stage;  ///< what is happening to it, in the app's words
    float fraction = 0.0f;
    /// Bytes a second, 0 while nothing is counted in bytes
    double rate = 0.0;
    uint64_t done = 0;
    uint64_t total = 0;
};

/// A job begins: its title, once. From any thread.
void started(const std::string& title);
/// What is happening to it now, and how far the whole of it is.
void staged(const std::string& stage);
void progress(float fraction, double rate = 0.0, uint64_t done = 0, uint64_t total = 0);
/// It is over, whether it worked or not.
void finished();

/// What the card draws. Safe to ask between frames.
State current();

} // namespace relay::job
