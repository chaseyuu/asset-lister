#include "w2.h"
#include "streamhook.h"
#include "log.h"
#include "pattern.h"
#include "settings.h"
#include "texopath.h"
#include "names.h"
#include "cfx.h"
#include "clothes.h"
#include "out.h"
#include "rawtable.h"
#include "version.h"
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// Patterns and offsets as FiveM uses them (WeaponExtraNatives.cpp, EntitySystem.h). Only the
// ped getLocalPlayerPed returns is read; nothing is written and no native is called.

typedef void* (*GetLocalPed_t)();
typedef void* (*GetWeapon_t)(void* weaponManager);

static GetLocalPed_t g_getLocalPed = nullptr;
static GetWeapon_t   g_getWeapon = nullptr;
static uint32_t      g_pedToWeaponMgr = 0;
static volatile LONG g_ready = 0;

static const uint32_t kWeaponInfo   = 0x40;   // CWeapon::info
static const uint32_t kWeaponObject = 0x58;   // CWeapon::pWeaponObject (CObject*)
static const uint32_t kInfoHash     = 0x10;   // WeaponInfo::hash
static const uint32_t kArchetype    = 0x20;   // fwEntity::m_archetype
static const uint32_t kArchHash     = 0x18;   // fwArchetype::hash

void w2Locate()
{
    // 1. getLocalPlayerPed: the call at the start of this match ("stolen from devtools-five").
    const short PAT_PED[] = { 0xE8,-1,-1,-1,-1,0x48,0x85,0xC0,0x0F,0x84,0xC3,0x00,0x00,0x00,0x0F };
    // 2 + 3. A CPed vfunc that loads the weapon manager and calls GetWeapon on it:
    //   0F 84 rel32 | 48 8B 8F <u32 ped->weaponMgr> | E8 <rel32 GetWeapon> | 48 8B F0
    const short PAT_WPN[] = { 0x0F,0x84,-1,-1,-1,-1,0x48,0x8B,0x8F,-1,-1,-1,-1,0xE8,-1,-1,-1,-1,0x48,0x8B,0xF0 };

    int nPed = 0, nWpn = 0;
    uint8_t* pPed = scanModule(PAT_PED, sizeof PAT_PED / sizeof *PAT_PED, &nPed);
    uint8_t* pWpn = scanModule(PAT_WPN, sizeof PAT_WPN / sizeof *PAT_WPN, &nWpn);

    LOG("W2", "pattern localPed  : %s at game+0x%llX (matches: %d)", pPed ? "found" : "NOT FOUND", (unsigned long long)rva(pPed), nPed);
    LOG("W2", "pattern weaponMgr : %s at game+0x%llX (matches: %d)", pWpn ? "found" : "NOT FOUND", (unsigned long long)rva(pWpn), nWpn);
    if (!pPed || !pWpn) { LOG("W2", "W2 disabled: a pattern is missing on build %d", runningGameBuild()); return; }

    uint8_t* localPed = callTarget(pPed);
    uint32_t mgrOffset = *(uint32_t*)(pWpn + 9);
    uint8_t* getWeapon = callTarget(pWpn + 13);

    LOG("W2", "value getLocalPlayerPed    = game+0x%llX%s", (unsigned long long)rva(localPed), inGameCode(localPed) ? "" : "  (NOT in game code)");
    LOG("W2", "value ped->weaponManager   = +0x%X%s", mgrOffset, (mgrOffset >= 0x100 && mgrOffset < 0x4000) ? "" : "  (outside the expected 0x100-0x4000)");
    LOG("W2", "value GetWeapon            = game+0x%llX%s", (unsigned long long)rva(getWeapon), inGameCode(getWeapon) ? "" : "  (NOT in game code)");
    LOG("W2", "fixed CWeapon info=+0x%X object=+0x%X, WeaponInfo hash=+0x%X, fwEntity archetype=+0x%X, fwArchetype hash=+0x%X",
        kWeaponInfo, kWeaponObject, kInfoHash, kArchetype, kArchHash);

    if (nPed != 1 || nWpn != 1) {
        LOG("W2", "W2 disabled: a pattern does not match exactly once, so the values above cannot be trusted");
        return;
    }
    if (!inGameCode(localPed) || !inGameCode(getWeapon) || mgrOffset < 0x100 || mgrOffset >= 0x4000) {
        LOG("W2", "W2 disabled: a value failed its sanity check");
        return;
    }
    g_getLocalPed = (GetLocalPed_t)localPed;
    g_getWeapon = (GetWeapon_t)getWeapon;
    g_pedToWeaponMgr = mgrOffset;
    InterlockedExchange(&g_ready, 1);

    LOG("W2", "reference: joaat(WEAPON_PISTOL)=0x%08X joaat(w_pi_pistol)=0x%08X",
        joaat("WEAPON_PISTOL"), joaat("w_pi_pistol"));
    LOG("W2", "ready; weapon tracking %s", g_set.trackWeapon ? "on" : "off");
}

static const int kMaxParts = 8;

struct Held
{
    int stage = 0;            // how far the read got: 0 no ped, 1 ped, 2 weapon, 3 object, 4 archetype
    uint32_t weaponHash = 0;
    uint32_t modelHash = 0;
    int parts = 0;            // attached components (suppressor, scope, magazine...)
    uint32_t partHash[kMaxParts] = {};
    uint8_t* weapon = nullptr;   // the CWeapon, for the part read; not compared
};

// Components are found by back pointer: a pointer in the CWeapon whose target holds this weapon
// at +0x10 (CWeaponComponent::pParentWeapon). No source lists where a CWeapon keeps them.
static const uint32_t kWeaponScan = 0x200;   // bytes of CWeapon searched for components
static const uint32_t kPartParent = 0x10;    // CWeaponComponent::pParentWeapon
static const uint32_t kPartObject = 0x18;    // CWeaponComponent::pObject

// One candidate under its own SEH, so a bad pointer costs only itself. 0 if it is not a
// component of `weapon` with its own model.
static uint32_t partModelSafe(uint64_t p, uint8_t* weapon)
{
    __try {
        if (*(uint8_t**)(p + kPartParent) != weapon) return 0;
        uint8_t* obj = *(uint8_t**)(p + kPartObject);
        if (!obj) return 0;   // a component without a model of its own (tint, flashlight settings)
        uint8_t* arch = *(uint8_t**)(obj + kArchetype);
        return arch ? *(uint32_t*)(arch + kArchHash) : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static bool readWeaponWords(uint8_t* weapon, uint64_t* out)
{
    __try { memcpy(out, weapon, kWeaponScan); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Called after readHeld, outside its __try: a fault here never affects the weapon itself.
static void readParts(uint8_t* weapon, uint32_t ownModel, Held* h)
{
    uint64_t words[kWeaponScan / 8];
    if (!readWeaponWords(weapon, words)) return;
    for (uint32_t i = 0; i < kWeaponScan / 8 && h->parts < kMaxParts; ++i) {
        uint64_t p = words[i];
        if (p < 0x10000 || p >= 0x7FFFFFFFFFFFull || (p & 7)) continue;
        uint32_t hash = partModelSafe(p, weapon);
        if (!hash || hash == ownModel) continue;
        bool dup = false;
        for (int k = 0; k < h->parts; ++k) dup |= h->partHash[k] == hash;
        if (!dup) h->partHash[h->parts++] = hash;
    }
}

// No C++ objects in this frame (SEH). The ped or weapon may be mid-teardown.
static bool readHeld(Held* h)
{
    __try {
        void* ped = g_getLocalPed();
        if (!ped) return true;
        h->stage = 1;
        void* mgr = *(void**)((uint8_t*)ped + g_pedToWeaponMgr);
        if (!mgr) return true;
        uint8_t* weapon = (uint8_t*)g_getWeapon(mgr);
        if (!weapon) return true;
        h->stage = 2;
        uint8_t* info = *(uint8_t**)(weapon + kWeaponInfo);
        if (info) h->weaponHash = *(uint32_t*)(info + kInfoHash);
        uint8_t* object = *(uint8_t**)(weapon + kWeaponObject);
        if (!object) return true;
        h->stage = 3;
        uint8_t* arch = *(uint8_t**)(object + kArchetype);
        if (!arch) return true;
        h->stage = 4;
        h->modelHash = *(uint32_t*)(arch + kArchHash);
        h->weapon = weapon;   // parts are read after this, outside the __try
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// file is empty for a base-game model; baseName is set only with BaseGame on.
struct ModelInfo { uint32_t hash = 0; std::string file, resource, related, baseName; };

static ModelInfo modelInfo(uint32_t hash)
{
    ModelInfo m;
    m.hash = hash;
    std::string name;   // "<file>  resource=<resource>"
    if (!modelNameForHash(hash, &name)) {
        if (g_set.baseGameNames) m.baseName = baseNameForHash(hash);
        return m;
    }
    m.file = name.substr(0, name.find("  "));
    size_t r = name.find("resource=");
    m.resource = r == std::string::npos ? std::string() : name.substr(r + 9);
// _hi, +hi and part files are separate server files of the same weapon.
    m.related = relatedFiles(m.file.substr(0, m.file.find_last_of('.')));
    return m;
}

struct WeaponState
{
    int stage = -1;            // -1 not read yet; otherwise Held::stage
    uint32_t weaponHash = 0;
    ModelInfo model;
    std::vector<ModelInfo> parts;
};
static WeaponState g_weapon;

static bool sameHeld(const Held& a, const Held& b)
{
    if (a.stage != b.stage || a.weaponHash != b.weaponHash || a.modelHash != b.modelHash || a.parts != b.parts) return false;
    for (int i = 0; i < a.parts; ++i) if (a.partHash[i] != b.partHash[i]) return false;
    return true;
}

static std::string shortName(const ModelInfo& m, const char* what)
{
    char b[300];
    if (!m.file.empty()) return m.file;
    if (!m.baseName.empty()) _snprintf_s(b, _TRUNCATE, "%s (base game)", m.baseName.c_str());
    else _snprintf_s(b, _TRUNCATE, "base game %s (0x%08X)", what, m.hash);
    return b;
}

static void writeWeaponLog(const WeaponState& s, const Held& h);

static void probe()
{
    static ULONGLONG next = 0;
    static Held last;
    static bool haveLast = false;
    static long faults = 0;

    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 250;

    Held h;
    if (!readHeld(&h)) {
        if (++faults <= 10) LOG("W2", "read faulted (%ld); skipped this sample", faults);
        return;
    }
    if (h.stage == 4 && h.weapon) readParts(h.weapon, h.modelHash, &h);
    // A single sample mid-switch reads "no weapon"; wait for two equal samples.
    static Held pend;
    static bool pending = false;
    if (haveLast && sameHeld(h, last)) { pending = false; return; }
    if (!pending || !sameHeld(h, pend)) { pend = h; pending = true; return; }
    pending = false;
    bool sameWeapon = haveLast && h.stage == 4 && last.stage == 4 && h.modelHash == last.modelHash;
    last = h;
    haveLast = true;

    WeaponState s;
    s.stage = h.stage;
    s.weaponHash = h.weaponHash;
    if (h.stage == 4) {
        s.model = modelInfo(h.modelHash);
        for (int i = 0; i < h.parts; ++i) s.parts.push_back(modelInfo(h.partHash[i]));
    }
    bool wasHolding = g_weapon.stage == 4;
    g_weapon = s;
    if (h.stage == 4) writeWeaponLog(s, h);

    if (h.stage == 4) {
        std::string parts;
        for (auto& p : s.parts) parts += (parts.empty() ? "" : ", ") + shortName(p, "part");
        if (sameWeapon)   // same weapon: a part was attached or removed
            flow("WEAPON", "parts now: %s", parts.empty() ? "none" : parts.c_str());
        else if (!s.model.file.empty())
            flow("WEAPON", "%s  (%s)%s%s", s.model.file.c_str(), s.model.resource.c_str(),
                 parts.empty() ? "" : "  parts: ", parts.c_str());
        else
            flow("WEAPON", "%s%s%s", shortName(s.model, "weapon").c_str(), parts.empty() ? "" : "  parts: ", parts.c_str());
    }
    else if (wasHolding)
        flow("WEAPON", "holstered");
}

static const char* fileKind(const std::string& stem, const std::string& f)
{
    std::string s = stem, x = f;
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    for (auto& c : x) c = (char)tolower((unsigned char)c);
    if (x == s + "_hi.ydr") return "hi-res model";
    if (x == s + "+hi.ytd") return "hi-res texture";
    if (x == s + ".ytd") return "texture";
    if (x.size() > 4 && x.compare(x.size() - 4, 4, ".ytd") == 0) return "part texture";
    return "part";
}

static void modelBlock(std::string& out, const char* label, const ModelInfo& m, const char* what)
{
    char line[1024];
    if (m.file.empty()) {
        if (!m.baseName.empty())
            _snprintf_s(line, _TRUNCATE, "  %-22s %s\r\n  %-22s   %-15s base game (GTA V), hash 0x%08X\r\n",
                        label, m.baseName.c_str(), "", "source", m.hash);
        else
            _snprintf_s(line, _TRUNCATE, "  %-22s base game %s (hash 0x%08X)\r\n", label, what, m.hash);
        out += line;
        return;
    }
    _snprintf_s(line, _TRUNCATE, "  %-22s %s\r\n", label, m.file.c_str());
    out += line;
    auto detail = [&](const char* k, const std::string& v) {
        _snprintf_s(line, _TRUNCATE, "  %-22s   %-15s %s\r\n", "", k, v.c_str());
        out += line;
    };
    std::string why, path = texoverridePath("", m.file, &why);
    detail("texoverride", path.empty() ? "not replaceable: " + why : path);
    std::string stem = m.file.substr(0, m.file.find_last_of('.'));
    size_t start = 0;
    bool any = false;
    while (start < m.related.size()) {
        size_t comma = m.related.find(',', start);
        std::string f = m.related.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (_stricmp(f.c_str(), m.file.c_str()) != 0) { detail(fileKind(stem, f), f); any = true; }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (!any) detail("other files", m.related.empty() ? "(server file list not read yet)" : "none");
    // texoverride takes weapon files (.ydr, .ytd) by exact name, straight into tex_overrides/
    else detail("", "(each of these also goes straight into tex_overrides/)");
}

// The same weapon with the same parts again gets one line pointing back at its first block.
static void writeWeaponLog(const WeaponState& s, const Held& h)
{
    std::string path = outPath("Weapons", "Weapons.txt");
    std::string text;
    static bool started = false;
    if (!started) {
        started = true;
        if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            text += "Asset Lister " ASSETLISTER_VERSION_STR " - weapons taken in hand\r\n";
            text += "Session started " + clockDate() + ", game build " + std::to_string(runningGameBuild()) + "\r\n";
            text += "One block per weapon, with its server files and attached parts. Only your own\r\n";
            text += "character is recorded.\r\n";
        }
    }
    char key[160];
    int n = _snprintf_s(key, _TRUNCATE, "%08X", h.modelHash);
    for (int i = 0; i < h.parts && n > 0 && n < (int)sizeof key - 10; ++i)
        n += _snprintf_s(key + n, sizeof key - n, _TRUNCATE, "+%08X", h.partHash[i]);
    static std::unordered_map<std::string, std::string> firstSeen;   // configuration -> time
    std::string now = clockTime();
    auto seen = firstSeen.find(key);
    if (seen != firstSeen.end()) {
        text += "\r\n[" + now + "] " + shortName(s.model, "weapon") + " again (as at " + seen->second + ")\r\n";
        outAppend(path, text);
        return;
    }
    firstSeen[key] = now;
    text += "\r\n[" + now + "] " + std::string(66, '-') + "\r\n";
    modelBlock(text, "Weapon", s.model, "weapon");
    if (s.parts.empty()) text += "  Attached parts         none\r\n";
    for (size_t i = 0; i < s.parts.size(); ++i) modelBlock(text, i == 0 ? "Attached parts" : "", s.parts[i], "part");
    outAppend(path, text);
}

static int g_snapshots = 0;

// A press that finds nothing changed since the previous snapshot writes one line.
static void writeSnapshot()
{
    std::string path = outPath("Outfits", "Outfits.txt");
    std::string text;
    if (++g_snapshots == 1) {
        DWORD attr = GetFileAttributesA(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            text += "Asset Lister " ASSETLISTER_VERSION_STR " - outfit snapshots\r\n";
            text += "Session started " + clockDate() + ", game build " + std::to_string(runningGameBuild()) + "\r\n";
            text += "Each press of " + g_set.snapshotKey.text + " adds a snapshot at the bottom of this file.\r\n";
            text += "Only your own character is recorded. Weapons are in Weapons\\" + outStamp() + "-Weapons.txt.\r\n";
        }
    }
    std::string body = g_set.trackOutfit ? clothesSnapshotText()
                                         : "  CLOTHING\r\n  --------\r\n  Outfit tracking is off (assetlister.ini, [Tracking] Outfit).\r\n";

    static std::string lastBody;
    static int lastFull = 0;
    char head[128];
    _snprintf_s(head, _TRUNCATE, "  SNAPSHOT #%d", g_snapshots);
    std::string when = clockDate() + "  " + clockTime();
    auto titled = [&](char ruleChar) {
        const std::string rule(78, ruleChar);
        std::string title = head;
        title += std::string(rule.size() > title.size() + when.size() + 2 ? rule.size() - title.size() - when.size() - 2 : 1, ' ') + when;
        return "\r\n" + rule + "\r\n" + title + "\r\n";
    };
    if (lastFull && body == lastBody) {
        char note[96];
        _snprintf_s(note, _TRUNCATE, "  Unchanged since #%d.\r\n", lastFull);
        text += titled('-') + note;
        outAppend(path, text);
        flow("SNAPSHOT", "#%d: unchanged since #%d", g_snapshots, lastFull);
        return;
    }
    text += titled('=') + std::string(78, '=') + "\r\n\r\n" + body;
    lastBody = body;
    lastFull = g_snapshots;
    outAppend(path, text);
    flow("SNAPSHOT", "#%d saved to Outfits\\%s-Outfits.txt", g_snapshots, outStamp().c_str());
}

// The snapshot key before the outfit is located searches first and writes when the search
// has finished or after a few seconds, whichever comes first.
static ULONGLONG g_snapDue = 0;

static void requestSnapshot()
{
    if (g_snapDue) return;
    if (g_set.trackOutfit && !clothesLocated()) {
        clothesRequestRescan();
        g_snapDue = GetTickCount64() + 5000;
        flow("SNAPSHOT", "Outfit not located yet; searching before the snapshot is written");
        return;
    }
    writeSnapshot();
}

static void snapshotWhenReady()
{
    if (!g_snapDue) return;
    if (!clothesReady() && GetTickCount64() < g_snapDue) return;
    g_snapDue = 0;
    writeSnapshot();
}

static void* localPedSafe()
{
    __try { return g_getLocalPed(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

bool w2ConnectProbe()
{
    void* ev = cfxSymbol("rage-nutsnbolts-five.dll", "?OnMainGameFrame@@3V?$fwEvent@$$V@@A");
    if (!ev) return false;
    return cfxConnect(ev, [] {
        if (!g_ready) return true;
        static bool snapDown = false, rescanDown = false;
        // This runs inside FiveM's event dispatch: no C++ exception may leave it.
        try {
            if (hotkeyPressed(g_set.rescanKey, &rescanDown) && g_set.trackOutfit) clothesRequestRescan();
            if (g_set.trackWeapon) probe();
            if (g_set.trackOutfit) clothesFrame(localPedSafe());
            if (hotkeyPressed(g_set.snapshotKey, &snapDown)) requestSnapshot();
            snapshotWhenReady();
        }
        catch (...) {}
        return true;   // false would stop the rest of FiveM's handlers from running
    });
}
