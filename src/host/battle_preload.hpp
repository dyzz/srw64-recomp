// Reads a battle's HD place ahead: its ground models and its skies, on a thread of its own.
// Read at the first draw they held the picture still for a moment, a third of a second or
// more on a phone.
#pragma once
#include <cstdint>
namespace srw64::battle_preload {
inline constexpr uint32_t kRecordSize = 0x26;   // a battle background's (battle_preload.cpp)
// Both sides' records are filled (D_800F97E0): on the page before the battle, and where the
// title's demo, the song room and the viewer make theirs.
void sides_filled(const uint8_t* rdram);
// The same from the environment and terrain of each side, the attacker's first: the viewer's
// choice, before the title fades.
void coming(uint32_t environment, uint32_t terrain, uint32_t other_environment, uint32_t other_terrain);
// The game copies a background's record from the ROM: that place is about to show.
void record_read(uint32_t rom);
// Before the models and the skies go.
void shutdown();
}
