// Asset Lister: FiveM client ASI plugin. Lists the server files used by the local player's
// clothing, props, tattoos and weapon. Read only, apart from one registerRawStreamingFile hook.

#include "src/log.h"
#include "src/out.h"
#include "src/settings.h"
#include "src/pattern.h"
#include "src/streamhook.h"
#include "src/w2.h"
#include "src/rawtable.h"
#include "src/clothes.h"
#include "src/version.h"
#include <windows.h>
#include <cstdio>
#include <ctime>
#include <string>

#define ASSETLISTER_VERSION ASSETLISTER_VERSION_STR

static HINSTANCE g_self;

static DWORD WINAPI Background(LPVOID)
{
    w2Locate();
    for (int tick = 1;; ++tick) {
        Sleep(1000);
        // An exception escaping this thread would end the game: catch it and try again next tick.
        try {
            if (tick % 60 == 0) {
                int minute = tick / 60;
                streamHookHeartbeat();
                if (minute == 2 || minute == 5) rawTableDump();
            }
// From minute 2: every 10 seconds until the layout is found (once a minute after 30 tries),
// and at once on the Rescan or Snapshot key.
            if (g_set.trackOutfit && tick >= 120 && (tick % 10 == 0 || clothesWantsStep()))
                clothesBackgroundStep();
        }
        catch (...) {}
    }
}

// Runs inside asi-five's LoadLibrary, in LauncherInterface::PostLoadGame, before the game's
// entry point. No game thread is running yet, which is what makes patching here race free.
static bool Setup()
{
    char self[MAX_PATH];
    GetModuleFileNameA(g_self, self, MAX_PATH);
    std::string plug = self;
    size_t slash = plug.find_last_of('\\');
    plug = slash == std::string::npos ? std::string(".") : plug.substr(0, slash);
    _snprintf_s(g_dir, _TRUNCATE, "%s\\assetlister\\", plug.c_str());
    CreateDirectoryA(g_dir, nullptr);

    loadSettings();
    if (g_set.off) return false;   // before logs, hooks or threads: an installed but unloaded plugin

    outInit();   // session stamp and the Outfits / Weapons / Logs / Diagnostics folders
    _snprintf_s(g_logPath, _TRUNCATE, "%sDiagnostics\\assetlister.log", g_dir);
    logInit();
    { time_t t = time(nullptr); struct tm tm; localtime_s(&tm, &t);
      char d[32]; strftime(d, sizeof d, "%Y-%m-%d", &tm);
      LOG("CORE", "Asset Lister " ASSETLISTER_VERSION " (%s, game build %d), session %s",
          d, runningGameBuild(), outStamp().c_str()); }
    settingsReport();
    flow("SESSION", "Asset Lister %s started (game build %d)", ASSETLISTER_VERSION, runningGameBuild());
    flow("SESSION", "Tracking: outfit %s, weapon %s. Snapshot key: %s",
         g_set.trackOutfit ? "on" : "off", g_set.trackWeapon ? "on" : "off",
         g_set.snapshotKey.vk ? g_set.snapshotKey.text.c_str() : "off");

    if (!installStreamHook()) {
        flow("ERROR", "This game build is not supported; the plugin is inactive (see Diagnostics\\assetlister.log)");
        return false;
    }
    // Connected here, on the loader thread, for the reason texoverride core.cpp:655 gives:
    // later, FiveM's own components are inserting into the same list.
    LOG("W2", "OnMainGameFrame probe %s", w2ConnectProbe() ? "connected" : "could NOT connect");
    return true;
}

static bool SetupSafe()
{
    // A fault here would make FiveM refuse to start until the file is deleted. Degrade to a
    // plugin that does nothing instead. Stack overflow is not swallowed.
    __try { return Setup(); }
    __except ((GetExceptionCode() == EXCEPTION_STACK_OVERFLOW) ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER) {
        LOG("CORE", "FAULT during startup (code %08X); plugin disabled", GetExceptionCode());
        return false;
    }
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        if (SetupSafe()) {
            HANDLE t = CreateThread(nullptr, 0, Background, nullptr, 0, nullptr);
            if (t) CloseHandle(t);
            else LOG("CORE", "background thread could not start (err %lu); W2 values will not be located", GetLastError());
        }
    }
    return TRUE;
}
