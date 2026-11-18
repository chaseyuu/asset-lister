#pragma once

#include <cstdint>

// Read-only access to the game's streaming store through FiveM's own exports, taken from
// texoverride src/streaming/streaming.cpp (resolveOccupiedSlotExports, findModuleSlotSafe).

struct StrModule
{
    void* module = nullptr;
    uint32_t base = 0;   // global index of the module's local index 0
};

// The streaming module for a file extension ("ydd", "ytd"). False if FiveM's exports are missing
// or the game has no module for it.
bool strModuleFor(const char* extension, StrModule* out);

// Global streaming index of `key` (a name without extension, e.g. "collection/stem") in the
// module, or 0xFFFFFFFF.
uint32_t strFindSlot(const StrModule& m, const char* key);
