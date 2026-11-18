#include "settings.h"
#include "log.h"
#include <windows.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

Settings g_set;

static std::vector<std::string> g_notes;   // reported by settingsReport once the log exists

static const char kDefaultIni[] =
    "; Asset Lister settings\r\n"
    "; Edit, save, restart FiveM. Switches take yes or no.\r\n"
    "; Lines starting with ; are comments.\r\n"
    "\r\n"
    "[General]\r\n"
    "; no keeps the plugin installed but completely inactive.\r\n"
    "Enabled = %s\r\n"
    "\r\n"
    "[Tracking]\r\n"
    "; Clothing, hair, props and tattoos of YOUR OWN character. Other players are never read.\r\n"
    "Outfit = %s\r\n"
    "; The weapon in YOUR OWN hand.\r\n"
    "Weapon = %s\r\n"
    "; Also name GTA's own (base game) items instead of writing just \"base game item\".\r\n"
    "BaseGame = %s\r\n"
    "\r\n"
    "[Keys]\r\n"
    "; Format: a key, optionally with modifiers. Examples: F10, Ctrl+F10, Shift+Alt+K, Numpad5.\r\n"
    "; Keys: F1-F24, A-Z, 0-9, Numpad0-Numpad9, Insert, Delete, Home, End, PageUp, PageDown,\r\n"
    ";       Pause, ScrollLock. Leave empty to turn a key off.\r\n"
    "; Saves your current outfit, props and tattoos to Outfits\\<date>-Outfits.txt.\r\n"
    "Snapshot = %s\r\n"
    "; Searches for your outfit, props and tattoos again, if anything reads wrong.\r\n"
    "Rescan = %s\r\n";

// assetlister.ini switches take exactly yes or no (any case). Anything else keeps the current
// value and is reported, rather than guessed at.
static bool parseYesNo(const char* v, bool* out)
{
    if (!_stricmp(v, "yes")) { *out = true; return true; }
    if (!_stricmp(v, "no")) { *out = false; return true; }
    return false;
}

static char* trim(char* s)
{
    while (*s && isspace((unsigned char)*s)) ++s;
    char* e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static int keyFromName(const std::string& n)
{
    struct Named { const char* name; int vk; };
    static const Named kNamed[] = {
        { "INSERT", VK_INSERT }, { "INS", VK_INSERT }, { "DELETE", VK_DELETE }, { "DEL", VK_DELETE },
        { "HOME", VK_HOME }, { "END", VK_END }, { "PAGEUP", VK_PRIOR }, { "PGUP", VK_PRIOR },
        { "PAGEDOWN", VK_NEXT }, { "PGDN", VK_NEXT }, { "PAUSE", VK_PAUSE }, { "SCROLLLOCK", VK_SCROLL },
    };
    for (auto& k : kNamed) if (n == k.name) return k.vk;
    if (n.size() >= 2 && n[0] == 'F' && isdigit((unsigned char)n[1])) {
        int f = atoi(n.c_str() + 1);
        return f >= 1 && f <= 24 ? VK_F1 + f - 1 : 0;
    }
    if (n.size() == 7 && n.compare(0, 6, "NUMPAD") == 0 && isdigit((unsigned char)n[6])) return VK_NUMPAD0 + (n[6] - '0');
    if (n.size() == 1 && isalnum((unsigned char)n[0])) return n[0];
    return 0;
}

// "Ctrl+Shift+F10" -> Hotkey. Empty or "none" -> off. False if it could not be read.
static bool parseHotkey(const char* text, Hotkey* out)
{
    Hotkey h;
    h.text = text;
    std::string s = text;
    if (s.empty() || !_stricmp(text, "none")) { *out = h; return true; }
    size_t start = 0;
    while (start <= s.size()) {
        size_t plus = s.find('+', start);
        std::string tok = s.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        std::vector<char> buf(tok.begin(), tok.end());
        buf.push_back(0);
        std::string t = trim(buf.data());
        for (auto& c : t) c = (char)toupper((unsigned char)c);
        if (t == "CTRL" || t == "CONTROL") h.ctrl = true;
        else if (t == "SHIFT") h.shift = true;
        else if (t == "ALT") h.alt = true;
        else if (h.vk == 0 && (h.vk = keyFromName(t)) != 0) {}
        else return false;
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    if (!h.vk) return false;
    *out = h;
    return true;
}

static void defaults()
{
    g_set = Settings();
    parseHotkey("F10", &g_set.snapshotKey);
    parseHotkey("Ctrl+F10", &g_set.rescanKey);
}

static void writeDefaultIni(const char* path)
{
    char buf[4096];
    auto yn = [](bool b) { return b ? "yes" : "no"; };
    _snprintf_s(buf, _TRUNCATE, kDefaultIni,
                yn(!g_set.off), yn(g_set.trackOutfit), yn(g_set.trackWeapon), yn(g_set.baseGameNames),
                g_set.snapshotKey.text.c_str(), g_set.rescanKey.text.c_str());
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") == 0 && f) { fputs(buf, f); fclose(f); }
}

void loadSettings()
{
    defaults();
    g_notes.clear();
    char path[MAX_PATH];
    _snprintf_s(path, _TRUNCATE, "%sassetlister.ini", g_dir);

    FILE* f = nullptr;
    if (fopen_s(&f, path, "r") != 0 || !f) {
        writeDefaultIni(path);   // created once; never rewritten, so edits and comments survive
        g_notes.push_back("assetlister.ini created with default settings");
        return;
    }
    char line[512];
    int lineNo = 0;
    while (fgets(line, sizeof line, f)) {
        ++lineNo;
        char* s = trim(line);
        if (!*s || *s == ';' || *s == '#' || *s == '[') continue;   // sections are for people
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = trim(s);
        char* val = trim(eq + 1);
        char note[256];
        bool* sw = nullptr;
        bool enabled = !g_set.off;
        if (!_stricmp(key, "Enabled")) sw = &enabled;
        else if (!_stricmp(key, "Outfit")) sw = &g_set.trackOutfit;
        else if (!_stricmp(key, "Weapon")) sw = &g_set.trackWeapon;
        else if (!_stricmp(key, "BaseGame")) sw = &g_set.baseGameNames;
        if (sw) {
            if (!parseYesNo(val, sw)) {
                _snprintf_s(note, _TRUNCATE, "line %d: %s must be yes or no, not \"%s\"; it stays %s",
                            lineNo, key, val, *sw ? "yes" : "no");
                g_notes.push_back(note);
            }
            g_set.off = !enabled;
        }
        else if (!_stricmp(key, "Snapshot") || !_stricmp(key, "Rescan")) {
            Hotkey h;
            Hotkey& target = !_stricmp(key, "Snapshot") ? g_set.snapshotKey : g_set.rescanKey;
            if (parseHotkey(val, &h)) target = h;
            else {
                _snprintf_s(note, _TRUNCATE, "line %d: \"%s\" is not a key; %s stays %s", lineNo, val, key, target.text.c_str());
                g_notes.push_back(note);
            }
        }
        else {
            _snprintf_s(note, _TRUNCATE, "line %d: unknown setting \"%s\", ignored", lineNo, key);
            g_notes.push_back(note);
        }
    }
    fclose(f);
}

void settingsReport()
{
    for (auto& n : g_notes) LOG("SETTINGS", "%s", n.c_str());
    LOG("SETTINGS", "outfit=%s weapon=%s basegame=%s snapshot=%s rescan=%s",
        g_set.trackOutfit ? "on" : "off", g_set.trackWeapon ? "on" : "off", g_set.baseGameNames ? "on" : "off",
        g_set.snapshotKey.vk ? g_set.snapshotKey.text.c_str() : "off",
        g_set.rescanKey.vk ? g_set.rescanKey.text.c_str() : "off");
}

bool hotkeyPressed(const Hotkey& key, bool* wasDown)
{
    if (!key.vk) return false;
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    bool down = held(key.vk) && held(VK_CONTROL) == key.ctrl && held(VK_SHIFT) == key.shift &&
                held(VK_MENU) == key.alt;
    bool edge = down && !*wasDown;
    *wasDown = down;
    if (!edge) return false;
    // Only while FiveM's own window is in front, so a key pressed in another program does nothing.
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
