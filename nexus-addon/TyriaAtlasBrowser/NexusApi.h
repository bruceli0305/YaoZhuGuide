#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstddef>

// This minimal ABI mirrors the Nexus API v6 field order through Quick Access.
// Unused fields remain pointer-sized placeholders so the functions we call
// have the same offsets as the official Nexus API definition.
using NexusOpaqueFn = void (*)();
using NexusRenderFn = void (*)();
enum class NexusRenderType { PreRender, Render, PostRender, OptionsRender };
enum class NexusLogLevel : int { Warning = 2, Info = 3 };
using NexusLogFn = void (*)(NexusLogLevel, const char*, const char*);
using NexusKeybindHandlerFn = void (*)(const char*, bool);
using NexusRegisterKeybindFn = void (*)(
    const char*, NexusKeybindHandlerFn, const char*);
using NexusDeregisterKeybindFn = void (*)(const char*);
using NexusQuickAccessAddFn = void (*)(
    const char*, const char*, const char*, const char*, const char*);
using NexusQuickAccessRemoveFn = void (*)(const char*);
struct NexusTexture_t
{
    uint32_t Width;
    uint32_t Height;
    void* Resource;
};
using NexusTextureGetOrCreateFromResourceFn = NexusTexture_t* (*)(
    const char*, unsigned, HMODULE);

struct AddonAPI_t
{
    void* SwapChain;
    void* ImguiContext;
    void* ImguiMalloc;
    void* ImguiFree;
    void (*GUI_Register)(NexusRenderType, NexusRenderFn);
    void (*GUI_Deregister)(NexusRenderFn);
    NexusOpaqueFn RequestUpdate;
    NexusLogFn Log;
    NexusOpaqueFn GUI_SendAlert;
    void (*GUI_RegisterCloseOnEscape)(const char*, bool*);
    void (*GUI_DeregisterCloseOnEscape)(const char*);
    NexusOpaqueFn Paths_GetGameDirectory;
    const char* (*Paths_GetAddonDirectory)(const char*);
    NexusOpaqueFn Paths_GetCommonDirectory;
    NexusOpaqueFn MinHook_Create;
    NexusOpaqueFn MinHook_Remove;
    NexusOpaqueFn MinHook_Enable;
    NexusOpaqueFn MinHook_Disable;
    NexusOpaqueFn Events_Raise;
    NexusOpaqueFn Events_RaiseNotification;
    NexusOpaqueFn Events_RaiseTargeted;
    NexusOpaqueFn Events_RaiseNotificationTargeted;
    NexusOpaqueFn Events_Subscribe;
    NexusOpaqueFn Events_Unsubscribe;
    NexusOpaqueFn WndProc_Register;
    NexusOpaqueFn WndProc_Deregister;
    NexusOpaqueFn WndProc_SendToGameOnly;
    NexusOpaqueFn InputBinds_Invoke;
    NexusRegisterKeybindFn InputBinds_RegisterWithString;
    NexusOpaqueFn InputBinds_RegisterWithStruct;
    NexusDeregisterKeybindFn InputBinds_Deregister;
    NexusOpaqueFn GameBinds_PressAsync;
    NexusOpaqueFn GameBinds_ReleaseAsync;
    NexusOpaqueFn GameBinds_InvokeAsync;
    NexusOpaqueFn GameBinds_Press;
    NexusOpaqueFn GameBinds_Release;
    NexusOpaqueFn GameBinds_IsBound;
    NexusOpaqueFn DataLink_Get;
    NexusOpaqueFn DataLink_Share;
    NexusOpaqueFn Textures_Get;
    NexusOpaqueFn Textures_GetOrCreateFromFile;
    NexusTextureGetOrCreateFromResourceFn Textures_GetOrCreateFromResource;
    NexusOpaqueFn Textures_GetOrCreateFromURL;
    NexusOpaqueFn Textures_GetOrCreateFromMemory;
    NexusOpaqueFn Textures_LoadFromFile;
    NexusOpaqueFn Textures_LoadFromResource;
    NexusOpaqueFn Textures_LoadFromURL;
    NexusOpaqueFn Textures_LoadFromMemory;
    NexusQuickAccessAddFn QuickAccess_Add;
    NexusQuickAccessRemoveFn QuickAccess_Remove;
    NexusOpaqueFn QuickAccess_Notify;
    NexusOpaqueFn QuickAccess_AddContextMenu;
    NexusOpaqueFn QuickAccess_RemoveContextMenu;
};

static_assert(offsetof(AddonAPI_t, Log) == sizeof(void*) * 7);
static_assert(
    offsetof(AddonAPI_t, QuickAccess_Add) == sizeof(void*) * 48,
    "Nexus API field order changed before QuickAccess_Add");

using AddonLoadFn = void (*)(AddonAPI_t*);
using AddonUnloadFn = void (*)();

enum EAddonFlags
{
    AF_None = 0,
};

enum EUpdateProvider
{
    UP_None = 0,
    UP_GitHub = 2, // Nexus EUpdateProvider ABI: None=0, Raidcore=1, GitHub=2.
};

struct AddonVersion_t
{
    uint16_t Major;
    uint16_t Minor;
    uint16_t Build;
    uint16_t Revision;
};

struct AddonDefinition_t
{
    uint32_t Signature;
    uint32_t APIVersion;
    const char* Name;
    AddonVersion_t Version;
    const char* Author;
    const char* Description;
    AddonLoadFn Load;
    AddonUnloadFn Unload;
    EAddonFlags Flags;
    EUpdateProvider Provider;
    const char* UpdateLink;
};
