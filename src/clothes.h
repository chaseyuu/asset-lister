#pragma once

#include <string>

// Clothing and props of the local ped. Read only.

// Background thread: builds the file maps and finds the layout. Until it is found it searches
// every 10 seconds, then once a minute.
bool clothesBackgroundStep();

// True once the outfit location is known. Any thread.
bool clothesLocated();

// True once the worn outfit has been read at least once. Frame thread.
bool clothesReady();

// True when a rescan was asked for.
bool clothesWantsStep();

// Asks the background thread to search for the outfit (and props) again. Frame thread.
void clothesRequestRescan();

// Main game thread (OnMainGameFrame), with the local ped. Writes changes to the session log.
void clothesFrame(void* localPed);

// The CLOTHING and PROPS sections of a snapshot, as they are right now. Frame thread.
std::string clothesSnapshotText();
