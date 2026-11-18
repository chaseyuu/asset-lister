#include "strstore.h"
#include "cfx.h"
#include "pattern.h"
#include <windows.h>

typedef void* (*GetStreamingManager_t)();
typedef void* (*GetStreamingModule_t)(void* moduleMgr, const char* extension);
typedef uint32_t* (*FindModuleSlot_t)(void* module, uint32_t* out, const char* name);

static void* callManager(GetStreamingManager_t fn)
{
    __try { return fn(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static void* callModule(GetStreamingModule_t fn, void* mgr, const char* ext)
{
    // streaming::Manager::moduleMgr is at 0x1B8 in FiveM's exported Streaming.h layout.
    __try { return fn((uint8_t*)mgr + 0x1B8, ext); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static bool readBase(void* module, uint32_t* base)
{
    __try { *base = *(uint32_t*)((uint8_t*)module + 8); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool strModuleFor(const char* extension, StrModule* out)
{
    static auto mgrFn = (GetStreamingManager_t)cfxSymbol("gta-streaming-five.dll",
        "?GetInstance@Manager@streaming@@SAPEAV12@XZ");
    static auto modFn = (GetStreamingModule_t)cfxSymbol("gta-streaming-five.dll",
        "?GetStreamingModule@strStreamingModuleMgr@streaming@@QEAAPEAVstrStreamingModule@2@PEBD@Z");
    if (!mgrFn || !modFn) return false;
    void* mgr = callManager(mgrFn);
    if (!mgr) return false;
    void* module = callModule(modFn, mgr, extension);
    if (!module) return false;
    uint32_t base = 0;
    if (!readBase(module, &base)) return false;
    out->module = module;
    out->base = base;
    return true;
}

// No C++ objects (and no function-local static) in this frame, so SEH is allowed.
static uint32_t findSlotSafe(const StrModule& m, const char* key, int build)
{
    __try {
        if (!m.module || !key || !build) return 0xFFFFFFFF;
        void** vtable = *(void***)m.module;
        if (!vtable) return 0xFFFFFFFF;
        auto findSlot = (FindModuleSlot_t)vtable[build >= 2802 ? 8 : 2];
        if (!findSlot) return 0xFFFFFFFF;
        uint32_t local = 0xFFFFFFFF;
        findSlot(m.module, &local, key);
        if (local == 0xFFFFFFFF || m.base > 0xFFFFFFFFu - local) return 0xFFFFFFFF;
        return m.base + local;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0xFFFFFFFF; }
}

uint32_t strFindSlot(const StrModule& m, const char* key)
{
    // XBRVirtual inserts six methods at build 2802, making FindSlot vtable entry 8 there and
    // entry 2 on older builds (texoverride streaming.cpp:106).
    static const int build = runningGameBuild();
    return findSlotSafe(m, key, build);
}
