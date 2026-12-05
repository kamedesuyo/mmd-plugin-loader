#pragma once

#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MMD_D3D9_PLUGIN_ABI_VERSION 1u

// Priority controls D3D9 chain order (lower = outer/closer to MME, higher = inner/closer to GPU).
// Recommended bands:
//   100 : Performance/state filters & texture accelerators (e.g. mmd-turbo)
//   500 : Rendering/scene plugins (e.g. mmd-frame-drop)
//   900 : Backend translators / diagnostics
typedef struct MmdD3D9PluginInfo {
    uint32_t structSize;
    uint32_t abiVersion;
    int32_t  priority;
    uint32_t flags;
    const char *name;
    const char *version;
} MmdD3D9PluginInfo;

typedef int  (WINAPI *PFN_MmdD3D9Plugin_Query)(MmdD3D9PluginInfo *info);
typedef void (WINAPI *PFN_MmdD3D9Plugin_SetNext)(HMODULE nextD3D9);
typedef void (WINAPI *PFN_MmdD3D9Plugin_OnLoad)(HMODULE loaderModule);

#ifdef __cplusplus
}
#endif
