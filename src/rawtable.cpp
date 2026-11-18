#include "rawtable.h"
#include "cfx.h"
#include "log.h"
#include "out.h"
#include "settings.h"
#include <algorithm>
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// Layouts from texoverride src/core/types.h (RawEntry is 32 bytes; chunkyArray of 64 chunks
// of 1024 entries, then the count).
struct RawEntryView {
    uint64_t packedFileEntry;
    uint32_t virtFlags, physFlags;
    uint64_t timestamp;
    const char* fileName;
};
static_assert(sizeof(RawEntryView) == 32, "FiveM RawEntry layout changed");

struct RawEntriesView {
    RawEntryView* memory[64];
    uint32_t count;
};

typedef const RawEntriesView* (*GetRawEntries_t)();
typedef void* (*GetRawStreamerByIndex_t)(uint16_t idx);

// FiveM's raw streamers (Streaming.cpp): 0 the game's, 1 every .ytd, 2 the user's own mods. Only
// 0 has an entries export; the m_entries offset comes from it and GetRawStreamerByIndex(0).
static const char* kCollectionText[3] = { "game", "ytd", "user mods" };

struct Name { char s[260]; };

// Copies the names out under SEH. No C++ objects in this frame; the caller owns the buffer.
// Returns how many names were copied, or -1 on a fault.
static int copyNames(const RawEntriesView* e, Name* out, int cap, uint32_t* total)
{
    __try {
        if (!e || e->count > 65536) return -1;
        *total = e->count;
        int n = 0;
        for (uint32_t i = 1; i < e->count && n < cap; ++i) {   // entry 0 is the documented dummy
            RawEntryView* chunk = e->memory[i / 1024];
            if (!chunk) continue;
            const char* name = chunk[i % 1024].fileName;
            if (!name) continue;
            strncpy_s(out[n].s, name, _TRUNCATE);
            ++n;
        }
        return n;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// Matched by a substring of the decorated name.
static void* exportContaining(const char* dll, const char* part)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) return nullptr;
    auto base = (uint8_t*)m;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress) return nullptr;
    auto exp = (IMAGE_EXPORT_DIRECTORY*)(base + dir.VirtualAddress);
    auto names = (DWORD*)(base + exp->AddressOfNames);
    auto ords = (WORD*)(base + exp->AddressOfNameOrdinals);
    auto funcs = (DWORD*)(base + exp->AddressOfFunctions);
    for (DWORD i = 0; i < exp->NumberOfNames; ++i)
        if (strstr((const char*)(base + names[i]), part))
            return base + funcs[ords[i]];
    return nullptr;
}

static void* callIndex(GetRawStreamerByIndex_t fn, uint16_t idx)
{
    __try { return fn(idx); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static const RawEntriesView* callEntries(GetRawEntries_t fn)
{
    __try { return fn(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static void dumpCollection(int idx, const RawEntriesView* e, std::vector<Name>& names)
{
    uint32_t total = 0;
    int n = copyNames(e, names.data(), (int)names.size(), &total);
    if (n < 0) { LOG("RAWTBL", "[%d %s] read faulted", idx, kCollectionText[idx]); return; }
    // Counts only: no server file or resource name goes to the diagnostics log.
    LOG("RAWTBL", "[%d %s] entries: %u (names read: %d)", idx, kCollectionText[idx], total, n);
}

static const RawEntriesView* entriesFor(int idx, const char** why)
{
    static auto entriesFn = (GetRawEntries_t)cfxSymbol("gta-streaming-five.dll",
        "?GetPgRawStreamerEntries@rage@@YAAEBU?$chunkyArray@URawEntry@fiCollection@rage@@$0EAA@$0EA@@1@XZ");
    static auto byIndexFn = (GetRawStreamerByIndex_t)exportContaining("gta-streaming-five.dll", "GetRawStreamerByIndex@streaming@@");
    *why = nullptr;
    if (!entriesFn) { *why = "GetPgRawStreamerEntries export MISSING"; return nullptr; }
    const RawEntriesView* e0 = callEntries(entriesFn);
    if (idx == 0) return e0;

    if (!byIndexFn) { *why = "GetRawStreamerByIndex export MISSING"; return nullptr; }
    uint8_t* s0 = (uint8_t*)callIndex(byIndexFn, 0);
    intptr_t off = (s0 && e0) ? (const uint8_t*)e0 - s0 : -1;
    // m_entries sits inside the streamer object, so the offset has to be small and positive.
    if (off <= 0 || off > 0x1000) { *why = "m_entries offset failed its sanity check"; return nullptr; }
    uint8_t* s = (uint8_t*)callIndex(byIndexFn, (uint16_t)idx);
    if (!s) { *why = "streamer missing"; return nullptr; }
    return (const RawEntriesView*)(s + off);
}

static void buildServerIndex();
void collectTattoos(const std::vector<std::string>& rows);
static bool isTattooFile(const std::string& res, const std::string& file);

// Root files, lower case, for relatedFiles. Read from the frame thread, hence the lock.
static SRWLOCK g_rootLock = SRWLOCK_INIT;
static std::vector<std::string> g_rootFiles;   // sorted, lower case

// rows are "resource\tcollection\tfile\text"; collection "-" means a root file
static void buildRootIndex(const std::vector<std::string>& rows)
{
    std::vector<std::string> files;
    for (auto& r : rows) {
        size_t t1 = r.find('\t'), t2 = r.find('\t', t1 + 1), t3 = r.find('\t', t2 + 1);
        if (t3 == std::string::npos || r.compare(t1 + 1, t2 - t1 - 1, "-") != 0) continue;
        std::string f = r.substr(t2 + 1, t3 - t2 - 1);
        for (auto& c : f) c = (char)tolower((unsigned char)c);
        files.push_back(f);
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    AcquireSRWLockExclusive(&g_rootLock);
    g_rootFiles.swap(files);
    ReleaseSRWLockExclusive(&g_rootLock);
}

std::string relatedFiles(const std::string& stemIn)
{
    std::string stem = stemIn;
    for (auto& c : stem) c = (char)tolower((unsigned char)c);
    std::string out;
    AcquireSRWLockShared(&g_rootLock);
    for (auto it = std::lower_bound(g_rootFiles.begin(), g_rootFiles.end(), stem);
         it != g_rootFiles.end() && it->compare(0, stem.size(), stem) == 0; ++it) {
        char next = it->size() > stem.size() ? (*it)[stem.size()] : 0;
        if (next != '.' && next != '_' && next != '+') continue;   // w_pi_glock18 is another weapon
        if (!out.empty()) out += ',';
        out += *it;
    }
    ReleaseSRWLockShared(&g_rootLock);
    return out;
}

void rawTableDump()
{
    std::vector<Name> names(65536);   // 17 MB, briefly, on the background thread
    for (int idx = 0; idx <= 2; ++idx) {
        const char* why = nullptr;
        const RawEntriesView* e = entriesFor(idx, &why);
        if (!e) { LOG("RAWTBL", "[%d %s] not read: %s", idx, kCollectionText[idx], why ? why : "?"); continue; }
        dumpCollection(idx, e, names);
    }
    buildServerIndex();
}

// The server's file list is kept in memory only, to name the local player's items. It is never
// written to disk.
static void buildServerIndex()
{
    std::vector<std::string> rows;
    for (int idx = 0; idx <= 1; ++idx) {
        std::vector<std::string> names;
        if (!rawTableNames(idx, &names)) continue;
        for (auto& raw : names) {
            static const char kPre[] = "compcache:/";
            if (raw.compare(0, sizeof kPre - 1, kPre) != 0) continue;
            std::string rest = raw.substr(sizeof kPre - 1);
            size_t slash = rest.find('/');
            if (slash == std::string::npos) continue;
            std::string res = rest.substr(0, slash);
            std::string file = rest.substr(slash + 1);
            std::string coll;
            size_t caret = file.find('^');
            if (caret != std::string::npos) { coll = file.substr(0, caret); file = file.substr(caret + 1); }
            size_t dot = file.find_last_of('.');
            std::string ext = dot == std::string::npos ? std::string() : file.substr(dot + 1);
            rows.push_back(res + "\t" + (coll.empty() ? "-" : coll) + "\t" + file + "\t" + ext);
        }
    }
    if (rows.empty()) return;
    buildRootIndex(rows);   // always: the weapon snapshot's related files come from it
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    collectTattoos(rows);   // the own-tattoo search needs the list
}

// Tattoo files are recognised by name: the overlay XML that maps zones is not streamed.
static bool isTattooFile(const std::string& res, const std::string& file)
{
    std::string r = res, f = file;
    for (auto& c : r) c = (char)tolower((unsigned char)c);
    for (auto& c : f) c = (char)tolower((unsigned char)c);
    if (f.size() < 4 || f.compare(f.size() - 4, 4, ".ytd") != 0) return false;
    if (r.find("tatt") != std::string::npos || r.find("_tat") != std::string::npos) return true;
    return f.find("tattoo") != std::string::npos || f.compare(0, 4, "tat_") == 0 ||
           f.find("_tat_") != std::string::npos || f.compare(0, 6, "mp_tat") == 0;
}

static SRWLOCK g_tatLock = SRWLOCK_INIT;
static std::vector<TattooFile> g_tattoos;

void collectTattoos(const std::vector<std::string>& rows)
{
    std::vector<TattooFile> list;
    for (auto& r : rows) {
        size_t t1 = r.find('\t'), t2 = r.find('\t', t1 + 1), t3 = r.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;
        std::string res = r.substr(0, t1), file = r.substr(t2 + 1, t3 - t2 - 1);
        if (isTattooFile(res, file)) list.push_back({ file, res });
    }
    AcquireSRWLockExclusive(&g_tatLock);
    g_tattoos.swap(list);
    ReleaseSRWLockExclusive(&g_tatLock);
}

bool tattooFileList(std::vector<TattooFile>* out)
{
    AcquireSRWLockShared(&g_tatLock);
    *out = g_tattoos;
    ReleaseSRWLockShared(&g_tatLock);
    return !out->empty();
}

bool rawTableNames(int idx, std::vector<std::string>* out)
{
    const char* why = nullptr;
    const RawEntriesView* e = entriesFor(idx, &why);
    if (!e) return false;
    std::vector<Name> names(65536);
    uint32_t total = 0;
    int n = copyNames(e, names.data(), (int)names.size(), &total);
    if (n < 0) return false;
    out->clear();
    out->reserve((size_t)n);
    for (int i = 0; i < n; ++i) out->emplace_back(names[i].s);
    return true;
}
