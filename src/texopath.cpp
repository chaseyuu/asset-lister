#include "texopath.h"
#include <cctype>
#include <cstring>

// The rules below mirror texoverride 0.8.29 src/streaming/gate.cpp. Keep them in step if
// texoverride changes what it accepts.

static std::string lower(const std::string& s)
{
    std::string r = s;
    for (auto& c : r) c = (char)tolower((unsigned char)c);
    return r;
}

static bool hasExt(const std::string& f, const char* ext)
{
    size_t n = strlen(ext);
    return f.size() >= n && f.compare(f.size() - n, n, ext) == 0;
}

static bool starts(const std::string& s, const char* pre) { return s.rfind(pre, 0) == 0; }

static bool isPedCollection(const std::string& c)
{
    return starts(c, "mp_m_freemode_01") || starts(c, "mp_f_freemode_01") || starts(c, "a_c_");
}

static bool isBlockedCollection(const std::string& c)
{
    static const char* kBlocked[] = {
        "cs_", "csb_", "ig_", "hc_", "player_", "p_michael", "p_franklin", "mp_headtargets",
        "mp_m_", "mp_f_", "mp_s_", "s_m_", "s_f_", "a_m_", "a_f_", "u_m_", "u_f_", "g_m_", "g_f_",
    };
    for (const char* b : kBlocked) if (starts(c, b)) return true;
    return false;
}

static bool isPedPartFile(const std::string& f)
{
    static const char* kComp[] = { "head", "berd", "hair", "uppr", "lowr", "hand",
                                   "feet", "teef", "accs", "task", "decl", "jbib" };
    static const char* kAnchor[] = { "head", "eyes", "ears", "mouth", "lhand", "rhand",
                                     "lwrist", "rwrist", "hip", "lfoot", "rfoot" };
    size_t at = std::string::npos;
    if (starts(f, "p_")) {
        for (const char* a : kAnchor) {
            std::string pre = std::string("p_") + a + "_";
            if (starts(f, pre.c_str())) { at = pre.size(); break; }
        }
    } else {
        for (const char* c : kComp) {
            std::string pre = std::string(c) + "_";
            if (starts(f, pre.c_str())) { at = pre.size(); break; }
        }
    }
    if (at == std::string::npos) return false;
    if (f.compare(at, 5, "diff_") == 0) at += 5;
    return f.size() >= at + 3 && isdigit((unsigned char)f[at]) &&
           isdigit((unsigned char)f[at + 1]) && isdigit((unsigned char)f[at + 2]);
}

static bool isVanillaAnimalYmt(const std::string& f)
{
    static const char* kVanilla[] = {
        "a_c_chop.ymt", "a_c_husky.ymt", "a_c_mtlion.ymt", "a_c_panther.ymt",
        "a_c_retriever.ymt", "a_c_rottweiler.ymt", "a_c_sharktiger.ymt", "a_c_shepherd.ymt",
    };
    for (const char* v : kVanilla) if (f == v) return true;
    return false;
}

std::string texoverridePath(const std::string& collection, const std::string& file, std::string* why)
{
    auto fail = [&](const char* w) { if (why) *why = w; return std::string(); };
    std::string c = lower(collection), f = lower(file);
    if (c == "-") c.clear();
    bool slotted = hasExt(f, ".ydd") || hasExt(f, ".ytd");

    if (!c.empty() && slotted) {
        if (isPedCollection(c) || (!isBlockedCollection(c) && isPedPartFile(f)))
            return "tex_overrides/" + collection + "/" + file;
        if (isBlockedCollection(c)) return fail("story or ambient ped collection");
        // not a ped part: texoverride treats the folder as just a folder and the file as loose
    }
    if (hasExt(f, ".ytd") || hasExt(f, ".ycd") || hasExt(f, ".ydr") || hasExt(f, ".yft"))
        return "tex_overrides/" + file;
    if (hasExt(f, ".ymt"))
        return isVanillaAnimalYmt(f) ? fail("vanilla animal .ymt") : "tex_overrides/" + file;
    if (hasExt(f, ".ydd"))
        return starts(f, "a_c_") ? "tex_overrides/" + file : fail(".ydd outside a ped collection");
    size_t dot = f.find_last_of('.');
    if (why) *why = "file type " + (dot == std::string::npos ? std::string("(none)") : f.substr(dot)) + " is not loaded";
    return std::string();
}
