#pragma once

#include <string>

// Output files under plugins\assetlister\, one set per session (stamp DD.MM-HH.MM).

// Creates the folders and fixes the session stamp. Call once, before anything else here.
void outInit();

const std::string& outStamp();

std::string outPath(const char* folder, const char* suffix);

// Appends text (already formatted, CRLF line ends) to a file, creating it on first use.
void outAppend(const std::string& path, const std::string& text);

// Replaces a whole file at once (written to .tmp, then moved), so a reader never sees half of it.
void outReplace(const std::string& path, const std::string& content);

void flow(const char* tag, const char* fmt, ...);

std::string clockTime();
std::string clockDate();
