#include "clothes.h"
#include "rawtable.h"
#include "strstore.h"
#include "log.h"
#include "out.h"
#include "settings.h"
#include "texopath.h"
#include "names.h"
#include "tattoos.h"
#include "pattern.h"
#include "streamhook.h"
#include <algorithm>
#include <windows.h>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <unordered_map>
#include <vector>
#include <unordered_set>
#include <vector>
#include <share.h>

// The clothing layout is not documented, so it is found at runtime: read only, from the local
// ped, at most two pointers deep, and used only once slot order and model/texture pairs prove it.

static const char* kComp[12] = { "head", "berd", "hair", "uppr", "lowr", "hand",
                                 "feet", "teef", "accs", "task", "decl", "jbib" };
static const char* kSlotName[12] = { "Head", "Masks", "Hair", "Torso", "Pants", "Hands",
                                     "Shoes", "Accessories", "Undershirt", "Armour", "Decals", "Shirts" };
static const int kSlotOrder[12] = { 11, 8, 4, 6, 3, 7, 10, 5, 9, 1, 0, 2 };

// Prop anchors (p_<anchor>_<nnn>.ydd), in texoverride's gate.cpp order.
static const char* kAnchor[11] = { "head", "eyes", "ears", "mouth", "lhand", "rhand",
                                   "lwrist", "rwrist", "hip", "lfoot", "rfoot" };
static const char* kAnchorName[11] = { "Hats", "Glasses", "Ears", "Mouth", "Left hand", "Right hand",
                                       "Watches", "Bracelets", "Hip", "Left foot", "Right foot" };
static const int kAnchorOrder[11] = { 0, 1, 2, 6, 7, 3, 4, 5, 8, 9, 10 };

struct Named
{
    std::string file;
    std::string resource;
    int comp;                       // slot, or anchor for props
    std::vector<std::string> also;  // other resources that stream the same file
};

static std::unordered_map<uint32_t, Named> g_ydd, g_ytd;   // global streaming index -> file
static std::unordered_map<uint32_t, Named> g_pydd, g_pytd; // the same for prop files
static StrModule g_yddMod, g_ytdMod;
static bool g_mapsBuilt = false;
struct IdRange { uint32_t lo = 0xFFFFFFFF, hi = 0; };
static IdRange g_yddRange, g_ytdRange;

static IdRange rangeOf(const std::unordered_map<uint32_t, Named>& map)
{
    IdRange r;
    for (auto& kv : map) { if (kv.first < r.lo) r.lo = kv.first; if (kv.first > r.hi) r.hi = kv.first; }
    return r;
}

struct Layout
{
    int depth = -1;              // pointers followed from the ped: 0, 1 or 2
    uint32_t hop[2] = {};        // offsets of those pointers
    uint32_t dwdOff = 0;         // 12 x int32 drawable dictionary indices
    uint32_t txdOff = 0;         // 12 x int32 texture dictionary indices (if found)
    bool dwdLocal = false;       // stored as module-local index instead of global
    bool txdLocal = false;
    bool haveTxd = false;
    bool dwd16 = false;          // 12 x uint16 instead of 12 x int32
    bool txd16 = false;
};
static Layout g_layout;

// Written by the background thread, read by the frame thread: always through this lock.
static SRWLOCK g_layoutLock = SRWLOCK_INIT;

static void setLayout(const Layout& l)
{
    AcquireSRWLockExclusive(&g_layoutLock);
    g_layout = l;
    ReleaseSRWLockExclusive(&g_layoutLock);
}

static Layout getLayout()
{
    AcquireSRWLockShared(&g_layoutLock);
    Layout l = g_layout;
    ReleaseSRWLockShared(&g_layoutLock);
    return l;
}

static volatile LONG g_found = 0;
static volatile LONG g_slow = 0;       // the fast searches ended without a result: once a minute now
static ULONGLONG g_nextTry = 0;        // background thread only
static void* volatile g_pedForScan = nullptr;
static int g_attempts = 0;
static const int kFastAttempts = 30;   // every 10 seconds, about 5 minutes
static const ULONGLONG kSlowInterval = 60000;

struct NearMiss { int matches = 0; int depth = -1; uint32_t hop0 = 0, hop1 = 0, off = 0; bool w16 = false; };
static NearMiss g_near;
static int g_curDepth = 0;
static uint32_t g_curHop0 = 0, g_curHop1 = 0;
static int g_lastYdd = -1, g_lastYtd = -1;

// Slot of a ped component file: <comp>_<nnn>_... (drawable) or <comp>_diff_<nnn>_... (texture).
static int compOf(const std::string& file)
{
    size_t slash = file.find_last_of('/');
    std::string base = slash == std::string::npos ? file : file.substr(slash + 1);
    for (int i = 0; i < 12; ++i) {
        if (base.size() < 9 || _strnicmp(base.c_str(), kComp[i], 4) != 0 || base[4] != '_') continue;
        size_t at = 5;
        if (!_strnicmp(base.c_str() + at, "diff_", 5)) at += 5;
        if (base.size() >= at + 3 && isdigit((unsigned char)base[at]) &&
            isdigit((unsigned char)base[at + 1]) && isdigit((unsigned char)base[at + 2]))
            return i;
    }
    return -1;
}

static int propOf(const std::string& file, size_t* numAt = nullptr)
{
    size_t slash = file.find_last_of('/');
    std::string base = slash == std::string::npos ? file : file.substr(slash + 1);
    if (base.size() < 6 || _strnicmp(base.c_str(), "p_", 2) != 0) return -1;
    for (int i = 0; i < 11; ++i) {
        size_t len = strlen(kAnchor[i]);
        if (_strnicmp(base.c_str() + 2, kAnchor[i], len) != 0 || base.size() <= 2 + len || base[2 + len] != '_') continue;
        size_t at = 3 + len;
        if (!_strnicmp(base.c_str() + at, "diff_", 5)) at += 5;
        if (base.size() >= at + 3 && isdigit((unsigned char)base[at]) &&
            isdigit((unsigned char)base[at + 1]) && isdigit((unsigned char)base[at + 2])) {
            if (numAt) *numAt = (slash == std::string::npos ? 0 : slash + 1) + at;
            return i;
        }
    }
    return -1;
}

// FiveM registers "<collection>^<file>" as "<collection>/<file>" (LoadStreamingFile.cpp).
static bool parseRaw(const std::string& raw, const char* ext, std::string* key, std::string* res, std::string* file)
{
    static const char kPre[] = "compcache:/";
    if (raw.compare(0, sizeof kPre - 1, kPre) != 0) return false;
    size_t extLen = strlen(ext);
    if (raw.size() < extLen + 2 || _stricmp(raw.c_str() + raw.size() - extLen, ext) != 0) return false;
    size_t r0 = sizeof kPre - 1;
    size_t r1 = raw.find('/', r0);
    if (r1 == std::string::npos) return false;
    *res = raw.substr(r0, r1 - r0);
    std::string rest = raw.substr(r1 + 1);
    for (auto& c : rest) if (c == '^') c = '/';
    *file = rest;
    *key = rest.substr(0, rest.size() - extLen);
    return true;
}

// Several resources can stream the same collection and file, which share one slot. The last one
// registered is kept as the resource; the others are listed in "also".
static void putNamed(std::unordered_map<uint32_t, Named>* map, uint32_t id, const std::string& file,
                     const std::string& res, int comp)
{
    auto same = [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) == 0; };
    auto it = map->find(id);
    if (it == map->end()) { (*map)[id] = { file, res, comp, {} }; return; }
    Named& n = it->second;
    if (!same(n.resource, res)) {
        if (std::none_of(n.also.begin(), n.also.end(), [&](const std::string& r) { return same(r, n.resource); }))
            n.also.push_back(n.resource);
        n.also.erase(std::remove_if(n.also.begin(), n.also.end(), [&](const std::string& r) { return same(r, res); }),
                     n.also.end());
        n.resource = res;
    }
    n.file = file;
    n.comp = comp;
}

static int buildMap(int table, const char* ext, const StrModule& mod, std::unordered_map<uint32_t, Named>* out,
                    std::unordered_map<uint32_t, Named>* props)
{
    std::vector<std::string> names;
    if (!rawTableNames(table, &names)) return -1;
    int n = 0;
    for (auto& raw : names) {
        std::string key, res, file;
        if (!parseRaw(raw, ext, &key, &res, &file)) continue;
        int comp = compOf(file);
        int anchor = comp < 0 ? propOf(file) : -1;
        if (comp < 0 && anchor < 0) continue;
        uint32_t id = strFindSlot(mod, key.c_str());
        if (id == 0xFFFFFFFF) continue;
        if (comp >= 0) { putNamed(out, id, file, res, comp); ++n; }
        else putNamed(props, id, file, res, anchor);
    }
    return n;
}

static bool safeCopy(void* dst, const void* src, size_t n)
{
    __try { memcpy(dst, src, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool plausiblePtr(uint64_t v)
{
    return v > 0x10000 && v < 0x7FFFFFFFFFFFull && (v & 7) == 0;
}

// Another ped: same vtable as the local ped, different object. Never entered.
static bool isOtherPed(uint64_t p, const uint8_t* ped)
{
    if ((const uint8_t*)p == ped) return false;
    uint64_t vt = 0, own = 0;
    if (!safeCopy(&own, ped, 8) || !safeCopy(&vt, (const void*)p, 8)) return false;
    return own != 0 && vt == own;
}

static int32_t elem(const uint8_t* p, int i, bool w16)
{
    if (w16) { uint16_t v = ((const uint16_t*)p)[i]; return v == 0xFFFF ? -1 : (int32_t)v; }
    return ((const int32_t*)p)[i];
}

// Best 12-index array in buf: int32, or uint16 (a strLocalIndex may be 16-bit). Offset or -1.
static int bestArray(const uint8_t* buf, size_t n, const std::unordered_map<uint32_t, Named>& map,
                     uint32_t base, const IdRange& range, bool w16Pass, bool* local, bool* w16Out,
                     int* matchesOut, bool trackNear = false)
{
    int bestOff = -1, best = 0;
    for (int w = w16Pass ? 1 : 0; w < (w16Pass ? 2 : 1); ++w) {
        const bool w16 = w == 1;
        const size_t width = w16 ? 24 : 48, step = w16 ? 2 : 4;
        for (size_t off = 0; off + width <= n; off += step) {
            const uint8_t* a = buf + off;
            for (int interp = 0; interp < 2; ++interp) {
                int matches = 0;
                bool bad = false;
                for (int i = 0; i < 12 && !bad; ++i) {
                    int32_t v = elem(a, i, w16);
                    if (v <= 0) continue;
                    uint32_t id = interp ? (uint32_t)v + base : (uint32_t)v;
                    if (id < range.lo || id > range.hi) continue;
                    auto it = map.find(id);
                    if (it == map.end()) continue;           // base-game file or not an index: neutral
                    if (it->second.comp != i) bad = true;    // a file in the wrong slot kills it
                    else ++matches;
                }
                if (bad) continue;
                if (trackNear && matches > g_near.matches) {
                    g_near = { matches, g_curDepth, g_curHop0, g_curHop1, (uint32_t)off, w16 };
                }
                if (matches >= 3 && matches > best) {
                    best = matches; bestOff = (int)off; *local = interp == 1; *w16Out = w16;
                }
            }
        }
    }
    if (matchesOut) *matchesOut = best;
    return bestOff;
}

static void collAndNumber(const std::string& file, std::string* coll, std::string* num)
{
    size_t slash = file.find_last_of('/');
    *coll = slash == std::string::npos ? std::string() : file.substr(0, slash);
    std::string base = slash == std::string::npos ? file : file.substr(slash + 1);
    size_t at = 5;   // past "<comp>_"
    if (base.size() > at + 5 && !_strnicmp(base.c_str() + at, "diff_", 5)) at += 5;
    *num = base.size() >= at + 3 ? base.substr(at, 3) : std::string();
}

static bool g_w16Pass = false;   // set by discover: 32-bit pass first, 16-bit only if that fails

// Accepted only with all three: a drawable array with >= 3 files in their own slots, a texture
// array in the same object with >= 3, and matching model/texture pairs (none wrong, >= 2 agree).
static bool tryObject(const uint8_t* obj, size_t size, Layout* l)
{
    std::vector<uint8_t> buf(size);
    if (!safeCopy(buf.data(), obj, size)) return false;
    int m = 0;
    bool local = false, w16 = false;
    int off = bestArray(buf.data(), size, g_ydd, g_yddMod.base, g_yddRange, g_w16Pass, &local, &w16, &m, true);
    if (off < 0) return false;
    int mt = 0;
    bool tlocal = false, t16 = false;
    int toff = bestArray(buf.data(), size, g_ytd, g_ytdMod.base, g_ytdRange, g_w16Pass, &tlocal, &t16, &mt);
    if (toff < 0) return false;

    int agree = 0;
    for (int i = 0; i < 12; ++i) {
        int32_t dv = elem(buf.data() + off, i, w16), tv = elem(buf.data() + toff, i, t16);
        if (dv <= 0 || tv <= 0) continue;
        auto d = g_ydd.find(local ? (uint32_t)dv + g_yddMod.base : (uint32_t)dv);
        auto t = g_ytd.find(tlocal ? (uint32_t)tv + g_ytdMod.base : (uint32_t)tv);
        if (d == g_ydd.end() || t == g_ytd.end()) continue;
        std::string dc, dn, tc, tn;
        collAndNumber(d->second.file, &dc, &dn);
        collAndNumber(t->second.file, &tc, &tn);
        if (_stricmp(dc.c_str(), tc.c_str()) != 0 || dn != tn) return false;
        ++agree;
    }
    if (agree < 2) return false;

    l->dwdOff = (uint32_t)off; l->dwdLocal = local; l->dwd16 = w16;
    l->txdOff = (uint32_t)toff; l->txdLocal = tlocal; l->txd16 = t16; l->haveTxd = true;
    LOG("CLOTHES", "drawables: %d slot(s), textures: %d slot(s), %d model/texture pair(s) agree (%s)",
        m, mt, agree, w16 ? "16-bit" : "32-bit");
    return true;
}

static bool discoverPass(uint8_t* ped);

static bool discover(uint8_t* ped)
{
    g_w16Pass = false;
    if (discoverPass(ped)) return true;
    g_w16Pass = true;
    return discoverPass(ped);
}

static bool discoverPass(uint8_t* ped)
{
    const size_t kPed = 0x2000, kL1 = 0x1000, kL2 = 0x800;
    std::vector<uint8_t> pedBuf(kPed);
    if (!safeCopy(pedBuf.data(), ped, kPed)) { LOG("CLOTHES", "could not read the local ped"); return false; }

    Layout l;
    g_curDepth = 0; g_curHop0 = g_curHop1 = 0;
    if (tryObject(ped, kPed, &l)) { l.depth = 0; setLayout(l); return true; }

// Breadth first: every depth-1 object before any depth-2 object.
    std::unordered_set<uint64_t> seen;
    std::vector<uint32_t> level1;
    for (size_t o1 = 0; o1 + 8 <= kPed; o1 += 8) {
        uint64_t p1 = *(uint64_t*)(pedBuf.data() + o1);
        if (!plausiblePtr(p1) || !seen.insert(p1).second || isOtherPed(p1, ped)) continue;
        level1.push_back((uint32_t)o1);
        g_curDepth = 1; g_curHop0 = (uint32_t)o1;
        if (tryObject((uint8_t*)p1, kL1, &l)) {
            l.depth = 1; l.hop[0] = (uint32_t)o1; setLayout(l); return true;
        }
    }
    std::vector<uint8_t> b1(kL1);
    int level2Budget = 60000;
    for (uint32_t o1 : level1) {
        uint64_t p1 = *(uint64_t*)(pedBuf.data() + o1);
        if (!safeCopy(b1.data(), (void*)p1, kL1)) continue;
        g_curDepth = 2; g_curHop0 = o1;
        for (size_t o2 = 0; o2 + 8 <= kL1 && level2Budget > 0; o2 += 8) {
            uint64_t p2 = *(uint64_t*)(b1.data() + o2);
            if (!plausiblePtr(p2) || !seen.insert(p2).second || isOtherPed(p2, ped)) continue;
            --level2Budget;
            g_curHop1 = (uint32_t)o2;
            if (tryObject((uint8_t*)p2, kL2, &l)) {
                l.depth = 2; l.hop[0] = o1; l.hop[1] = (uint32_t)o2; setLayout(l); return true;
            }
        }
    }
    return false;
}

// Props are proven per item: a prop .ydd index with its own .ytd within 0x80 bytes.

struct PropLayout { int depth = -1; uint32_t hop[2] = {}; uint32_t size = 0; };
static PropLayout g_propLayout;

static void setPropLayout(const PropLayout& l)
{
    AcquireSRWLockExclusive(&g_layoutLock);
    g_propLayout = l;
    ReleaseSRWLockExclusive(&g_layoutLock);
}

static PropLayout getPropLayout()
{
    AcquireSRWLockShared(&g_layoutLock);
    PropLayout l = g_propLayout;
    ReleaseSRWLockShared(&g_layoutLock);
    return l;
}
static volatile LONG g_propFound = 0;

struct PropHit { int anchor; const Named* model; const Named* tex; uint32_t baseIdx; uint32_t off; };

// Offsets where proven prop models were seen. A model index there is read even without a .ytd
// (props with embedded textures). Frame thread only.
static std::vector<uint32_t> g_propSlots;
static volatile LONG g_propSlotsReset = 0;

static bool sameProp(const Named& m, const Named& t)
{
    size_t ma = 0, ta = 0;
    if (propOf(m.file, &ma) != propOf(t.file, &ta) || ma == 0 || ta == 0) return false;
    std::string mc = m.file.substr(0, m.file.find_last_of('/') + 1), tc = t.file.substr(0, t.file.find_last_of('/') + 1);
    return !_stricmp(mc.c_str(), tc.c_str()) && m.file.compare(ma, 3, t.file, ta, 3) == 0;
}

static const Named* propLookup(const std::unordered_map<uint32_t, Named>& map, const StrModule& mod, int32_t v)
{
    if (v <= 0) return nullptr;
    auto it = map.find((uint32_t)v);
    if (it == map.end()) it = map.find((uint32_t)v + mod.base);
    return it == map.end() ? nullptr : &it->second;
}

static std::vector<PropHit> scanProps(const uint8_t* buf, size_t n)
{
    std::vector<PropHit> hits;
    bool seenAnchor[11] = {};
    for (size_t off = 0; off + 4 <= n; off += 4) {
        const Named* m = propLookup(g_pydd, g_yddMod, *(const int32_t*)(buf + off));
        if (!m || seenAnchor[m->comp]) continue;
        size_t lo = off >= 0x80 ? off - 0x80 : 0, hi = off + 0x80 < n ? off + 0x80 : n - 4;
        for (size_t t = lo; t <= hi; t += 4) {
            const Named* tx = propLookup(g_pytd, g_ytdMod, *(const int32_t*)(buf + t));
            if (tx && sameProp(*m, *tx)) {
                hits.push_back({ m->comp, m, tx, 0, (uint32_t)off });
                seenAnchor[m->comp] = true;
                break;
            }
        }
    }
    return hits;
}

static bool propObjectHit(const uint8_t* obj, size_t size)
{
    std::vector<uint8_t> buf(size);
    if (!safeCopy(buf.data(), obj, size)) return false;
    return !scanProps(buf.data(), size).empty();
}

static bool discoverProps(uint8_t* ped)
{
    if (g_pydd.empty() || g_pytd.empty()) return false;
    const size_t kPed = 0x2000, kL1 = 0x1000, kL2 = 0x800;
    std::vector<uint8_t> pedBuf(kPed);
    if (!safeCopy(pedBuf.data(), ped, kPed)) return false;
    PropLayout l;
    if (propObjectHit(ped, kPed)) { l.depth = 0; l.size = kPed; setPropLayout(l); return true; }
    // Breadth first, and never into another ped, as in discoverPass.
    std::unordered_set<uint64_t> seen;
    std::vector<uint32_t> level1;
    for (size_t o1 = 0; o1 + 8 <= kPed; o1 += 8) {
        uint64_t p1 = *(uint64_t*)(pedBuf.data() + o1);
        if (!plausiblePtr(p1) || !seen.insert(p1).second || isOtherPed(p1, ped)) continue;
        level1.push_back((uint32_t)o1);
        if (propObjectHit((uint8_t*)p1, kL1)) {
            l.depth = 1; l.hop[0] = (uint32_t)o1; l.size = kL1; setPropLayout(l); return true;
        }
    }
    std::vector<uint8_t> b1(kL1);
    int level2Budget = 60000;
    for (uint32_t o1 : level1) {
        uint64_t p1 = *(uint64_t*)(pedBuf.data() + o1);
        if (!safeCopy(b1.data(), (void*)p1, kL1)) continue;
        for (size_t o2 = 0; o2 + 8 <= kL1 && level2Budget > 0; o2 += 8) {
            uint64_t p2 = *(uint64_t*)(b1.data() + o2);
            if (!plausiblePtr(p2) || !seen.insert(p2).second || isOtherPed(p2, ped)) continue;
            --level2Budget;
            if (propObjectHit((uint8_t*)p2, kL2)) {
                l.depth = 2; l.hop[0] = o1; l.hop[1] = (uint32_t)o2; l.size = kL2;
                setPropLayout(l); return true;
            }
        }
    }
    return false;
}

static uint8_t* followHops(uint8_t* ped, int depth, const uint32_t hop[2])
{
    if (depth < 0 || depth > 2) return nullptr;
    uint8_t* obj = ped;
    for (int d = 0; d < depth; ++d) {
        uint64_t next = 0;
        if (!safeCopy(&next, obj + hop[d], 8) || !plausiblePtr(next) || isOtherPed(next, ped)) return nullptr;
        obj = (uint8_t*)next;
    }
    return obj;
}

static void savePropLayout(const PropLayout& l, const std::vector<uint32_t>& slots);
static bool readProps(uint8_t* ped, std::vector<PropHit>* out)
{
    const PropLayout l = getPropLayout();   // a copy: the background thread may replace it
    if (l.size < 4 || l.size > 0x2000) return false;
    uint8_t* obj = followHops(ped, l.depth, l.hop);
    if (!obj) return false;
    std::vector<uint8_t> buf(l.size);
    if (!safeCopy(buf.data(), obj, l.size)) return false;
    *out = scanProps(buf.data(), l.size);

    if (InterlockedExchange(&g_propSlotsReset, 0)) g_propSlots.clear();
    bool seenAnchor[11] = {};
    for (auto& h : *out) {
        seenAnchor[h.anchor] = true;
        if (std::find(g_propSlots.begin(), g_propSlots.end(), h.off) == g_propSlots.end()) {
            g_propSlots.push_back(h.off);
            LOG("PROPS", "prop slot learned at +0x%X (%s)", h.off, h.model->file.c_str());
            savePropLayout(l, g_propSlots);
        }
    }
    for (uint32_t off : g_propSlots) {
        if (off > l.size - 4) continue;   // l.size >= 4: no wrap
        int32_t v = *(const int32_t*)(buf.data() + off);
        if (v <= 0) continue;
        if (const Named* m = propLookup(g_pydd, g_yddMod, v)) {
            if (!seenAnchor[m->comp]) { out->push_back({ m->comp, m, nullptr, 0, off }); seenAnchor[m->comp] = true; }
            continue;
        }
        if (!g_set.baseGameNames) continue;
        for (uint32_t idx : { (uint32_t)v, (uint32_t)v + g_yddMod.base }) {
            std::string name = streamingNameForIndex(idx);
            int anchor = name.empty() ? -1 : propOf(name);
            if (anchor >= 0 && !seenAnchor[anchor]) {
                out->push_back({ anchor, nullptr, nullptr, idx, off });
                seenAnchor[anchor] = true;
                break;
            }
        }
    }
    return true;
}

static int g_propTries = 0;
static volatile LONG g_propRescanReq = 0;

// Diagnostics\prop-layout.txt keeps the prop object and its slots for the next session on the
// same build. A stale file is harmless: a value is used only when it names a prop file.
static std::string propLayoutPath() { return std::string(g_dir) + "Diagnostics\\prop-layout.txt"; }

static void savePropLayout(const PropLayout& l, const std::vector<uint32_t>& slots)
{
    char line[256];
    std::string s;
    _snprintf_s(line, _TRUNCATE, "build=%d\r\nobject=%d,%u,%u,%u\r\nslots=", runningGameBuild(), l.depth, l.hop[0], l.hop[1], l.size);
    s += line;
    for (size_t i = 0; i < slots.size(); ++i) { _snprintf_s(line, _TRUNCATE, "%s%u", i ? "," : "", slots[i]); s += line; }
    s += "\r\n";
    outReplace(propLayoutPath(), s);
}

static bool loadPropLayout()
{
    FILE* f = nullptr;
    if (fopen_s(&f, propLayoutPath().c_str(), "r") != 0 || !f) return false;
    char line[1024];
    int build = 0;
    PropLayout l;
    std::vector<uint32_t> slots;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "build=", 6)) build = atoi(line + 6);
        else if (!strncmp(line, "object=", 7))
            sscanf_s(line + 7, "%d,%u,%u,%u", &l.depth, &l.hop[0], &l.hop[1], &l.size);
        else if (!strncmp(line, "slots=", 6))
            for (char* p = line + 6; *p && *p != '\r' && *p != '\n'; ) {
                slots.push_back((uint32_t)strtoul(p, &p, 10));
                if (*p == ',') ++p; else break;
            }
    }
    fclose(f);
    if (build != runningGameBuild() || l.depth < 0 || l.depth > 2 || l.size < 4 || l.size > 0x2000 || (l.size & 3) ||
        l.hop[0] >= 0x2000 || l.hop[1] >= 0x1000 || (l.hop[0] & 7) || (l.hop[1] & 7)) return false;
    // The file can be edited or damaged: keep only slots that fit inside the object, at most 64.
    std::vector<uint32_t> valid;
    for (uint32_t v : slots)
        if (v <= l.size - 4 && !(v & 3) && valid.size() < 64 &&
            std::find(valid.begin(), valid.end(), v) == valid.end()) valid.push_back(v);
    slots.swap(valid);
    if (slots.empty()) return false;
    setPropLayout(l);
    g_propSlots = slots;   // the frame thread does not touch them until g_propFound is set
    LOG("PROPS", "prop object and %zu slot(s) loaded from the last session", slots.size());
    return true;
}

static void propsStep()
{
    if (!g_mapsBuilt) return;
    static bool triedLoad = false;
    if (!triedLoad) {
        triedLoad = true;
        if (!g_propFound && loadPropLayout()) InterlockedExchange(&g_propFound, 1);
    }
    bool forced = InterlockedExchange(&g_propRescanReq, 0) != 0;
    if (g_propFound && !forced) return;
    if (!forced && (++g_propTries % 3) != 0) return;
    void* ped = g_pedForScan;
    if (!ped) return;
    PropLayout old = g_propLayout;
    InterlockedExchange(&g_propFound, 0);
    // A result read while the character changed is dropped: only the current ped is read.
    if (discoverProps((uint8_t*)ped) && g_pedForScan == ped) {
        const PropLayout& l = g_propLayout;
        LOG("PROPS", "prop object: depth %d (ped+0x%X -> +0x%X), %u bytes", l.depth, l.hop[0], l.hop[1], l.size);
        if (old.depth != l.depth || old.hop[0] != l.hop[0] || old.hop[1] != l.hop[1])
            InterlockedExchange(&g_propSlotsReset, 1);
        InterlockedExchange(&g_propFound, 1);
    }
    else if (old.depth >= 0) {
        setPropLayout(old);
        InterlockedExchange(&g_propFound, 1);
        if (forced) LOG("PROPS", "outfit key: no server prop worn, kept the previous prop object");
    }
    else if (forced) LOG("PROPS", "outfit key: no server prop found (wear at least one server hat, glasses, watch...)");
}

static volatile LONG g_rescanReq = 0;
static volatile LONG g_rescanning = 0;
static volatile LONG g_fullWrite = 0;

bool clothesWantsStep() { return g_rescanReq != 0; }

static void logLayout(const char* why)
{
    const Layout& l = g_layout;
    if (l.depth == 0) LOG("CLOTHES", "%slayout: ped -> drawables @+0x%X", why, l.dwdOff);
    else if (l.depth == 1) LOG("CLOTHES", "%slayout: ped+0x%X -> drawables @+0x%X", why, l.hop[0], l.dwdOff);
    else LOG("CLOTHES", "%slayout: ped+0x%X -> +0x%X -> drawables @+0x%X", why, l.hop[0], l.hop[1], l.dwdOff);
    if (l.haveTxd) LOG("CLOTHES", "%slayout: textures @+0x%X in the same object", why, l.txdOff);
}

static std::string keyName(const Hotkey& k, const char* fallback) { return k.vk ? k.text : std::string(fallback); }

bool clothesBackgroundStep()
{
    const bool forced = g_rescanReq != 0;
    if (forced) InterlockedExchange(&g_propRescanReq, 1);
    propsStep();
    tattoosBackground();

    // A new character (respawn, model change, character selection) before the outfit is located:
    // search at the fast rate again.
    static void* lastPed = nullptr;
    void* curPed = g_pedForScan;
    if (curPed && curPed != lastPed) {
        if (lastPed && !g_found && (g_attempts > 0 || g_slow)) {
            LOG("CLOTHES", "character changed; searching at the fast rate again");
            g_attempts = 0;
            InterlockedExchange(&g_slow, 0);
        }
        lastPed = curPed;
    }

    if (forced) {
        InterlockedExchange(&g_rescanReq, 0);
        if (g_found) {
            InterlockedExchange(&g_rescanning, 1);
            Layout old = g_layout;
            void* ped = g_pedForScan;
            bool ok = ped && discover((uint8_t*)ped) && g_pedForScan == ped;
            if (!ok) setLayout(old);
            const bool same = ok && old.depth == g_layout.depth && old.hop[0] == g_layout.hop[0] &&
                              old.hop[1] == g_layout.hop[1] && old.dwdOff == g_layout.dwdOff;
            if (!ok) LOG("CLOTHES", "rescan: search found nothing new, kept the previous layout");
            else if (same) LOG("CLOTHES", "rescan: layout unchanged");
            else logLayout("rescan: NEW ");
            if (!ok)
                flow("OUTFIT", "Rescan done: no other location found, the current one is kept and still in use. "
                               "Fewer than 3 server clothing items may be worn right now.");
            else flow("OUTFIT", "Rescan done%s", same ? ": location unchanged" : ": new location in use");
            g_near = NearMiss();
            InterlockedExchange(&g_rescanning, 0);
            InterlockedExchange(&g_fullWrite, 1);
            return true;
        }
        if (g_slow) {
            LOG("CLOTHES", "rescan: searching at the fast rate again");
            g_attempts = 0;
            InterlockedExchange(&g_slow, 0);
        }
        flow("OUTFIT", "Searching for the outfit now");
    }
    if (g_found) return true;
    if (g_slow && GetTickCount64() < g_nextTry) return true;

    if (!g_mapsBuilt) {
        if (!strModuleFor("ydd", &g_yddMod) || !strModuleFor("ytd", &g_ytdMod)) {
            LOG("CLOTHES", "streaming modules for .ydd/.ytd not reachable yet");
            return false;
        }
        g_ydd.clear(); g_ytd.clear(); g_pydd.clear(); g_pytd.clear();
        int nd = buildMap(0, ".ydd", g_yddMod, &g_ydd, &g_pydd);
        int nt = buildMap(1, ".ytd", g_ytdMod, &g_ytd, &g_pytd);
        LOG("CLOTHES", "name maps: %d server .ydd, %d server .ytd component file(s), %zu/%zu prop .ydd/.ytd resolved to slots",
            nd, nt, g_pydd.size(), g_pytd.size());
// Search only once the counts stop growing, so the maps hold the whole server list.
        bool stable = nd >= 50 && nd == g_lastYdd && nt == g_lastYtd;
        g_lastYdd = nd; g_lastYtd = nt;
        if (!stable) {
            if (forced)
                flow("OUTFIT", "The server's clothing files are still loading. The outfit is searched for "
                               "automatically once they are complete; no key press is needed.");
            return false;
        }
        g_yddRange = rangeOf(g_ydd);
        g_ytdRange = rangeOf(g_ytd);
        g_mapsBuilt = true;
        flow("SERVER", "Clothing received: %d models, %d textures, %zu prop models", nd, nt, g_pydd.size());
    }

    void* ped = g_pedForScan;
    if (!ped) return false;
    ++g_attempts;
    if (discover((uint8_t*)ped)) {
        if (g_pedForScan != ped) {
            LOG("CLOTHES", "search %d: the character changed during the search; result dropped", g_attempts);
            return false;
        }
        logLayout("");
        InterlockedExchange(&g_fullWrite, 1);
        InterlockedExchange(&g_found, 1);
        return true;
    }
    if (g_near.matches == 0)
        LOG("CLOTHES", "search %d: not found; no worn server file index seen anywhere near the ped", g_attempts);
    else
        LOG("CLOTHES", "search %d: not found; closest was %d slot(s) at depth %d (ped+0x%X -> +0x%X, array @+0x%X, %s)",
            g_attempts, g_near.matches, g_near.depth, g_near.hop0, g_near.hop1, g_near.off, g_near.w16 ? "16-bit" : "32-bit");
    g_near = NearMiss();
    const std::string snapKey = keyName(g_set.snapshotKey, "the Snapshot key");
    const std::string rescanKey = keyName(g_set.rescanKey, "the Rescan key");
    if (forced)
        flow("OUTFIT", "Outfit not located: fewer than 3 server clothing items were recognized on your character. "
                       "Make sure you are in game, not on the login or character-selection screen, and wear at least "
                       "3 server clothing items, then press %s again.", rescanKey.c_str());
    if (g_slow) {
        g_nextTry = GetTickCount64() + kSlowInterval;
        return true;
    }
    if (g_attempts >= kFastAttempts) {
        LOG("CLOTHES", "no result after %d searches; searching once a minute from now on", g_attempts);
        flow("OUTFIT", "Outfit not located yet: fewer than 3 server clothing items were recognized on your character. "
                       "This is expected while on the login or character-selection screen. Asset Lister keeps "
                       "searching once a minute. Once you are in game wearing at least 3 server clothing items, "
                       "press %s or %s to search at once.", snapKey.c_str(), rescanKey.c_str());
        InterlockedExchange(&g_slow, 1);
        g_nextTry = GetTickCount64() + kSlowInterval;
        return true;
    }
    return false;
}

static const Named* lookup(const std::unordered_map<uint32_t, Named>& map, int32_t v, bool local, uint32_t base)
{
    if (v < 0) return nullptr;
    auto it = map.find(local ? (uint32_t)v + base : (uint32_t)v);
    return it == map.end() ? nullptr : &it->second;
}

static bool readArrays(uint8_t* ped, const Layout& l, int32_t dwd[12], int32_t txd[12])
{
    uint8_t* obj = followHops(ped, l.depth, l.hop);
    if (!obj) return false;
    uint8_t raw[48];
    if (!safeCopy(raw, obj + l.dwdOff, l.dwd16 ? 24 : 48)) return false;
    for (int i = 0; i < 12; ++i) dwd[i] = elem(raw, i, l.dwd16);
    if (l.haveTxd) {
        if (!safeCopy(raw, obj + l.txdOff, l.txd16 ? 24 : 48)) return false;
        for (int i = 0; i < 12; ++i) txd[i] = elem(raw, i, l.txd16);
    }
    return true;
}

struct Worn
{
    const Named* model = nullptr;
    const Named* tex = nullptr;
    uint32_t dwdIdx = 0, txdIdx = 0;
};

static std::string baseGameName(const Worn& w)
{
    if (!g_set.baseGameNames || !w.dwdIdx) return std::string();
    std::string m = streamingNameForIndex(w.dwdIdx);
    if (m.empty()) return m;
    std::string t = w.txdIdx ? streamingNameForIndex(w.txdIdx) : std::string();
    return t.empty() ? m : m + " + " + t;
}
static Worn g_cur[12];          // the 12 component slots
static Worn g_curProp[11];      // props, by anchor; empty when nothing is worn there
static bool g_clothesKnown = false, g_propsKnown = false;

static std::string fileOf(const Named* n)   // "coll/lowr_089_u.ydd" -> "lowr_089_u.ydd"
{
    if (!n) return std::string();
    size_t s = n->file.find_last_of('/');
    return s == std::string::npos ? n->file : n->file.substr(s + 1);
}

static std::string collOf(const Named* n)   // "coll/lowr_089_u.ydd" -> "coll"
{
    if (!n) return std::string();
    size_t s = n->file.find_last_of('/');
    return s == std::string::npos ? std::string() : n->file.substr(0, s);
}

static std::string flowItem(const Worn& w)
{
    if (!w.model && !w.tex) {
        std::string n = baseGameName(w);
        return n.empty() ? "base game item" : n + "  (base game)";
    }
    std::string s = w.model ? fileOf(w.model) : std::string("(base game model)");
    if (w.tex) s += " + " + fileOf(w.tex);
    const Named* n = w.model ? w.model : w.tex;
    s += "  (" + n->resource;
    for (size_t i = 0; i < n->also.size(); ++i) s += (i ? ", " : ", also in: ") + n->also[i];
    s += ")";
    return s;
}

static bool sameWorn(const Worn& a, const Worn& b)
{
    return a.model == b.model && a.tex == b.tex && a.dwdIdx == b.dwdIdx && a.txdIdx == b.txdIdx;
}

static void clothesSample(void* localPed, bool full)
{
    if (!g_found || g_rescanning) return;
    int32_t dwd[12], txd[12];
    for (int i = 0; i < 12; ++i) txd[i] = -1;
    const Layout l = getLayout();   // a copy: a rescan may replace it
    if (!readArrays((uint8_t*)localPed, l, dwd, txd)) return;

    Worn now[12];
    for (int i = 0; i < 12; ++i) {
        now[i].model = lookup(g_ydd, dwd[i], l.dwdLocal, g_yddMod.base);
        now[i].tex = l.haveTxd ? lookup(g_ytd, txd[i], l.txdLocal, g_ytdMod.base) : nullptr;
        if (dwd[i] > 0) now[i].dwdIdx = l.dwdLocal ? (uint32_t)dwd[i] + g_yddMod.base : (uint32_t)dwd[i];
        if (l.haveTxd && txd[i] > 0) now[i].txdIdx = l.txdLocal ? (uint32_t)txd[i] + g_ytdMod.base : (uint32_t)txd[i];
    }
    // Two equal samples before a change counts: a slot mid-swap reads half-old for a frame.
    static Worn pend[12];
    static bool pending = false;
    bool same = g_clothesKnown && !full, samePend = pending;
    for (int i = 0; i < 12; ++i) {
        if (!sameWorn(now[i], g_cur[i])) same = false;
        if (!sameWorn(now[i], pend[i])) samePend = false;
    }
    if (same) { pending = false; return; }
    if (!samePend) { for (int i = 0; i < 12; ++i) pend[i] = now[i]; pending = true; return; }
    pending = false;

    if (!g_clothesKnown || full) {
        int server = 0;
        for (int i = 0; i < 12; ++i) if (now[i].model || now[i].tex) ++server;
        flow("OUTFIT", "Outfit located: %d of 12 slots hold server items", server);
        for (int i : kSlotOrder)
            if (now[i].model || now[i].tex) flow("OUTFIT", "%-12s %s", kSlotName[i], flowItem(now[i]).c_str());
    }
    else {
        for (int i = 0; i < 12; ++i)
            if (!sameWorn(now[i], g_cur[i])) flow("OUTFIT", "%-12s %s", kSlotName[i], flowItem(now[i]).c_str());
    }
    for (int i = 0; i < 12; ++i) g_cur[i] = now[i];
    g_clothesKnown = true;
}

static void propsSample(void* localPed, bool full)
{
    if (!g_propFound) return;
    std::vector<PropHit> hits;
    if (!readProps((uint8_t*)localPed, &hits)) return;
    Worn now[11];
    for (auto& h : hits) { now[h.anchor].model = h.model; now[h.anchor].tex = h.tex; now[h.anchor].dwdIdx = h.baseIdx; }

    static Worn pend[11];
    static bool pending = false;
    bool same = g_propsKnown && !full, samePend = pending;
    for (int a = 0; a < 11; ++a) {
        if (!sameWorn(now[a], g_curProp[a])) same = false;
        if (!sameWorn(now[a], pend[a])) samePend = false;
    }
    if (same) { pending = false; return; }
    if (!samePend) { for (int a = 0; a < 11; ++a) pend[a] = now[a]; pending = true; return; }
    pending = false;

    for (int a = 0; a < 11; ++a) {
        bool changed = !g_propsKnown || full || !sameWorn(now[a], g_curProp[a]);
        if (!changed) continue;
        if (now[a].model || now[a].dwdIdx) flow("PROP", "%-12s %s", kAnchorName[a], flowItem(now[a]).c_str());
        else if (g_propsKnown && (g_curProp[a].model || g_curProp[a].dwdIdx)) flow("PROP", "%-12s removed", kAnchorName[a]);
    }
    for (int a = 0; a < 11; ++a) g_curProp[a] = now[a];
    g_propsKnown = true;
}

void clothesRequestRescan()
{
    if (!g_rescanReq) {
        LOG("CLOTHES", "rescan requested");
        InterlockedExchange(&g_rescanReq, 1);
    }
}

bool clothesLocated() { return g_found != 0; }
bool clothesReady() { return g_clothesKnown; }

void clothesFrame(void* localPed)
{
    g_pedForScan = localPed;   // the background search reads from this; a respawn changes it
    static ULONGLONG next = 0;
    ULONGLONG now = GetTickCount64();
    if (now < next || !localPed) return;
    next = now + 250;
    bool full = InterlockedExchange(&g_fullWrite, 0) != 0;
    clothesSample(localPed, full);
    propsSample(localPed, full);
    tattoosFrame(localPed, full);
}

static void block(std::string& out, const std::string& label, const Worn& w)
{
    char line[512];
    if (!w.model && !w.tex) {
        std::string m = g_set.baseGameNames && w.dwdIdx ? streamingNameForIndex(w.dwdIdx) : std::string();
        if (m.empty()) {
            _snprintf_s(line, _TRUNCATE, "  %-22s base game item\r\n", label.c_str());
            out += line;
            return;
        }
        _snprintf_s(line, _TRUNCATE, "  %-22s %s\r\n", label.c_str(), m.c_str());
        out += line;
        std::string t = w.txdIdx ? streamingNameForIndex(w.txdIdx) : std::string();
        if (!t.empty()) { _snprintf_s(line, _TRUNCATE, "  %-22s   %-12s %s\r\n", "", "texture", t.c_str()); out += line; }
        _snprintf_s(line, _TRUNCATE, "  %-22s   %-12s %s\r\n", "", "source", "base game (GTA V)");
        out += line;
        return;
    }
    const Named* main = w.model ? w.model : w.tex;
    _snprintf_s(line, _TRUNCATE, "  %-22s %s\r\n", label.c_str(), w.model ? fileOf(w.model).c_str() : "(base game model)");
    out += line;
    auto detail = [&](const char* k, const std::string& v) {
        if (v.empty()) return;
        _snprintf_s(line, _TRUNCATE, "  %-22s   %-12s %s\r\n", "", k, v.c_str());
        out += line;
    };
    detail("texture", w.tex ? fileOf(w.tex) : std::string("(no separate .ytd; textures are inside the model)"));
    detail("collection", collOf(main));
// texoverride: model and texture both go into the collection folder.
    bool first = true;
    for (const Named* n : { w.model, w.tex }) {
        if (!n) continue;
        std::string why, path = texoverridePath(collOf(n), fileOf(n), &why);
        detail(first ? "texoverride" : "", path.empty() ? "not replaceable: " + why : path);
        first = false;
    }
}

std::string clothesSnapshotText()
{
    std::string out;
    out += "  CLOTHING\r\n  --------\r\n";
    if (!g_clothesKnown) {
        const std::string snapKey = keyName(g_set.snapshotKey, "the Snapshot key");
        const std::string rescanKey = keyName(g_set.rescanKey, "the Rescan key");
        if (!g_mapsBuilt)
            out += "  Not located yet: the server's clothing files are still loading. This takes about\r\n"
                   "  two minutes after joining. Press " + snapKey + " again after that.\r\n";
        else
            out += "  Not located: fewer than 3 server clothing items were recognized on your character.\r\n"
                   "  This is expected while on the login or character-selection screen. Asset Lister\r\n"
                   "  keeps searching once a minute. Once you are in game wearing at least 3 server\r\n"
                   "  clothing items, press " + snapKey + " again, or " + rescanKey + " to search without a snapshot.\r\n";
    }
    else for (int i : kSlotOrder) block(out, std::string(kSlotName[i]) + " (" + kComp[i] + ")", g_cur[i]);

    out += "\r\n  PROPS\r\n  -----\r\n";
    bool any = false;
    if (g_propsKnown) for (int a : kAnchorOrder) if (g_curProp[a].model || g_curProp[a].dwdIdx) { block(out, std::string(kAnchorName[a]) + " (p_" + kAnchor[a] + ")", g_curProp[a]); any = true; }
    if (!any)
        out += g_propsKnown ? "  None worn.\r\n"
                            : "  Not located yet. Props are located once you wear at least one server hat,\r\n"
                              "  glasses, earring, watch or bracelet.\r\n";

    out += tattoosSnapshotText();
    return out;
}
