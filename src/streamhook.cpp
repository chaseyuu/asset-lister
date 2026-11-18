#include "streamhook.h"
#include "log.h"
#include "pattern.h"
#include "settings.h"
#include "MinHook.h"
#include <windows.h>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>

// rage registerRawStreamingFile: every file a server streams passes through here.
//   fileId  out: the global streaming index the file was registered under
//   name    the path the game will read the file from (a FiveM cache path)
//   asName  the name the game knows the file by ("collection/file.ydd" or "file.ydr")
typedef uint32_t* (*RegRaw_t)(uint32_t* fileId, const char* name, bool b1, const char* asName, bool b2);
static RegRaw_t o_regRaw = nullptr;

static volatile LONG g_calls = 0;
static volatile LONG g_nullName = 0;
static volatile LONG g_failed = 0;   // original returned 0xFFFFFFFF

// Name shapes, counted for the heartbeat line: does asName carry a collection, a '^', or neither.
enum Shape { SHAPE_SLOTTED, SHAPE_CARET, SHAPE_ROOT, SHAPE_NULL, SHAPE_COUNT };
static volatile LONG g_shapeCount[SHAPE_COUNT];

static CRITICAL_SECTION g_cs;
static std::unordered_map<uint32_t, std::string> g_modelByHash; // W2 lookup

uint32_t joaat(const char* s)
{
    uint32_t h = 0;
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c == '\\') c = '/';
        h += (uint8_t)c;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

bool modelNameForHash(uint32_t hash, std::string* out)
{
    EnterCriticalSection(&g_cs);
    auto it = g_modelByHash.find(hash);
    bool hit = it != g_modelByHash.end();
    if (hit && out) *out = it->second;
    LeaveCriticalSection(&g_cs);
    return hit;
}

static Shape shapeOf(const char* asName)
{
    if (!asName) return SHAPE_NULL;
    if (strchr(asName, '^')) return SHAPE_CARET;
    if (strchr(asName, '/') || strchr(asName, '\\')) return SHAPE_SLOTTED;
    return SHAPE_ROOT;
}

// "compcache:/<resource>/..." -> "<resource>". Other prefixes (platform:, citizen:) keep the prefix.
static std::string resourceOf(const char* name)
{
    if (!name) return std::string();
    const char* colon = strstr(name, ":/");
    if (!colon) return std::string();
    const char* a = colon + 2;
    const char* b = strpbrk(a, "/\\");
    if (!strncmp(name, "compcache:", 10)) return b ? std::string(a, (size_t)(b - a)) : std::string(a);
    return std::string(name, (size_t)(colon - name));
}

static void remember(const char* asName, const char* name)
{
    if (!asName) return;
    const char* file = strrchr(asName, '/');
    file = file ? file + 1 : asName;
    const char* dot = strrchr(file, '.');
    if (!dot || dot == file) return;

    std::string ext(dot + 1);
    for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    bool model = ext == "ydr" || ext == "yft";
    uint32_t hash = 0;
    if (model) {
        std::string stem(file, (size_t)(dot - file));
        hash = joaat(stem.c_str());
    }

    if (!model) return;
    std::string entry = std::string(asName) + "  resource=" + resourceOf(name);
    EnterCriticalSection(&g_cs);
    try { g_modelByHash.emplace(hash, std::move(entry)); }   // an allocation failure must not leave the lock held
    catch (...) {}
    LeaveCriticalSection(&g_cs);
}

static uint32_t* h_regRaw(uint32_t* fileId, const char* name, bool b1, const char* asName, bool b2)
{
    uint32_t* r = o_regRaw(fileId, name, b1, asName, b2);

    // Counted, never logged: no server file name goes to the diagnostics log.
    InterlockedIncrement(&g_calls);
    if (!asName) InterlockedIncrement(&g_nullName);
    if (!fileId || *fileId == 0xFFFFFFFF) InterlockedIncrement(&g_failed);
    InterlockedIncrement(&g_shapeCount[shapeOf(asName)]);
    // This runs inside game code: no C++ exception may leave it.
    try { remember(asName, name); }
    catch (...) {}
    return r;
}

bool installStreamHook()
{
    InitializeCriticalSection(&g_cs);
    // texoverride src/core/core.cpp: the same pattern, target 0x25 bytes before the match.
    const short PAT[] = { 0xB2,0x01,0x48,0x8B,0xCD,0x45,0x8A,0xE0,0x4D,0x0F,0x45,0xF9,0xE8 };
    int count = 0;
    uint8_t* p = scanModule(PAT, sizeof PAT / sizeof *PAT, &count);
    if (!p) { LOG("CORE", "registerRawStreamingFile pattern NOT FOUND; plugin disabled"); return false; }
    void* target = p - 0x25;
    LOG("CORE", "registerRawStreamingFile @ game+0x%llX (pattern matches: %d)", (unsigned long long)rva(target), count);
// Refuse a pattern that is not unique, as Cfx's hook::get_pattern does.
    if (count != 1) { LOG("CORE", "pattern matched %d times, not once; plugin disabled", count); return false; }
    if (!inGameCode(target)) { LOG("CORE", "hook target outside game code; plugin disabled"); return false; }

    MH_STATUS s = MH_Initialize();
    bool ownMh = s == MH_OK;
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
        LOG("CORE", "MH_Initialize: %s; plugin disabled", MH_StatusToString(s));
        return false;
    }
    s = MH_CreateHook(target, (void*)&h_regRaw, (void**)&o_regRaw);
    if (s != MH_OK) {
        LOG("CORE", "MH_CreateHook: %s; plugin disabled", MH_StatusToString(s));
        if (ownMh) MH_Uninitialize();
        return false;
    }
    s = MH_EnableHook(target);   // this hook only, never MH_ALL_HOOKS
    if (s != MH_OK) {
        LOG("CORE", "MH_EnableHook: %s; plugin disabled", MH_StatusToString(s));
        MH_RemoveHook(target);
        if (ownMh) MH_Uninitialize();
        return false;
    }
    LOG("CORE", "stream hook LIVE");
    return true;
}

void streamHookHeartbeat()
{
    size_t models;
    EnterCriticalSection(&g_cs);
    models = g_modelByHash.size();
    LeaveCriticalSection(&g_cs);
    LOG("BEAT", "stream calls=%ld (slotted=%ld caret=%ld root=%ld null-asName=%ld) failed=%ld models=%zu",
        (long)g_calls, (long)g_shapeCount[SHAPE_SLOTTED], (long)g_shapeCount[SHAPE_CARET],
        (long)g_shapeCount[SHAPE_ROOT], (long)g_shapeCount[SHAPE_NULL], (long)g_failed, models);
}
