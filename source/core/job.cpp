// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the job in hand, written by the work and read by the card

#include "core/job.hpp"

#include <mutex>

namespace relay::job
{

namespace
{

std::mutex lock;
State state;

} // namespace

void started(const std::string& title)
{
    std::lock_guard<std::mutex> guard(lock);
    state          = State{};
    state.active   = true;
    state.title    = title;
}

void staged(const std::string& stage)
{
    std::lock_guard<std::mutex> guard(lock);
    state.stage = stage;
}

void progress(float fraction, double rate, uint64_t done, uint64_t total)
{
    std::lock_guard<std::mutex> guard(lock);
    state.fraction = fraction < 0.0f ? 0.0f : (fraction > 1.0f ? 1.0f : fraction);
    state.rate     = rate;
    state.done     = done;
    state.total    = total;
}

void finished()
{
    std::lock_guard<std::mutex> guard(lock);
    state = State{};
}

State current()
{
    std::lock_guard<std::mutex> guard(lock);
    return state;
}

} // namespace relay::job
