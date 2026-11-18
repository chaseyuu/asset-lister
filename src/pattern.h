#pragma once

#include <windows.h>
#include <cstdint>
#include <cstddef>

// Pattern scan over the game module's executable sections; -1 in pat = wildcard byte.
// Returns the first match; *count gets the total (anything but 1 cannot be trusted).
uint8_t* scanModule(const short* pat, size_t len, int* count = nullptr);

// Target of a rel32 call/jmp: p points at the opcode, the displacement follows it.
uint8_t* callTarget(uint8_t* p);

// True if p lies inside an executable section of the game module.
bool inGameCode(const void* p);

// Offset of an address inside the game module, for logs that stay comparable across launches.
uintptr_t rva(const void* p);

int runningGameBuild();
