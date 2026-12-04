// The release the build runs (PAL SCES-03364, USA SCUS-94666 or RUS SCES-03426). The runtime and the mods name
// game functions and data by their PAL addresses; GA() turns one into this build's address (identity in a PAL
// build). RAM offsets (without 0x80000000) are accepted too and come back as offsets.
#pragma once
#include <stdint.h>
#if defined(C12_USA) || defined(C12_RUS)
uint32_t region_addr(uint32_t pal);
#define GA(a) region_addr((uint32_t)(a))
#else
#define GA(a) ((uint32_t)(a))
#endif
#if defined(C12_USA)
#define C12_REGION_NAME "USA"
#define C12_NTSC 1
#define C12_RELEASE 1
#elif defined(C12_RUS)
#define C12_REGION_NAME "RUS"
#define C12_NTSC 0
#define C12_RELEASE 2
#else
#define C12_REGION_NAME "PAL"
#define C12_NTSC 0
#define C12_RELEASE 0
#endif

// The three releases, by C12_RELEASE: the executable on the disc, the program that plays it, its c12.ini key.
struct C12Release { const char* boot; const char* exe; const char* ini_key; const char* label; };
static const C12Release k_releases[3] = {
    {"SCES_033.64", "c12.exe", "cue", "Europe, SCES-03364"},
    {"SCUS_946.66", "c12_usa.exe", "cue_usa", "USA, SCUS-94666"},
    {"SCES_034.26", "c12_rus.exe", "cue_rus", "Russia, SCES-03426"},
};
