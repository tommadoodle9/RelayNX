// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — start-up: the services the console gives an app, then the UI

#pragma once

namespace relay::app
{

/// Runs the app: services, window, main screen, frames. The return value is
/// what the process exits with.
int run();

/// True when the console started Relay NX as an application (title mode),
/// where save data of other applications and the network both work at their
/// best; false in applet mode, where the album starts it.
bool titleMode();

/// Keeps the console awake while a download or an install runs: a sleeping
/// screen closes the applet, and the transfer dies with it.
void keepAwake(bool on);

/// Writes logs/speed.txt in the background: the network, the card's own write
/// and read speed, and one stream against two from a fast server. Run at
/// launch; a slow download is only diagnosable against these numbers.
void writeSpeedReport();

} // namespace relay::app
