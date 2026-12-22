// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the file operations the tabs share

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace relay::files
{

struct Entry
{
    std::string name;
    std::string path;
    bool directory = false;
    uint64_t size  = 0;
    uint64_t modified = 0; ///< seconds since the epoch, 0 when unknown
};

/// The entries of `dir`, folders first and then by name; empty when it cannot be read.
std::vector<Entry> list(const std::string& dir);

/// Makes `dir` and the folders above it.
bool makeDirs(const std::string& dir);

bool exists(const std::string& path);
bool isDirectory(const std::string& path);
/// The size of a file, 0 for a folder or something missing.
uint64_t size(const std::string& path);
/// When a file was last written, in seconds since the epoch; 0 when unknown.
uint64_t modified(const std::string& path);

/// The bytes of a whole file.
bool readFile(const std::string& path, std::string& out);
/// Writes a whole file, making its folder.
bool writeFile(const std::string& path, const std::string& data);

/// Moves a file within the card: the directory entry changes, nothing is
/// copied. False when the destination exists or the source does not.
bool moveFile(const std::string& from, const std::string& to);
/// Copies a file; `progress` gets the bytes written so far and the total.
bool copyFile(const std::string& from, const std::string& to, const std::function<void(uint64_t, uint64_t)>& progress = {});
/// Deletes a file, or a folder with everything in it.
bool remove(const std::string& path);
/// The bytes under a file or folder.
uint64_t totalSize(const std::string& path);

/// A name the card can hold: what is illegal on FAT (and would turn a name
/// into a path) becomes '-', trailing dots and spaces go, and it is cut to fit
/// with its extension kept.
std::string safeName(const std::string& name);

/// Whether the card can hold a file this big: asked of the volume itself,
/// since FAT32 stops at 4 GB and exFAT does not, and the console reports
/// neither. The question is put by making such a file and deleting it, which
/// costs no space (the data is never written).
bool canHold(const std::string& folder, uint64_t size);

/// The bytes free on the volume holding `path`, 0 when it cannot be read.
uint64_t freeSpace(const std::string& path);

/// "1.4 GB", "512 KB": a size as the console shows it.
std::string human(uint64_t bytes);
/// A count of bytes as an interface wants it, always the same width.
std::string humanRate(double bytesPerSecond);

} // namespace relay::files
