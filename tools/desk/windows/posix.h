// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — what the install harness takes from POSIX, on Windows. Included
// ahead of every file of it

#pragma once

#ifdef __cplusplus

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <process.h>
#include "sys/statvfs.h"

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
/// SIGKILL: nothing runs on the way out, as when a card is pulled
#ifndef SIGKILL
#define SIGKILL 9
#endif
inline int relayRaise(int signal)
{
    if (signal == SIGKILL)
        _exit(137);
    return raise(signal);
}
#define raise relayRaise

inline void sync() { }

inline ptrdiff_t pwrite(int file, const void* bytes, size_t size, long long at)
{
    if (_lseeki64(file, at, SEEK_SET) != at)
        return -1;
    return _write(file, bytes, static_cast<unsigned>(size));
}

inline int setenv(const char* name, const char* value, int)
{
    return _putenv_s(name, value);
}

/// Aligned memory cannot go to free() here, and nothing in the harness needs
/// the alignment
inline void* aligned_alloc(size_t, size_t size)
{
    return std::malloc(size);
}

/// Files are bytes: a content written as text gains a byte at every newline
inline const int filesAreBytes = _set_fmode(_O_BINARY);

#endif
