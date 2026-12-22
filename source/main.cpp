// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — where the app starts

#include "app.hpp"

#include <cstdlib>

// Aurore starts an app the same way on every platform it runs on: init(),
// a window, an activity, then frames until mainLoop() says stop.
int main(int, char**)
{
    return relay::app::run();
}
