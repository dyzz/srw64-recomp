#pragma once
// Pause (issue #35: a still battle animation to take a screenshot of). The runtime's VI
// thread keeps putting the last picture on the screen but sends the game no VI or audio
// interrupts, nor the host its VI callback (prepare_runtime_lifecycle.py adapt_events):
// the game, its music and the host's VI count stand still until the pause ends. The
// shared UI and the screenshot key go on working, as both ride the screen's presents.
//
// Toggled by the Pause action (P unless rebound) and the Tools menu (frontend.cpp), not
// over our own pages, which wait for the player anyway. Whatever needs the game to move
// on (the quick load, back to the title, the window closing) ends the pause first.
#include <atomic>

namespace srw64::game_pause {
inline std::atomic_bool paused{false};
inline bool on() { return paused.load(std::memory_order_relaxed); }
inline void set(bool value) { paused.store(value, std::memory_order_relaxed); }
}
