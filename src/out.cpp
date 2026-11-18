#include "out.h"
#include "log.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <share.h>

static std::string g_stamp;
static CRITICAL_SECTION g_outCs;   // flow lines come from the frame thread and the background thread

static struct tm now()
{
    time_t t = time(nullptr);
    struct tm tm;
    localtime_s(&tm, &t);
    return tm;
}

std::string clockTime()
{
    struct tm tm = now();
    char b[16];
    strftime(b, sizeof b, "%H:%M:%S", &tm);
    return b;
}

std::string clockDate()
{
    struct tm tm = now();
    char b[16];
    strftime(b, sizeof b, "%d.%m.%Y", &tm);
    return b;
}

void outInit()
{
    InitializeCriticalSection(&g_outCs);
    struct tm tm = now();
    char b[16];
    strftime(b, sizeof b, "%d.%m-%H.%M", &tm);
    g_stamp = b;
    for (const char* sub : { "Outfits", "Weapons", "Logs", "Diagnostics" }) {
        char p[MAX_PATH];
        _snprintf_s(p, _TRUNCATE, "%s%s", g_dir, sub);
        CreateDirectoryA(p, nullptr);
    }
}

const std::string& outStamp() { return g_stamp; }

std::string outPath(const char* folder, const char* suffix)
{
    return std::string(g_dir) + folder + "\\" + g_stamp + "-" + suffix;
}

void outAppend(const std::string& path, const std::string& text)
{
    EnterCriticalSection(&g_outCs);
    FILE* f = _fsopen(path.c_str(), "ab", _SH_DENYNO);
    if (f) { fwrite(text.data(), 1, text.size(), f); fclose(f); }
    LeaveCriticalSection(&g_outCs);
}

void outReplace(const std::string& path, const std::string& content)
{
    std::string tmp = path + ".tmp";
    FILE* f = _fsopen(tmp.c_str(), "wb", _SH_DENYWR);
    if (!f) return;
    fwrite(content.data(), 1, content.size(), f);
    fclose(f);
    MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

void flow(const char* tag, const char* fmt, ...)
{
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(msg, sizeof msg, _TRUNCATE, fmt, ap);
    va_end(ap);
    char line[1200];
    _snprintf_s(line, _TRUNCATE, "[%s] %-9s %s\r\n", clockTime().c_str(), tag, msg);
    outAppend(outPath("Logs", "Session.txt"), line);
}
