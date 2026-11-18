#pragma once

#include <windows.h>

extern char g_dir[MAX_PATH];       // plugins\assetlister\ (trailing backslash)
extern char g_logPath[MAX_PATH];

// Rotates the previous log to .old and opens the new one. Call once, before any logLine.
void logInit();
void logLine(const char* tag, const char* fmt, ...);

// Strips everything up to and including the Windows user profile from a path, so a log can be
// pasted publicly. The game hands the hook absolute cache paths under %LOCALAPPDATA%.
const char* scrubPath(const char* path, char* out, size_t outSize);

#define LOG(tag, fmt, ...) logLine(tag, fmt, ##__VA_ARGS__)
