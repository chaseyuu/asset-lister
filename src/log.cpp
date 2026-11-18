#include "log.h"
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <ctime>
#include <share.h>

char g_dir[MAX_PATH];
char g_logPath[MAX_PATH];

static CRITICAL_SECTION g_logCs;
static FILE* g_logFile = nullptr;

void logInit()
{
    InitializeCriticalSection(&g_logCs);
    char old[MAX_PATH + 8];
    _snprintf_s(old, _TRUNCATE, "%s.old", g_logPath);
    if (!MoveFileExA(g_logPath, old, MOVEFILE_REPLACE_EXISTING))
        DeleteFileA(g_logPath);
    // Opened once and kept, _SH_DENYNO so a tail or an editor can read it while the game runs.
    g_logFile = _fsopen(g_logPath, "a", _SH_DENYNO);
}

void logLine(const char* tag, const char* fmt, ...)
{
    if (!g_logFile) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof buf, _TRUNCATE, fmt, ap);
    va_end(ap);

    time_t t = time(nullptr);
    struct tm tm;
    localtime_s(&tm, &t);
    char ts[16];
    strftime(ts, sizeof ts, "%H:%M:%S", &tm);

    EnterCriticalSection(&g_logCs);
    fprintf(g_logFile, "[%s] [%s] %s\n", ts, tag, buf);
    fflush(g_logFile);   // every line: a crash log with the last lines missing is worthless
    LeaveCriticalSection(&g_logCs);
}

const char* scrubPath(const char* path, char* out, size_t outSize)
{
    if (!path) return "(null)";
    // Anything under FiveM.app is shown from there; anything else under a user profile loses
    // the profile part. Paths with neither are game-internal names and are shown as they are.
    const char* app = strstr(path, "FiveM.app");
    if (!app) app = strstr(path, "fivem.app");
    if (app) {
        _snprintf_s(out, outSize, _TRUNCATE, "<%s", app);
        return out;
    }
    const char* users = strstr(path, "\\Users\\");
    if (!users) users = strstr(path, "/Users/");
    if (users) {
        const char* rest = strpbrk(users + 7, "\\/");
        _snprintf_s(out, outSize, _TRUNCATE, "<user>%s", rest ? rest : "");
        return out;
    }
    return path;
}
