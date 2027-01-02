// SPDX-License-Identifier: GPL-3.0-or-later
// A stand-in for libnx, for the desk only.
//
// `source/core/install.cpp` writes a package into the content manager behind
// `#ifdef __SWITCH__`. Compiled against this header — and only this file is
// compiled that way — the real install code runs on a workstation with the
// content manager replaced by a directory: one file per content id, and a
// journal of every call, in order. Nothing here is part of the app: it is
// built into `relaynx-harness` alone (the desktop target the tests drive).
//
// The signatures are libnx's, copied so that the same call sites compile
// unchanged. What the fake does with them is defined in fake_ncm.cpp.

#pragma once

#include <cstddef>
#include <cstdint>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

typedef u32 Result;

typedef struct
{
    u8 uuid[0x10];
} Uuid;

/// What libnx's result macros decode: a module and a description
#define MAKERESULT(module, description) \
    ((((module) &0x1FF) << 0) | (((description) &0x3FFF) << 9) | ((0) << 25))
#define R_SUCCEEDED(res) ((res) == 0)
#define R_FAILED(res) ((res) != 0)

enum
{
    Module_Libnx = 345,
    LibnxError_OutOfMemory = 2,
};

/// "the content manager refused this", the number install.cpp quotes for a
/// placeholder that cannot be referenced
inline constexpr Result RESULT_NCM_BAD = MAKERESULT(Module_Libnx, 0x805);

typedef struct
{
    s32 handle;
} Service;

/// A buffer as the hipc marshaller takes it
typedef struct
{
    void* ptr;
    size_t size;
} SfBuffer;

typedef struct
{
    u8 attr0;
    u8 attr1;
    u8 attr2;
    u8 attr3;
    u8 attr4;
    u8 attr5;
    u8 attr6;
    u8 attr7;
} SfBufferAttrs;

typedef struct
{
    SfBufferAttrs buffer_attrs;
    SfBuffer buffers[8];
} SfDispatchParams;

enum
{
    SfBufferAttr_In         = 1,
    SfBufferAttr_Out        = 2,
    SfBufferAttr_HipcMapAlias = 4,
};

namespace fakelib
{
/// The journal every call lands in; false when the jail is not set up
bool live();
void event(const char* line);
/// One call, returned as a result code: the jail decides whether it works
Result dispatch(s32 command);
} // namespace fakelib

/// The NCM and NS types install.cpp names, in libnx's layout
typedef enum
{
    NcmStorageId_None          = 0,
    NcmStorageId_Host          = 1,
    NcmStorageId_GameCard      = 2,
    NcmStorageId_BuiltInSystem = 3,
    NcmStorageId_BuiltInUser   = 4,
    NcmStorageId_SdCard        = 5,
    NcmStorageId_Any           = 6,
} NcmStorageId;

typedef enum
{
    NcmContentType_Meta             = 0,
    NcmContentType_Program          = 1,
    NcmContentType_Data             = 2,
    NcmContentType_Control          = 3,
    NcmContentType_HtmlDocument     = 4,
    NcmContentType_LegalInformation = 5,
    NcmContentType_DeltaFragment    = 6,
} NcmContentType;

typedef enum
{
    NcmContentMetaType_Application  = 0x80,
    NcmContentMetaType_Patch        = 0x81,
    NcmContentMetaType_AddOnContent = 0x82,
} NcmContentMetaType;

typedef enum
{
    NcmContentInstallType_Full         = 0,
    NcmContentInstallType_FragmentOnly = 1,
} NcmContentInstallType;

typedef struct
{
    u8 c[0x10];
} NcmContentId;

typedef struct
{
    Uuid uuid;
} NcmPlaceHolderId;

typedef struct
{
    u64 id;
    u32 version;
    u8 type;
    u8 install_type;
    u8 padding[2];
} NcmContentMetaKey;

typedef struct
{
    NcmContentMetaKey key;
    u64 application_id;
} NcmApplicationContentMetaKey;

typedef struct
{
    NcmContentId content_id;
    u32 size_low;
    u8 size_high;
    u8 attr;
    u8 content_type;
    u8 id_offset;
} NcmContentInfo;

typedef struct
{
    Service s;
} NcmContentStorage;

typedef struct
{
    Service s;
} NcmContentMetaDatabase;

typedef struct
{
    u64 application_id;
    u8 last_event;
    u8 attributes;
    u8 reserved[6];
    u64 last_updated;
} NsApplicationRecord;

typedef struct
{
    u8 meta_type;
    u8 storageID;
    u8 rights_check;
    u8 reserved;
    u32 version;
    u64 application_id;
} NsApplicationContentMetaStatus;

typedef struct
{
    u64 application_id;
    u8 unk_x8[0x4];
    u32 flags;
    u8 rest[0x40];
} NsApplicationView;

typedef struct
{
    u32 state[8];
    u64 length;
    size_t filled;
    u8 block[64];
    u8 digest[0x20];
} Sha256Context;

/// SHA-256, the one piece of libnx this path really leans on
void sha256ContextCreate(Sha256Context* ctx);
void sha256ContextUpdate(Sha256Context* ctx, const void* data, size_t size);
void sha256ContextGetHash(Sha256Context* ctx, void* hash);

Result smGetService(Service* service, const char* name);
void serviceClose(Service* service);
Result nsGetApplicationManagerInterface(Service* service);
Result serviceDispatchImpl(Service* service, u32 command, const void* in, size_t inSize, void* out, size_t outSize,
    SfDispatchParams params);

/// `serviceDispatchIn(service, cmd, arg, .buffer_attrs = {...}, .buffers = {...})`
#define serviceDispatchIn(service, command, argument, ...)                                     \
    serviceDispatchImpl((service), (command), &(argument), sizeof(argument), nullptr, 0,        \
        SfDispatchParams{ __VA_ARGS__ })

#define serviceDispatchInOut(service, command, argument, answer, ...)                          \
    serviceDispatchImpl((service), (command), &(argument), sizeof(argument), &(answer),         \
        sizeof(answer), SfDispatchParams{ __VA_ARGS__ })

template <class T> Result serviceDispatchOut(Service* service, u32 command, T& out)
{
    out = T{};
    return serviceDispatchImpl(service, command, nullptr, 0, &out, sizeof(out), SfDispatchParams{});
}

Result ncmOpenContentStorage(NcmContentStorage* out, NcmStorageId where);
void ncmContentStorageClose(NcmContentStorage* storage);
Result ncmContentStorageGeneratePlaceHolderId(NcmContentStorage* storage, NcmPlaceHolderId* out);
Result ncmContentStorageCreatePlaceHolder(NcmContentStorage* storage, const NcmContentId* id,
    const NcmPlaceHolderId* placeholder, s64 size);
Result ncmContentStorageDeletePlaceHolder(NcmContentStorage* storage, const NcmPlaceHolderId* placeholder);
Result ncmContentStorageWritePlaceHolder(NcmContentStorage* storage, const NcmPlaceHolderId* placeholder, u64 offset,
    const void* data, size_t size);
Result ncmContentStorageRegister(NcmContentStorage* storage, const NcmContentId* id, const NcmPlaceHolderId* placeholder);
Result ncmContentStorageDelete(NcmContentStorage* storage, const NcmContentId* id);
Result ncmContentStorageHas(NcmContentStorage* storage, bool* out, const NcmContentId* id);

Result ncmOpenContentMetaDatabase(NcmContentMetaDatabase* out, NcmStorageId where);
void ncmContentMetaDatabaseClose(NcmContentMetaDatabase* database);
Result ncmContentMetaDatabaseSet(NcmContentMetaDatabase* database, const NcmContentMetaKey* key, const void* data, u64 size);
Result ncmContentMetaDatabaseGet(NcmContentMetaDatabase* database, const NcmContentMetaKey* key, u64* outSize, void* out,
    u64 outSize2);
Result ncmContentMetaDatabaseRemove(NcmContentMetaDatabase* database, const NcmContentMetaKey* key);
Result ncmContentMetaDatabaseList(NcmContentMetaDatabase* database, s32* total, s32* written, NcmContentMetaKey* keys,
    s32 count, NcmContentMetaType type, u64 id, u64 idMin, u64 idMax, NcmContentInstallType installType);
Result ncmContentMetaDatabaseGetLatestContentMetaKey(NcmContentMetaDatabase* database, NcmContentMetaKey* out, u64 id);
Result ncmContentMetaDatabaseListApplication(NcmContentMetaDatabase* database, s32* total, s32* written,
    NcmApplicationContentMetaKey* keys, s32 count, NcmContentMetaType type);
Result ncmContentMetaDatabaseListContentInfo(NcmContentMetaDatabase* database, s32* written, NcmContentInfo* info,
    s32 count, const NcmContentMetaKey* key, s32 start);
Result ncmContentMetaDatabaseHas(NcmContentMetaDatabase* database, bool* out, const NcmContentMetaKey* key);
Result ncmContentMetaDatabaseGetSize(NcmContentMetaDatabase* database, u64* out, const NcmContentMetaKey* key);
Result ncmContentMetaDatabaseCommit(NcmContentMetaDatabase* database);

/// The versions the console insists on: RELAY_FAKE_LAUNCH_VERSION for every
/// title, until one is pushed
Result avmInitialize();
void avmExit();
Result avmGetLaunchRequiredVersion(u64 application, u32* version);
Result avmPushLaunchVersion(u64 application, u32 version);

inline u32 hosversionGet() { return 0x160000; }
#define HOSVER_MAJOR(version) (((version) >> 16) & 0xFF)
#define HOSVER_MINOR(version) (((version) >> 8) & 0xFF)
#define HOSVER_MICRO(version) ((version) & 0xFF)

Result nsListApplicationRecord(NsApplicationRecord* records, s32 count, s32 offset, s32* out);
Result nsIsGameCardInserted(bool* out);
Result nsListApplicationIdOnGameCard(u64* ids, s32 count, s32* total);
Result nsListApplicationContentMetaStatus(u64 application, s32 index, NsApplicationContentMetaStatus* list, s32 count,
    s32* total);
Result nsGetApplicationView(NsApplicationView* views, const u64* ids, s32 count);

typedef struct
{
    u8 raw[0x4000];
} NacpStruct;

typedef struct
{
    NacpStruct nacp;
    u8 icon[0x20000];
} NsApplicationControlData;

typedef enum
{
    NsApplicationControlSource_CacheOnly  = 0,
    NsApplicationControlSource_Storage    = 1,
    NsApplicationControlSource_StorageOnly = 2,
} NsApplicationControlSource;

Result nsGetApplicationControlData(NsApplicationControlSource source, u64 id, NsApplicationControlData* buffer, size_t size,
    u64* actual_size);
Result nsDeleteApplicationEntity(u64 applicationId);
