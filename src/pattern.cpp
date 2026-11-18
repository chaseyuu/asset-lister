#include "pattern.h"
#include <cstdlib>
#include <cstring>

uint8_t* scanModule(const short* pat, size_t len, int* count)
{
    HMODULE mod = GetModuleHandleA(nullptr);
    auto dos = (IMAGE_DOS_HEADER*)mod;
    auto nt  = (IMAGE_NT_HEADERS*)((uint8_t*)mod + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    uint8_t* first = nullptr;
    int n = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* b = (uint8_t*)mod + sec->VirtualAddress;
        size_t sz = sec->Misc.VirtualSize;
        for (size_t j = 0; j + len <= sz; ++j) {
            size_t k = 0;
            while (k < len && (pat[k] < 0 || b[j + k] == (uint8_t)pat[k])) ++k;
            if (k != len) continue;
            if (!first) first = b + j;
            ++n;
            if (!count) return first;   // caller only wants the first one
        }
    }
    if (count) *count = n;
    return first;
}

uint8_t* callTarget(uint8_t* p)
{
    return p + 5 + *(int32_t*)(p + 1);
}

bool inGameCode(const void* p)
{
    HMODULE mod = GetModuleHandleA(nullptr);
    auto dos = (IMAGE_DOS_HEADER*)mod;
    auto nt  = (IMAGE_NT_HEADERS*)((uint8_t*)mod + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* b = (uint8_t*)mod + sec->VirtualAddress;
        if ((const uint8_t*)p >= b && (const uint8_t*)p < b + sec->Misc.VirtualSize) return true;
    }
    return false;
}

uintptr_t rva(const void* p)
{
    return p ? (uintptr_t)p - (uintptr_t)GetModuleHandleA(nullptr) : 0;
}

int runningGameBuild()
{
    char path[MAX_PATH] = {};
    if (!GetModuleFileNameA(nullptr, path, MAX_PATH)) return 0;
    for (const char* p = path; (p = strstr(p, "_b")) != nullptr; p += 2) {
        int build = atoi(p + 2);
        if (build >= 1000 && build <= 9999) return build;
    }
    return 0;
}
