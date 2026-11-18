#pragma once

// The weapon in the LOCAL player's hand (README.md, "How it works"). Read only, local ped only.

// Finds the three values (getLocalPlayerPed, weapon manager offset, GetWeapon) and logs where
// they are. Background thread; scanning the whole module takes a moment.
void w2Locate();

// Subscribes the probe to OnMainGameFrame. Setup (DllMain) only; idle until w2Locate succeeds.
bool w2ConnectProbe();
