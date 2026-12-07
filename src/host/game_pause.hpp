#pragma once
// Pause (issue #35: a still battle animation to take a screenshot of). The runtime's VI
// thread keeps putting the last picture on the screen but sends the game no VI or audio
// interrupts, nor the host its VI callback (prepare_runtime_lifecycle.py adapt_events):
// the game, its music and the host's VI count stand still until the pause ends. The
// shared UI and the screenshot key go on working, as both ride the screen's presents.
//
// Toggled by the Pause action (P unless rebound), the Tools menu and, in the battle
// animation, START alone (start_filter below; frontend.cpp), not
// over our own pages, which wait for the player anyway. Whatever needs the game to move
// on (the quick load, back to the title, the window closing) ends the pause first.
#include <atomic>
#include <cstdint>

namespace srw64::game_pause {
inline std::atomic_bool paused{false};
inline bool on() { return paused.load(std::memory_order_relaxed); }
inline void set(bool value) { paused.store(value, std::memory_order_relaxed); }

// START pauses too where the original never reads it (docs/gameplay/original-controls.md):
// the battle animation in a stage (mode 2) and the battle viewer's (mode 0x1C while it
// plays). Not the title's own demo, also 0x1C, which any key ends: players press START
// there to reach the title. Held with Z, L or R (or the host's L2 / R2) it is a combination
// (Z + START, the skips), left to the game.
constexpr uint32_t game_mode = 0x8015DA02;
constexpr uint16_t start_button = 0x1000, start_combination = 0x2000 | 0x0030;
// Game thread, each input read: whether START pauses now; and that START never reaches the
// game there, so the viewer's "any key ends it" does not take it either.
inline std::atomic_bool start_pauses{false};
inline uint16_t start_filter(unsigned mode, bool viewer_busy, uint16_t buttons) {
    const bool here = mode == 2 || (mode == 0x1C && viewer_busy);
    start_pauses.store(here, std::memory_order_relaxed);
    if (here && (buttons & start_button) && !(buttons & start_combination)) buttons &= uint16_t(~start_button);
    return buttons;
}
}
