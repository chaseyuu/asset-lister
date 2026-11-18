#pragma once

#include <cstdint>
#include <string>

// Installs the registerRawStreamingFile hook. Must run inside DllMain, before the game's entry
// point (see texoverride docs/how-it-works.md). Returns false and leaves nothing behind on failure.
bool installStreamHook();

// One line with the running totals. Called from the background thread.
void streamHookHeartbeat();

// joaat of a streamed .ydr/.yft stem -> its streamed name, for W2 to resolve a model hash.
// Returns false if the hash is not a server-streamed model.
bool modelNameForHash(uint32_t hash, std::string* out);

uint32_t joaat(const char* s);
