// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — save data: what an app has saved, backed up to the card

#include "core/saves.hpp"

#include "core/config.hpp"
#include "core/files.hpp"
#include "core/titles.hpp"

#include <cstdio>
#include <ctime>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace relay::saves
{

namespace
{

#ifdef __SWITCH__
const char* MOUNT = "relaysave";

std::string clock(const char* format)
{
    time_t now  = time(nullptr);
    struct tm parts;
    localtime_r(&now, &parts);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), format, &parts);
    return buffer;
}

/// Copies a folder tree from one mount to another, counting files.
bool copyTree(const std::string& from, const std::string& to, uint64_t& files)
{
    if (!files::makeDirs(to))
        return false;
    for (const files::Entry& entry : files::list(from))
    {
        std::string target = paths::join(to, entry.name);
        if (entry.directory)
        {
            if (!copyTree(entry.path, target, files))
                return false;
        }
        else
        {
            if (!files::copyFile(entry.path, target))
                return false;
            files++;
        }
    }
    return true;
}

bool mountSave(const Save& save, bool readOnly)
{
    // Device saves belong to the console's own account: the first one found
    AccountUid uid = {};
    AccountUid uids[8];
    s32 total = 0;
    if (R_SUCCEEDED(accountListAllUsers(uids, 8, &total)) && total > 0)
        uid = uids[0];

    Result result = readOnly ? fsdevMountSaveDataReadOnly(MOUNT, save.titleId, uid)
                             : fsdevMountSaveData(MOUNT, save.titleId, uid);
    return R_SUCCEEDED(result);
}
#endif

} // namespace

std::vector<Save> list()
{
    std::vector<Save> all;

#ifdef __SWITCH__
    FsSaveDataInfoReader reader;
    if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User)))
        return all;

    FsSaveDataInfo info;
    s64 total = 0;
    while (R_SUCCEEDED(fsSaveDataInfoReaderRead(&reader, &info, 1, &total)) && total > 0)
    {
        if (info.save_data_type != FsSaveDataType_Account || info.application_id == 0)
            continue;

        Save save;
        save.titleId = info.application_id;
        save.name    = titles::nameOf(save.titleId);
        save.size    = info.size;
        all.push_back(std::move(save));
    }
    fsSaveDataInfoReaderClose(&reader);
#endif

    return all;
}

std::vector<Backup> backups()
{
    std::vector<Backup> all;
    for (const files::Entry& entry : files::list(paths::savesDir()))
    {
        if (!entry.directory)
            continue;
        Backup backup;
        backup.folder  = entry.path;
        backup.size    = files::totalSize(entry.path);
        backup.titleId = paths::filename(entry.path);
        // "<title id>-<date>" as backup() names them
        size_t dash = backup.titleId.find('-');
        if (dash != std::string::npos)
        {
            backup.when   = backup.titleId.substr(dash + 1);
            backup.titleId = backup.titleId.substr(0, dash);
        }
        all.push_back(std::move(backup));
    }
    return all;
}

bool backup(const Save& save, std::string& error, const std::function<void(const std::string&)>& progress)
{
#ifdef __SWITCH__
    if (progress)
        progress("Mounting the save");

    if (!mountSave(save, true))
    {
        error = "the console would not open this save (is Relay NX in applet mode?)";
        return false;
    }

    char hex[24];
    std::snprintf(hex, sizeof(hex), "%016llX", static_cast<unsigned long long>(save.titleId));
    std::string folder = paths::join(paths::savesDir(), std::string(hex) + "-" + clock("%Y%m%d-%H%M%S"));

    uint64_t files = 0;
    bool ok        = copyTree(std::string(MOUNT) + ":/", folder, files);
    fsdevUnmountDevice(MOUNT);

    if (!ok)
    {
        files::remove(folder);
        error = "the save could not be copied to the card";
        return false;
    }
    if (progress)
        progress("Backed up " + std::to_string(files) + " files");
    return true;
#else
    (void)save;
    (void)progress;
    error = "save data lives on a Switch";
    return false;
#endif
}

bool restore(const Backup& backup, std::string& error, const std::function<void(const std::string&)>& progress)
{
#ifdef __SWITCH__
    Save save;
    save.titleId = std::strtoull(backup.titleId.c_str(), nullptr, 16);
    save.name    = titles::nameOf(save.titleId);

    if (progress)
        progress("Mounting the save");

    if (!mountSave(save, false))
    {
        error = "the console would not open this save (is Relay NX in applet mode?)";
        return false;
    }

    if (progress)
        progress("Clearing the save");
    for (const files::Entry& entry : files::list(std::string(MOUNT) + ":/"))
        files::remove(entry.path);

    uint64_t files = 0;
    bool ok        = copyTree(backup.folder, std::string(MOUNT) + ":/", files);
    if (ok)
        fsdevCommitDevice(MOUNT);
    fsdevUnmountDevice(MOUNT);

    if (!ok)
    {
        error = "the backup could not be written back";
        return false;
    }
    if (progress)
        progress("Restored " + std::to_string(files) + " files");
    return true;
#else
    (void)backup;
    (void)progress;
    error = "save data lives on a Switch";
    return false;
#endif
}

} // namespace relay::saves
