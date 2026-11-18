#pragma once

#include <string>

// Tattoos on the local ped, from the CReplayPedExtension table GET_PED_DECORATIONS reads
// (EntityExtraNatives.cpp), resolved to files through PedDecorationManager. Read only.

// Background thread: locates the structures once, then resolves new overlays to file names.
void tattoosBackground();

// Frame thread, with the local ped: reads the list, logs additions and removals.
void tattoosFrame(void* localPed, bool full);

// The TATTOOS section of a snapshot. Frame thread.
std::string tattoosSnapshotText();
