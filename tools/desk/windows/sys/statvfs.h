// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — what POSIX has and Windows does not, for the desktop preview

#pragma once

#include <cstdint>
#include <direct.h>
#include <filesystem>

struct statvfs
{
    unsigned long f_bsize  = 1;
    unsigned long f_frsize = 1;
    uint64_t f_blocks      = 0;
    uint64_t f_bfree       = 0;
    uint64_t f_bavail      = 0;
};

/// Windows makes a folder without a mode
inline int mkdir(const char* path, int)
{
    return _mkdir(path);
}

inline int statvfs(const char* path, struct statvfs* out)
{
    std::error_code failed;
    const auto space = std::filesystem::space(path, failed);
    if (failed)
        return -1;
    *out          = {};
    out->f_blocks = space.capacity;
    out->f_bfree  = space.free;
    out->f_bavail = space.available;
    return 0;
}
