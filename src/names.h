#pragma once

#include <cstdint>
#include <string>

// Names of base-game (vanilla) assets, from FiveM's own exports in gta-streaming-five
// (streaming::GetStreamingNameForIndex, streaming::GetStreamingBaseNameForHash; the same calls
// FiveM uses for its streaming debug output). Only used when [Tracking] BaseGame = true.
// Results are cached. Empty when FiveM does not know the name or the export is missing.

// The file name the game registered for a global streaming index.
std::string streamingNameForIndex(uint32_t index);

// The name behind a model hash (joaat of the model name), e.g. a vanilla weapon model.
std::string baseNameForHash(uint32_t hash);
