// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — what a console calls itself

#include "core/console.hpp"

#include <cstdio>
#include <ctime>
#include <string>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::console
{

namespace
{

std::string trim(const char* text, size_t length)
{
    size_t end = 0;
    while (end < length && text[end] != '\0')
        end++;
    while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\n' || text[end - 1] == '\r'))
        end--;
    return std::string(text, end);
}

std::string base64(const std::string& text)
{
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int value = 0;
    int bits  = -6;
    for (unsigned char c : text)
    {
        value = (value << 8) + c;
        bits += 8;
        while (bits >= 0)
        {
            out += table[(value >> bits) & 0x3F];
            bits -= 6;
        }
    }
    if (bits > -6)
        out += table[(value << (-bits)) & 0x3F];
    while (out.size() % 4)
        out += '=';
    return out;
}

} // namespace

std::string deviceHeaderFor(const std::string& host)
{
#ifdef __SWITCH__
    if (host.find("ultranx.ru") == std::string::npos)
        return "";

    const Identity who = identity();
    if (!who.read || who.serial.empty() || who.deviceId.empty())
        return "";
    return "Authorization: DeviceID " + base64(who.serial + ":" + who.deviceId);
#else
    (void)host;
    return "";
#endif
}

std::string deviceHeaderProblem(const std::string& host)
{
    if (host.find("ultranx.ru") == std::string::npos)
        return "";
#ifdef __SWITCH__
    const Identity who = identity();
    if (!who.read)
        return "this console's serial number could not be read (prodinfo blanked?)";
    if (who.serial.empty())
        return "this console reports no serial number";
    if (who.deviceId.empty())
        return "this console's device id could not be read";
#endif
    return "";
}

std::string clockProblem()
{
    // This build cannot be running before it was made. A day of slack, for a
    // build machine and a console on different sides of midnight
    std::tm made  = {};
    char month[4] = {};
    std::sscanf(__DATE__, "%3s %d %d", month, &made.tm_mday, &made.tm_year);
    made.tm_mon = static_cast<int>(std::string("JanFebMarAprMayJunJulAugSepOctNovDec").find(month)) / 3;
    made.tm_year -= 1900;

    const std::time_t now = std::time(nullptr);
    if (now >= std::mktime(&made) - 24 * 60 * 60)
        return "";

    char today[40] = {};
    std::strftime(today, sizeof(today), "%d %B %Y", std::localtime(&now));
    return "The console thinks it is " + std::string(today) + ". Secure sites cannot be trusted by a clock that "
           "is this far back, so nothing can be fetched.\n\nSet the date in System Settings, under System, then "
           "Date and Time, and start Relay NX again.";
}

Identity identity()
{
    Identity who;

#ifdef __SWITCH__
    SetSysSerialNumber serial = {};
    if (R_SUCCEEDED(setsysGetSerialNumber(&serial)))
    {
        who.serial = trim(serial.number, sizeof(serial.number));
        who.read   = !who.serial.empty();
    }

    u64 device = 0;
    if (R_SUCCEEDED(splGetConfig(SplConfigItem_DeviceId, &device)))
    {
        char buffer[20];
        std::snprintf(buffer, sizeof(buffer), "%016llX", static_cast<unsigned long long>(device));
        who.deviceId = buffer;
    }

    SetSysFirmwareVersion firmware = {};
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&firmware)))
        who.firmware = trim(firmware.display_version, sizeof(firmware.display_version));

    u64 hardware = 0;
    if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &hardware)))
    {
        switch (hardware)
        {
            case 0:
                who.model = "Switch";
                break;
            case 1:
                who.model = "Switch (development unit)";
                break;
            case 2:
                who.model = "Switch (retail, new)";
                break;
            case 4:
                who.model = "Switch Lite";
                break;
            case 5:
                who.model = "Switch (OLED)";
                break;
            default:
                who.model = "Switch (type " + std::to_string(hardware) + ")";
                break;
        }
    }
#else
    who.model = "desktop build";
#endif

    return who;
}

} // namespace relay::console
