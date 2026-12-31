// The part of ReShade's add-on API that reshade_link.cpp uses: finding ReShade among the process's modules, the four
// exports it registers through, the API version it asks for, the one event it listens to and the one effect runtime
// call it makes. Copied from ReShade 6.8.0 (crosire/reshade, include/reshade.hpp: reshade::internal::
// get_reshade_module_handle, register_addon, register_event and their unregister twins; reshade_events.hpp:
// addon_event::reshade_begin_effects and its callback; reshade_api.hpp and reshade_api_device.hpp:
// effect_runtime::update_texture_bindings and the virtual functions before it; reshade_api_resource.hpp:
// resource_view), trimmed to those declarations and written as C; the values and layouts are unchanged.
//
// update_texture_bindings is called through effect_runtime's virtual function table: api_object declares 3 virtual
// functions, device_object 1, and update_texture_bindings is the 43rd of effect_runtime, so it is entry 46 (counted
// from 0). None of the three classes overloads a virtual function, so MSVC (ReShade's build) and the Itanium ABI (our
// clang) order the table alike. On x64 Windows a member function gets `this` as its first argument, as the call below
// passes it, and an 8-byte struct such as resource_view goes in a register like a uint64_t.
//
// Copyright (C) 2021 Patrick Mours
// SPDX-License-Identifier: BSD-3-Clause OR MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    RESHADE_API_VERSION = 20,                     // reshade.hpp
    RESHADE_EVENT_BEGIN_EFFECTS = 76,             // reshade_events.hpp, addon_event::reshade_begin_effects
    RESHADE_SLOT_UPDATE_TEXTURE_BINDINGS = 46,    // reshade_api.hpp, effect_runtime::update_texture_bindings
};

typedef struct { uint64_t handle; } reshade_resource_view;   // reshade::api::resource_view

// The exports (reshade.hpp, the RESHADE_API_LIBRARY_DECL declarations)
typedef bool (*reshade_register_addon_fn)(void *module, uint32_t api_version);   // ReShadeRegisterAddon
typedef void (*reshade_unregister_addon_fn)(void *module);                       // ReShadeUnregisterAddon
typedef void (*reshade_event_fn)(uint32_t ev, void *callback);   // ReShadeRegisterEvent, ReShadeUnregisterEvent

// addon_event::reshade_begin_effects: runtime is a reshade::api::effect_runtime, cmd_list a command_list
typedef void (*reshade_begin_effects_fn)(void *runtime, void *cmd_list, reshade_resource_view rtv,
                                         reshade_resource_view rtv_srgb);

// reshade.hpp get_reshade_module_handle: the module that exports ReShadeRegisterAddon and ReShadeUnregisterAddon.
// The kernel32 variant of module enumeration, as there.
BOOL WINAPI K32EnumProcessModules(HANDLE hProcess, HMODULE *lphModule, DWORD cb, LPDWORD lpcbNeeded);
static inline HMODULE reshade_module(void) {
    HMODULE modules[1024];
    DWORD num = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &num)) return NULL;
    if (num > sizeof(modules)) num = sizeof(modules);
    for (DWORD i = 0; i < num / sizeof(HMODULE); ++i)
        if (GetProcAddress(modules[i], "ReShadeRegisterAddon") && GetProcAddress(modules[i], "ReShadeUnregisterAddon"))
            return modules[i];
    return NULL;
}

// effect_runtime::update_texture_bindings(const char *semantic, resource_view srv, resource_view srv_srgb)
static inline void reshade_update_texture_bindings(void *runtime, const char *semantic, reshade_resource_view srv,
                                                   reshade_resource_view srv_srgb) {
    typedef void (*fn)(void *, const char *, reshade_resource_view, reshade_resource_view);
    ((fn)(*(void ***)runtime)[RESHADE_SLOT_UPDATE_TEXTURE_BINDINGS])(runtime, semantic, srv, srv_srgb);
}

#ifdef __cplusplus
}
#endif
