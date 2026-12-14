#pragma once
// Recomp Achievements (docs/design/achievements.md): RecompLauncher's achievements, rules on
// RDRAM in a list the launcher hosts. The library (src/thirdparty/rl-achievements) talks only
// to the launcher that started the game, over a local pipe; without one, and without
// RL_ACH_TEST, every call returns at once. Not on the Switch.
#include <cstdint>

namespace srw64::achievements {
// on_init, once RDRAM is known.
void start(uint8_t* rdram);
// Game thread, every frame boundary (80085F30): the list's rules, the launcher's messages,
// and the reasons a run stops counting as Ranked (cheats, the debug interface).
void frame(uint8_t* ram);
// Every SRAM transfer (80090E5C), before the save store answers it: a save record or the
// map's suspend record read back in full is a save load.
void sram_transfer(unsigned direction, uint32_t cart, uint32_t length);
// The port's own event (rl_ach_event): the list maps the name to an achievement.
void event(const char* name);
// Unlocks from now on are Casual (a short reason: "cheats", "debug", "inherited").
void casual(const char* reason);
}
