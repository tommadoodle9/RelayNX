// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — what a console calls itself: the numbers a shop or a repo asks
// for when a pairing is done by hand instead of with a code

#pragma once

#include <string>

namespace relay::console
{

struct Identity
{
    std::string serial;     ///< XAW10000000000
    std::string deviceId;   ///< 16 hex digits
    std::string firmware;   ///< "21.0.0"
    std::string model;      ///< "Switch", "Switch (OLED)", …
    bool read = false;      ///< false when the console would not say
};

/// Reads them. Needs the services the app starts with.
Identity identity();

/// The header a site takes a console by, instead of a password:
/// "Authorization: DeviceID <base64(serial:device id)>". The site documents
/// this as one of the ways its download route accepts — and it is the only
/// one that needs nothing typed. Empty when the console will not say, or for
/// a host that is not the site the app is for.
std::string deviceHeaderFor(const std::string& host);

/// Why a source on this host got no console header, in words — empty when the
/// header was built. A blanked serial or device id is the usual answer.
std::string deviceHeaderProblem(const std::string& host);

/// Why secure sites will refuse this console, in words — empty when its clock
/// is believable. A site's certificate has a first day, and a console whose
/// clock fell back to before it sees every site as not to be trusted.
std::string clockProblem();

} // namespace relay::console
