#pragma once

#include <string>

// Where texoverride (https://github.com/blancodagoat/texoverride) expects a replacement file,
// by the same rules its src/streaming/gate.cpp applies (isAllowedKey, slotKeyFor):
//
//   .ydd / .ytd of a ped collection   tex_overrides/<collection>/<file>
//       the collection must be mp_m_freemode_01* / mp_f_freemode_01* / a_c_*, or a collection
//       that is not a story or ambient ped (cs_, ig_, mp_m_ ...) whose file is named like a ped
//       part (lowr_089_u.ydd, p_head_005.ydd, lowr_diff_089_e_uni.ytd)
//   .ytd .ycd .ydr .yft                tex_overrides/<file>, straight in
//   .ymt                               straight in, except the eight vanilla animal .ymt files
//   .ydd without a collection          straight in, animal models (a_c_*) only
//
// Everything else (.ymap, .ytyp, .ybn, .gfx...) is never loaded by texoverride.
//
// Returns the path, or an empty string and the reason in *why.
std::string texoverridePath(const std::string& collection, const std::string& file, std::string* why = nullptr);
