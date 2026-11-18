#include "tattoos.h"
#include "rawtable.h"
#include "streamhook.h"
#include "texopath.h"
#include "names.h"
#include "pattern.h"
#include "settings.h"
#include "out.h"
#include "log.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// From FiveM's EntityExtraNatives.cpp (GET_PED_DECORATIONS):
//   PedIdOffset          *(int*)(pattern - 2): where a CPed keeps its uint16 replay buffer index
//   CReplayPedExtension  rip-relative global at pattern + 3 (7-byte instruction)
//   PedEntry             0x7D8 bytes; OverlayEntry[87] at +0xB8 (0x14 each: collection hash,
//                        overlay hash, ...); overlay count at +0x784
// From FiveM's PatchTattooSort.cpp, as texoverride's placement.cpp uses it:
//   PedDecorationManager instance and the offset of its collections array (0xA0-byte
//   collections, name hash at +0x10)

static int32_t  g_pedIdOff = 0;
static uint8_t** g_replayExt = nullptr;
static uint8_t** g_decorMgr = nullptr;
static int32_t  g_decorCollOff = 0;
static volatile LONG g_listReady = 0, g_resolveReady = 0;
static bool g_located = false;

static const uint32_t kEntrySize = 0x7D8, kEntriesOff = 0xB8, kEntryStride = 0x14, kCountOff = 0x784, kMaxEntries = 87;

// The comparator is a rel32 target: check it lies in game code, then read under SEH.
static bool readComparator(uint8_t* comparator, uint8_t*** mgr, int32_t* off)
{
    if (!inGameCode(comparator)) return false;
    __try {
        *mgr = (uint8_t**)(comparator + 7 + *(int32_t*)(comparator + 3));
        *off = *(int32_t*)(comparator + 7 + 3);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static void locate()
{
    g_located = true;
    // 1. ped -> replay buffer index offset
    const short PAT_ID[] = { 0x00,0x00,0x66,0x85,0xC0,0x78,-1,0x0F,0xBF,0xC8,0x0F,0xB7,0x05,-1,-1,-1,-1,0x3B,0xC8,0x7D,-1,0x44,0x8B,0xC1 };
    // 2. the CReplayPedExtension pointer
    const short PAT_EXT[] = { 0x4C,0x03,0x05,-1,-1,-1,-1,0xEB,0x03,0x4D,0x8B,0xC3 };
    // 3. PedDecorationManager (PatchTattooSort.cpp)
    const short PAT_MGR[] = { 0x41,0x0F,0xB7,0xDE,0x4C,0x8D,0x0D,-1,-1,-1,-1,0x41,0xB8 };
    int nId = 0, nExt = 0, nMgr = 0;
    uint8_t* pId = scanModule(PAT_ID, sizeof PAT_ID / sizeof *PAT_ID, &nId);
    uint8_t* pExt = scanModule(PAT_EXT, sizeof PAT_EXT / sizeof *PAT_EXT, &nExt);
    uint8_t* pMgr = scanModule(PAT_MGR, sizeof PAT_MGR / sizeof *PAT_MGR, &nMgr);
    LOG("TATTOO", "pattern pedId %s (matches %d), replay %s (matches %d), decoration manager %s (matches %d)",
        pId ? "found" : "NOT FOUND", nId, pExt ? "found" : "NOT FOUND", nExt, pMgr ? "found" : "NOT FOUND", nMgr);

    if (pId && pExt && nId == 1 && nExt == 1) {
        int32_t off = *(int32_t*)(pId - 2);
        uint8_t** ext = (uint8_t**)(pExt + 7 + *(int32_t*)(pExt + 3));
        if (off > 0x100 && off < 0x4000) {
            g_pedIdOff = off;
            g_replayExt = ext;
            InterlockedExchange(&g_listReady, 1);
            LOG("TATTOO", "decoration list: ped+0x%X index, table at game+0x%llX", off, (unsigned long long)rva(ext));
        }
        else LOG("TATTOO", "ped index offset 0x%X failed its sanity check; tattoos disabled", off);
    }
    else LOG("TATTOO", "decoration list patterns missing or not unique; tattoos disabled");

    if (pMgr && nMgr == 1) {
        uint8_t* comparator = pMgr + 11 + *(int32_t*)(pMgr + 7);
        uint8_t** mgr = nullptr;
        int32_t off = 0;
        if (readComparator(comparator, &mgr, &off) && off > 0 && off <= 0x10000) {
            g_decorMgr = mgr;
            g_decorCollOff = off;
            InterlockedExchange(&g_resolveReady, 1);
            LOG("TATTOO", "decoration manager at game+0x%llX, collections at +0x%X", (unsigned long long)rva(mgr), off);
        }
        else LOG("TATTOO", "decoration manager offset 0x%X failed its sanity check; tattoo names disabled", off);
    }
    else LOG("TATTOO", "decoration manager pattern missing or not unique; tattoo names disabled");
}

struct Decor { uint32_t coll, overlay; };

// No C++ objects in this frame: SEH guards the whole read.
static int readListSafe(uint8_t* ped, Decor* out, int cap)
{
    __try {
        uint16_t idx = *(uint16_t*)(ped + g_pedIdOff);
        uint8_t* table = *g_replayExt;
        if (!table || idx == 0xFFFF) return 0;
        uint8_t* entry = table + (size_t)idx * kEntrySize;
        uint32_t count = *(uint32_t*)(entry + kCountOff);
        if (count > kMaxEntries) return -1;   // not a decoration entry: refuse rather than guess
        int n = 0;
        for (uint32_t i = 0; i < count && n < cap; ++i) {
            uint8_t* e = entry + kEntriesOff + i * kEntryStride;
            out[n].coll = *(uint32_t*)e;
            out[n].overlay = *(uint32_t*)(e + 4);
            if (out[n].overlay) ++n;
        }
        return n;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// PedDecorationPreset: nameHash, txdHash, txtHash, zone. The overlay hash is searched for and
// accepted only when the next word is the joaat of a known tattoo file.

struct TatFile { std::string file, resource; };
static std::unordered_map<uint32_t, TatFile> g_byTxdHash;   // joaat(file stem) -> file
static bool g_fileMap = false;

struct Resolved { std::string file, resource, zone; uint32_t txd = 0; bool server = false; bool done = false; };
static SRWLOCK g_resLock = SRWLOCK_INIT;
static std::unordered_map<uint64_t, Resolved> g_res;   // (coll << 32) | overlay
static std::vector<uint64_t> g_pending;

static const char* kZone[] = { "Torso", "Head", "Left arm", "Right arm", "Left leg", "Right leg", "Badges" };

static bool knownTxd(uint32_t h) { return g_byTxdHash.count(h) != 0; }

// One candidate preset array, under its own SEH; returns the byte offset of the overlay hash
// whose next word is accepted by `ok`, or -1.
static int scanPresetsSafe(uint8_t* P, uint32_t bytes, uint32_t overlay, bool (*ok)(uint32_t))
{
    __try {
        for (uint32_t j = 0; j + 16 <= bytes; j += 4)
            if (*(uint32_t*)(P + j) == overlay && ok(*(uint32_t*)(P + j + 4))) return (int)j;
        return -1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

static bool readWordsSafe(const uint8_t* p, uint32_t* a, uint32_t* b)
{
    __try { *a = *(const uint32_t*)p; *b = *(const uint32_t*)(p + 8); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool collectionSafe(uint32_t coll, uint8_t** outColl)
{
    __try {
        uint8_t* mgr = *g_decorMgr;
        if (!mgr) return false;
        uint8_t* arr = *(uint8_t**)(mgr + g_decorCollOff);
        uint16_t cnt = *(uint16_t*)(mgr + g_decorCollOff + 8);
        if (!arr || !cnt || cnt > 1000) return false;
        for (uint16_t i = 0; i < cnt; ++i)
            if (*(uint32_t*)(arr + (size_t)i * 0xA0 + 0x10) == coll) { *outColl = arr + (size_t)i * 0xA0; return true; }
        return false;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool arraySlotSafe(uint8_t* coll, uint32_t o, uint8_t** P, uint16_t* n)
{
    __try { *P = *(uint8_t**)(coll + o); *n = *(uint16_t*)(coll + o + 8); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool g_baseOk(uint32_t h) { return !baseNameForHash(h).empty(); }

static Resolved resolve(uint64_t key)
{
    Resolved r;
    r.done = true;
    uint32_t coll = (uint32_t)(key >> 32), overlay = (uint32_t)key;
    uint8_t* c = nullptr;
    if (!g_resolveReady || !collectionSafe(coll, &c)) return r;
    for (int pass = 0; pass < 2; ++pass) {
        bool (*ok)(uint32_t) = pass == 0 ? knownTxd : g_baseOk;
        if (pass == 1 && !g_set.baseGameNames) break;
        for (uint32_t o = 0; o + 10 <= 0xA0; o += 8) {
            uint8_t* P = nullptr;
            uint16_t n = 0;
            if (!arraySlotSafe(c, o, &P, &n) || (uintptr_t)P < 0x10000 || !n || n > 4000) continue;
            int j = scanPresetsSafe(P, (uint32_t)n * 0x100, overlay, ok);
            if (j < 0) continue;
            uint32_t txd = 0, zone = 0;
            if (!readWordsSafe(P + j + 4, &txd, &zone)) continue;
            r.txd = txd;
            if (zone < 7) r.zone = kZone[zone];
            if (pass == 0) { const TatFile& f = g_byTxdHash[txd]; r.file = f.file; r.resource = f.resource; r.server = true; }
            else { r.file = baseNameForHash(txd); r.resource = "base game"; }
            return r;
        }
    }
    return r;
}

static void buildFileMap()
{
    std::vector<TattooFile> list;
    if (!tattooFileList(&list)) return;
    for (auto& t : list) {
        std::string stem = t.file.substr(0, t.file.find_last_of('.'));
        for (auto& ch : stem) ch = (char)tolower((unsigned char)ch);
        g_byTxdHash[joaat(stem.c_str())] = { t.file, t.resource };
    }
    g_fileMap = true;
    LOG("TATTOO", "tattoo file map: %zu server tattoo files", g_byTxdHash.size());
}

void tattoosBackground()
{
    if (!g_located) locate();
    if (!g_fileMap) buildFileMap();
    if (!g_fileMap) return;   // the server's file list is not read yet; overlays wait
    std::vector<uint64_t> todo;
    AcquireSRWLockExclusive(&g_resLock);
    todo.swap(g_pending);
    ReleaseSRWLockExclusive(&g_resLock);
    for (uint64_t key : todo) {
        Resolved r = resolve(key);
        if (r.file.empty())
            LOG("TATTOO", "overlay 0x%08X (collection 0x%08X): no tattoo file found", (uint32_t)key, (uint32_t)(key >> 32));
        AcquireSRWLockExclusive(&g_resLock);
        g_res[key] = r;
        ReleaseSRWLockExclusive(&g_resLock);
    }
}

static std::vector<uint64_t> g_tatCur;   // sorted keys
static bool g_tatKnown = false;

static bool lookupRes(uint64_t key, Resolved* out)
{
    AcquireSRWLockShared(&g_resLock);
    auto it = g_res.find(key);
    bool have = it != g_res.end();
    if (have) *out = it->second;
    ReleaseSRWLockShared(&g_resLock);
    return have;
}

static std::string describe(uint64_t key)
{
    Resolved r;
    char b[160];
    if (!lookupRes(key, &r)) {
        _snprintf_s(b, _TRUNCATE, "overlay 0x%08X (name being looked up)", (uint32_t)key);
        return b;
    }
    if (r.file.empty()) {
        _snprintf_s(b, _TRUNCATE, "overlay 0x%08X (not a server tattoo file)", (uint32_t)key);
        return b;
    }
    std::string s = r.file + "  (" + r.resource + ")";
    if (!r.zone.empty()) s = r.zone + ": " + s;
    return s;
}

void tattoosFrame(void* localPed, bool full)
{
    if (!g_listReady || !localPed) return;
    Decor d[kMaxEntries];
    int n = readListSafe((uint8_t*)localPed, d, (int)kMaxEntries);
    if (n < 0) return;
    std::vector<uint64_t> now;
    for (int i = 0; i < n; ++i) now.push_back(((uint64_t)d[i].coll << 32) | d[i].overlay);
    std::sort(now.begin(), now.end());
    now.erase(std::unique(now.begin(), now.end()), now.end());

    // names: queue every overlay not seen before for the background thread
    {
        AcquireSRWLockExclusive(&g_resLock);
        for (uint64_t k : now)
            if (!g_res.count(k) && std::find(g_pending.begin(), g_pending.end(), k) == g_pending.end()) g_pending.push_back(k);
        ReleaseSRWLockExclusive(&g_resLock);
    }

    static std::vector<uint64_t> pend;
    static bool pending = false;
    if (g_tatKnown && !full && now == g_tatCur) { pending = false; return; }
    if (!pending || now != pend) { pend = now; pending = true; return; }
    pending = false;

    auto has = [](const std::vector<uint64_t>& v, uint64_t k) { return std::binary_search(v.begin(), v.end(), k); };
    if (!g_tatKnown || full) {
        flow("TATTOO", "Tattoos on your character: %zu", now.size());
        for (uint64_t k : now) flow("TATTOO", "%s", describe(k).c_str());
    }
    else {
        for (uint64_t k : now) if (!has(g_tatCur, k)) flow("TATTOO", "added    %s", describe(k).c_str());
        for (uint64_t k : g_tatCur) if (!has(now, k)) flow("TATTOO", "removed  %s", describe(k).c_str());
    }
    g_tatCur = now;
    g_tatKnown = true;
}

std::string tattoosSnapshotText()
{
    std::string out = "\r\n  TATTOOS\r\n  -------\r\n";
    if (!g_listReady) return out + "  Not available: the decoration list was not found on this game build.\r\n";
    if (!g_tatKnown) return out + "  Not read yet.\r\n";
    if (g_tatCur.empty()) return out + "  None.\r\n";
    char line[600];
    for (uint64_t k : g_tatCur) {
        Resolved r;
        bool have = lookupRes(k, &r);
        std::string label = have && !r.zone.empty() ? r.zone : std::string("Tattoo");
        if (!have || r.file.empty()) {
            _snprintf_s(line, _TRUNCATE, "  %-22s overlay 0x%08X, collection 0x%08X%s\r\n", label.c_str(), (uint32_t)k,
                        (uint32_t)(k >> 32), have ? " (not a server tattoo file)" : " (name not looked up yet)");
            out += line;
            continue;
        }
        _snprintf_s(line, _TRUNCATE, "  %-22s %s\r\n", label.c_str(), r.file.c_str());
        out += line;
        if (!r.server) {
            _snprintf_s(line, _TRUNCATE, "  %-22s   %-12s %s\r\n", "", "source", "base game (GTA V)");
            out += line;
        }
        if (r.server) {
            std::string why, path = texoverridePath("", r.file, &why);
            _snprintf_s(line, _TRUNCATE, "  %-22s   %-12s %s\r\n", "", "texoverride", path.empty() ? ("not replaceable: " + why).c_str() : path.c_str());
            out += line;
        }
    }
    return out;
}
