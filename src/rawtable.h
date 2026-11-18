#pragma once

// FiveM's pgRawStreamer tables: one entry per loose file, with the path it is read from
// ("compcache:/<resource>/<collection>^<file>"). Read only.

#include <string>
#include <vector>

// Reads the tables and builds the in-memory indexes. Logs entry counts only.
void rawTableDump();

// Every file name in raw streamer `idx` (0 game, 1 ytd). False if the table cannot be reached.
bool rawTableNames(int idx, std::vector<std::string>* out);

// Server files that belong to a weapon or prop model `stem` ("w_pi_glock"): the stem itself and
// anything named stem + '_' / '+' / '.' (w_pi_glock_hi.ydr, w_pi_glock+hi.ytd, w_pi_glock.ytd,
// w_pi_glock_mag1.ydr). Comma separated, sorted; empty until the first table dump. Any thread.
std::string relatedFiles(const std::string& stem);

// The server's tattoo .ytd files, recognised by name. False while the list is empty. Any thread.
struct TattooFile { std::string file, resource; };
bool tattooFileList(std::vector<TattooFile>* out);
