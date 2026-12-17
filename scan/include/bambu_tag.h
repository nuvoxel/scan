#pragma once

#include <Arduino.h>
#include "filament_data.h"

// ============================================================
// MIFARE Classic filament tags
// Sector keys for tags whose keys derive from the UID (Bambu Lab,
// Creality, Snapmaker) come from
// the NuVoxel server, one tag at a time (ApiClient::fetchTagKeys). No master
// key is in this firmware. Raw sector data goes to the server for parsing.
// ============================================================
