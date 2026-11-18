#pragma once

#include <string>

// A keyboard shortcut from assetlister.ini: "F10", "Ctrl+F10", "Shift+Alt+K". vk == 0 = off.
struct Hotkey
{
    int  vk = 0;
    bool ctrl = false, shift = false, alt = false;
    std::string text;   // as written in the ini, for log lines
};

struct Settings
{
    bool off = false;              // [General] Enabled = false: installed but does nothing
    bool trackOutfit = true;       // [Tracking] Outfit: clothing and props of YOUR OWN ped
    bool trackWeapon = true;       // [Tracking] Weapon: the weapon in YOUR OWN hand
    bool baseGameNames = true;     // [Tracking] BaseGame: also name GTA's own items, not only server files
    Hotkey snapshotKey;            // [Keys] Snapshot: write an outfit snapshot
    Hotkey rescanKey;              // [Keys] Rescan: search for the outfit again
};

extern Settings g_set;

// Reads assetlister.ini, writing a commented default the first time. Never logs (it runs before
// the log exists); problems go to settingsReport().
void loadSettings();

// Logs what loadSettings decided and anything it could not parse. Call once the log is open.
void settingsReport();

// True on the press edge of `key` (all its modifiers held, no others), FiveM's window in front.
// Frame thread only; one call per key per frame.
bool hotkeyPressed(const Hotkey& key, bool* wasDown);
