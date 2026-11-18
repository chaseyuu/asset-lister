#include "names.h"
#include "log.h"
#include <windows.h>
#include <cstring>
#include <unordered_map>

// Both exports return a std::string BY VALUE: under the x64 MSVC ABI the caller passes a buffer
// for the result in rcx and the argument in rdx. The string inside is built by FiveM with
// FiveM's allocator, so this side must never free it: the bytes are copied out and a long
// string's heap block is left alone (a few bytes per distinct name, once, as results are cached).
struct MsvcString                       // std::string layout in MSVC release builds
{
    union { char buf[16]; char* ptr; };
    size_t size;
    size_t capacity;
};
static_assert(sizeof(MsvcString) == 32, "std::string layout");

typedef void* (*StringByU32_t)(MsvcString* ret, uint32_t arg);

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
        if (strstr((const char*)(base + names[i]), part)) return base + funcs[ords[i]];
    return nullptr;
}

// No C++ objects in this frame: the call and the copy happen under SEH.
static bool callCopy(StringByU32_t fn, uint32_t arg, char* out, size_t outSize)
{
    __try {
        MsvcString s;
        memset(&s, 0, sizeof s);
        fn(&s, arg);
        if (s.size == 0 || s.size >= outSize) return false;
        const char* p = s.capacity >= 16 ? s.ptr : s.buf;
        memcpy(out, p, s.size);
        out[s.size] = 0;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Called from the frame thread (weapons, clothing) and the background thread (tattoos): one
// lock covers the export table and both caches.
static SRWLOCK g_lookupLock = SRWLOCK_INIT;

struct LockGuard
{
    LockGuard() { AcquireSRWLockExclusive(&g_lookupLock); }
    ~LockGuard() { ReleaseSRWLockExclusive(&g_lookupLock); }
};

static std::string lookup(const char* exportPart, std::unordered_map<uint32_t, std::string>& cache, uint32_t arg)
{
    LockGuard lock;
    auto it = cache.find(arg);
    if (it != cache.end()) return it->second;
    static std::unordered_map<std::string, StringByU32_t> fns;
    auto f = fns.find(exportPart);
    if (f == fns.end()) {
        auto fn = (StringByU32_t)exportContaining("gta-streaming-five.dll", exportPart);
        LOG("NAMES", "%s export %s", exportPart, fn ? "found" : "MISSING; base game names unavailable");
        f = fns.emplace(exportPart, fn).first;
    }
    char buf[512];
    std::string name = (f->second && callCopy(f->second, arg, buf, sizeof buf)) ? std::string(buf) : std::string();
    cache[arg] = name;
    return name;
}

std::string streamingNameForIndex(uint32_t index)
{
    static std::unordered_map<uint32_t, std::string> cache;
    return lookup("GetStreamingNameForIndex@streaming@@", cache, index);
}

std::string baseNameForHash(uint32_t hash)
{
    static std::unordered_map<uint32_t, std::string> cache;
    return lookup("GetStreamingBaseNameForHash@streaming@@", cache, hash);
}
