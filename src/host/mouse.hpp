#pragma once
// The PC mouse on the original's screens (docs/design/mouse-controls.md). Our own pages
// take the mouse in the shared UI (frontend.cpp); what it leaves on the game picture comes
// here. The window thread turns the events into the pointer's place on the picture and a
// short queue of clicks and wheel steps; the game thread decides by the scene what each
// means and presses the N64 buttons for it, or on the tactical map puts the cursor on the
// square under the pointer and scrolls the map at the picture's edge, as the original
// does when it places the cursor itself. The game's own logic stays as it is.
#include "json/json.hpp"
#include "recomp.h"
#include <cstdint>
#include <filesystem>

union SDL_Event;
struct SDL_Window;

namespace srw64::mouse {
// Off in the settings (settings::mouse_controls), the original's screens ignore the mouse;
// our pages take it as always.

// Events go to `output`/mouse-events.jsonl when it is set.
void configure(const std::filesystem::path& output);

// Window thread. A mouse event the shared UI left: true when it was the mouse's (taken).
// The mouse SDL makes from a finger (SDL_TOUCH_MOUSEID) is never the mouse's.
bool event(const SDL_Event& event, SDL_Window* window);
// The shared UI took a mouse event (the pointer is over one of our controls or pages):
// the map does not follow the pointer there.
void ui_took(const SDL_Event& event, SDL_Window* window);
// A key or a controller button: the pointer leaves the map cursor alone until it moves again.
void other_input();
// Window thread, each event loop: whether the pointer should be hidden now, still for 3
// seconds over the original's screens (graphics.cpp shows and hides it in one place).
bool pointer_idle();
// Window thread, each event loop: the pointer over the original's screens is a blue cut gem
// (after Super Robot Wars Y), the system arrow over our pages, the menu bar and outside.
void update_pointer(SDL_Window* window);

// Game thread, the dialogue reader's input: the left button held 0.4 s since a press that
// turned a page is fast-forward, as R2 is (native_dialogue.cpp), until it is let go.
bool fast_forward();

// Game thread, each controller read (host.cpp get_input, port 0): the N64 buttons the
// mouse holds now. One click or wheel step at a time; each press lasts two reads and is
// let go for one, so the game sees one press whatever its frame rate.
uint16_t buttons(uint8_t* ram);
// Game thread, the tactical map's per-frame dispatch (801DFBD0) before the original: the
// cursor follows the pointer, the picture's edge scrolls the map, a click on a square puts
// the cursor there before its A, a middle or right drag moves the map by hand.
void map_step(uint8_t* ram, recomp_context* ctx);

// Window thread: Esc on the game picture (a key's press, not its repeats; the debug
// interface's too). Our pages take Esc before it gets here.
void escape();
// Game thread, each controller read whatever the mouse setting: Esc is the cancel button
// (2026-12-08 the user): where the screen has something to cancel (a menu, a list, a page,
// the move or target choice, the battle animation, the dialogue history) it is a B press;
// where it has nothing (the map at rest, the dialogue being read, a story choice) it does
// nothing, as the right button (2026-12-09 the user); only the title asks whether to quit.
uint16_t escape_buttons(uint8_t* ram);

// Game thread, each battle animation frame (battle_animation_probe.hpp): a right click or Esc
// on the animation in the last half second, taken once. The animation's end reads the held
// keys (X, B, R2), which the mouse's B and Esc's never reach (2026-12-18 Windows: a right
// click left the battle playing on).
bool take_battle_abort();

// For the debug interface: the pointer, the queue, the last action.
nlohmann::json state();
}
