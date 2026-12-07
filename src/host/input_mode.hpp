#pragma once
#include <atomic>
#include <cstdint>

namespace srw64::input {
// The last input came from a controller, so on-screen hints name its buttons
// (the "_pad" UI labels). The shared UI sets it; the dialogue reader copies it
// into each frame snapshot so a hint never changes inside a drawn frame.
inline std::atomic_bool pad_hints{false};
// Which controller's icons the hints draw (text::PadFamily in text/button_prompts.hpp:
// 0 Xbox, 1 Steam Deck, 2 PlayStation, 3 Nintendo), set when a controller connects.
inline std::atomic<uint8_t> pad_family{0};

// Controller bits above the N64 mask in srw64_pad_state(). The game never sees
// them: srw64_keyboard_input keeps 16 button bits and the four stick bits.
inline constexpr uint32_t pad_view = 1u << 20;  // View / Back: the settings window
// The triggers are the host's (docs/design/steam-deck-controls.md). In dialogue, L2 turns
// automatic reading on / off, R2 held fast-forwards and R2 + Menu skips the segment; on the
// idle tactical map they put the cursor on the previous / next enemy (enemy_cycle.cpp).
inline constexpr uint32_t pad_l2 = 1u << 21;
inline constexpr uint32_t pad_r2 = 1u << 22;
// More host buttons (input_bindings.hpp; on the Deck Y, L3 and R3 by default): the battle
// animation on / off on the pre-battle screens, the next reading language, Original / HD.
inline constexpr uint32_t pad_animation = 1u << 23;
inline constexpr uint32_t pad_language = 1u << 24;
inline constexpr uint32_t pad_images = 1u << 25;
// 2x speed on / off (game_speed.hpp; Tab, the Deck's R4 back button).
inline constexpr uint32_t pad_speed = 1u << 26;
// Back to the map's suspend save, asked first (quick_load.hpp; F9). Bit 27 is the rewind
// branch's.
inline constexpr uint32_t pad_quick_load = 1u << 28;
// Back to the title screen, asked first (quick_load.hpp; F10): the original's Z + START.
inline constexpr uint32_t pad_title_return = 1u << 29;
// A screenshot to screenshots/ in the user folder (graphics.cpp; F12 and Print Screen).
inline constexpr uint32_t pad_screenshot = 1u << 30;
// The game paused and going on again (game_pause.hpp; P).
inline constexpr uint32_t pad_pause = 1u << 31;
}
