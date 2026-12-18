#include "mouse.hpp"
#include "game_frame.hpp"
#include "guest_memory.hpp"
#include "move_jump.hpp"
#include "native_dialogue.hpp"
#include "native_intro.hpp"
#include "presentation_settings.hpp"
#include "run_files.hpp"
#include "touch_scene.hpp"
#include "wide_map.hpp"
#ifdef SRW64_NATIVE_DIALOGUE
#include "ui/frontend.hpp"
#endif
#include "funcs.h"
#include <SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <SDL_syswm.h>
#include <windows.h>
#endif

uint64_t srw64_current_vi();

namespace srw64::mouse {
namespace {
using json = nlohmann::json;
using namespace guest;

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// N64 buttons.
constexpr uint16_t kA = 0x8000, kB = 0x4000, kStart = 0x1000, kUp = 0x0800, kDown = 0x0400,
                   kLeft = 0x0200, kRight = 0x0100, kL = 0x0020, kR = 0x0010;
// The game (docs/gameplay/original-controls.md, docs/native/move-jump.md, the tactical UI states).
constexpr uint32_t kMode = 0x8015DA02;
constexpr uint32_t kState = 0x80172EB0, kSub = 0x80172EB2;
constexpr uint32_t kFollowOther = 0x80172F00, kFollowed = 0x80172F02;   // 801FFADC follows that object, not the cursor
constexpr uint32_t kCursorX = 0x80102308, kCursorY = 0x8010230C;      // cursor object 0x35, f32 map pixels
constexpr uint32_t kTargetX = 0x80172EB4, kTargetY = 0x80172EB8;
constexpr uint32_t kVelocityX = 0x8010232C, kVelocityY = 0x80102330;
constexpr uint32_t kScrollX = 0x8010F5D4, kScrollY = 0x8010F5D8;      // screen = map + scroll
constexpr uint32_t kMapWidth = 0x80172EC4, kMapHeight = 0x80172EC8;   // pixels, the 32-pixel border on each side included
constexpr uint32_t kChoiceOwner = 0x8015F950 + 0x948;                 // the script VM 3D44 runs on (debug_server.cpp)
constexpr uint32_t kChoiceHandler = 0x8009FA94;
constexpr unsigned kCursorSound = 0xB9;
// 801FFADC keeps the cursor's square inside [32, 272] x [32, 192] of the screen (272 widened
// with the view): the inner area. A square outside it moves the camera at once.
constexpr int kInnerLeft = 32, kInnerTop = 32, kInnerRight = 272, kInnerBottom = 192;
constexpr int kEdge = 32;                 // the band at the picture's edge that scrolls the map
constexpr int64_t kEdgeDwellMs = 150;     // in the band this long before it scrolls
constexpr int64_t kStaleMs = 500;         // a click the game had no time for in this long is dropped
constexpr int64_t kFocusMs = 100;         // the click that brings the window to the front is not the game's
constexpr float kLeadTravel = 6;          // points the mouse moves before it leads the map cursor again
constexpr float kDragTravel = 8;          // points a held right button moves before it is a drag, not a click

std::ofstream log;
void record(json row) {
    if (!log.is_open()) return;
    row["schema"] = "srw64.mouse-event.v1";
    row["vi"] = srw64_current_vi();
    log << row.dump() << '\n';
    log.flush();
}

// ---- Window thread -------------------------------------------------------------------
// The pointer on the picture, in original pixels: 240 high, as wide as the picture (the
// original 320 centred in it), as the host's layers place themselves (game_frame.hpp).
std::atomic<float> pointer_x{-1e6f}, pointer_y{-1e6f};
std::atomic_bool inside{false};    // in the window
std::atomic_bool covered{false};   // over one of our controls
// Just past the window's edge with the window in front (update_pointer): the edge scroll goes
// on there, at the window's edge (2026-12-18 user: the edge scroll felt dull; a pointer flung
// to the edge leaves a window that does not fill the screen, or reaches the title bar).
std::atomic_bool beyond{false};
std::atomic<float> beyond_x{0}, beyond_y{0};
constexpr int kBeyond = 240;       // how far past the edge, in window points
std::atomic_bool leading{false};   // moved since the last key or controller button
std::atomic<uint32_t> moves{0};    // each move while leading
float travel = 0;
int64_t focused_at = INT64_MIN / 2;
bool right_held = false, right_dragged = false;
float right_from_x = 0, right_from_y = 0;
float wheel_rest = 0, wheel_rest_x = 0;
int64_t wheel_at = INT64_MIN / 2;
uint8_t swallowed = 0;             // buttons whose press came with the focus: their release too
int64_t motion_at = 0;             // the last move, for hiding a still pointer
// A middle or right drag moves the map by hand (§5.3): from where its button went down.
std::atomic_bool dragging{false};
std::atomic<uint32_t> drag_id{0};
std::atomic<float> drag_from_x{0}, drag_from_y{0};
uint8_t drag_button = 0;
float right_from_px = 0, right_from_py = 0;
// The left button held, for fast-forward in dialogue (§7).
std::atomic_bool left_held{false};
std::atomic<int64_t> left_down_at{0};
std::atomic<uint32_t> left_presses{0};
// The pointer put on a place of the picture by the game thread (the turn menu a click
// opened lands it on ターン終了, §4); the window thread moves the system's pointer there.
std::atomic_bool warp_due{false};
std::atomic<float> warp_x{0}, warp_y{0};

enum class Kind : uint8_t { left, right, wheel_up, wheel_down, back, forward };
const char* name(Kind kind) {
    static constexpr const char* names[] = {"left", "right", "wheel_up", "wheel_down", "back", "forward"};
    return names[size_t(kind)];
}
struct Action { Kind kind; float x, y; int64_t at; uint32_t press; };
std::mutex mutex;                  // the queue and the snapshot
std::deque<Action> queue;
json last_action = nullptr;

bool to_picture(SDL_Window* window, float wx, float wy, float& px, float& py) {
    int w = 0, h = 0;
    if (!window) return false;
    SDL_GetWindowSize(window, &w, &h);
    if (w <= 0 || h <= 0) return false;
    const float u = frame::scale(float(w), float(h)), picture = frame::width(float(w), float(h));
    px = (wx - (float(w) - frame::kWidth * u) / 2) / u + (picture - frame::kWidth) / 2;
    py = (wy - (float(h) - frame::kHeight * u) / 2) / u;
    return true;
}
void place_pointer(SDL_Window* window, float wx, float wy) {
    float px, py;
    if (!to_picture(window, wx, wy, px, py)) return;
    pointer_x = px;
    pointer_y = py;
    inside = true;
    covered = false;
}
void push(Kind kind) {
    std::lock_guard lock(mutex);
    // A wheel spun hard (a trackpad's flick) turns two steps at most ahead of the game.
    if (kind == Kind::wheel_up || kind == Kind::wheel_down) {
        const auto wheels = std::count_if(queue.begin(), queue.end(), [](const Action& a) { return a.kind == Kind::wheel_up || a.kind == Kind::wheel_down; });
        if (wheels >= 2) return;
    }
    if (queue.size() >= 8) queue.pop_front();
    queue.push_back({kind, pointer_x.load(), pointer_y.load(), now_ms(), left_presses.load()});
}
void start_drag(uint8_t button, float px, float py) {
    if (dragging) return;
    drag_button = button;
    drag_from_x = px;
    drag_from_y = py;
    ++drag_id;
    dragging = true;
    SDL_CaptureMouse(SDL_TRUE);   // the drag goes on outside the window
}
void end_drag() {
    if (!dragging) return;
    dragging = false;
    drag_button = 0;
    SDL_CaptureMouse(SDL_FALSE);
}
bool finger(const SDL_Event& e) {
    switch (e.type) {
    case SDL_MOUSEMOTION: return e.motion.which == SDL_TOUCH_MOUSEID;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: return e.button.which == SDL_TOUCH_MOUSEID;
    case SDL_MOUSEWHEEL: return e.wheel.which == SDL_TOUCH_MOUSEID;
    default: return false;
    }
}
uint8_t button_bit(uint8_t button) { return button < 8 ? uint8_t(1u << button) : 0; }

// ---- Game thread ---------------------------------------------------------------------
uint64_t polls = 0;                // controller reads
// Up to three presses one after another (a wheel step across a grid may take two), each
// held for two reads and let go for one.
struct Press { uint16_t masks[3] = {}; int count = 0; uint64_t from = 0; } press;
struct Keys { uint16_t masks[3] = {}; int count = 0; };
Keys keys(uint16_t mask) { return mask ? Keys{{mask}, 1} : Keys{}; }
uint64_t free_from = 0;            // the next press may begin at this read
uint32_t fast_press = UINT32_MAX;  // the left press that turned a page: held, it fast-forwards
int64_t drag_scroll_x = 0, drag_scroll_y = 0;
uint32_t drag_seen = 0;
// Map work for the dispatch (map_step): a click's square, a wheel step round the move range.
struct MapClick { bool due = false; float x = 0, y = 0; int64_t at = 0; bool right = false; } map_click;
int map_ring = 0;
uint32_t followed = 0;             // `moves` when the cursor last followed
int64_t edge_since = 0;
uint64_t last_sound = 0;
std::atomic<int64_t> battle_abort_at{0};   // a right click or Esc on the battle animation (take_battle_abort)
int64_t click_menu_armed = 0;      // a click on the map pressed A: the menu it opens gets the pointer on its first row

void start_press(const Keys& k, uint64_t from) {
    press = {{k.masks[0], k.masks[1], k.masks[2]}, k.count, from};
    free_from = from + 3 * uint64_t(k.count);
}
void start_press(uint16_t mask, uint64_t from) { start_press(keys(mask), from); }
uint16_t pressed_now() {
    if (!press.count || polls < press.from) return 0;
    const uint64_t step = polls - press.from;
    return step / 3 < uint64_t(press.count) && step % 3 < 2 ? press.masks[step / 3] : 0;
}

enum class Scene : uint8_t { battle, title, ring, prologue, choice, dialogue, map_idle, map_wait, map_look, map_move, map_target, panel, menu, weapons, spirit_grid, grid, pages, ability, other };
const char* name(Scene scene) {
    static constexpr const char* names[] = {"battle", "title", "ring", "prologue", "choice", "dialogue", "map_idle", "map_wait", "map_look", "map_move", "map_target", "panel",
                                            "menu", "weapons", "spirit_grid", "grid", "pages", "ability", "other"};
    return names[size_t(scene)];
}
// The original's upright menus on the map (mouse-controls.md §8): the highlight index and
// the item count, the window's render object and the bar's. 801CA6C0(window, bar, 0, row)
// puts the bar at the window's y + 8 + row * 16. The objects are 0xC4 bytes from
// 0x800FFA74, x at +0, y at +4, and a bar's width and height at +0xC and +0x10 (f32); they
// are on the centred 320 like every window (deck-16x10.md).
struct MenuGeometry { uint32_t index, count; unsigned window, bar; };
constexpr uint32_t kObjects = 0x800FFA74, kObjectSize = 0xC4;
// The yes/no questions (801C2600 turns the answer 0x802271DB on up or down; はい 0 is the
// upper): no count, and the bar 0x28 stands at 0x8022720C + answer * 16. Every state whose
// function calls it: the sortie's two (2 / 2, 4), 0xE, 0xF, end the turn (0x16 / 1) and the
// turn menu's others (0x16 / 6 to 8). Until 2026-12-15 a click there was a bare A: on いいえ
// it answered はい, and the turn ended.
constexpr uint32_t kAnswer = 0x802271DB, kAnswerTop = 0x8022720C;
constexpr unsigned kAnswerBar = 0x28;
bool question(unsigned state, unsigned sub) {
    return (state == 2 && (sub == 2 || sub == 4)) || ((state == 0xE || state == 0xF) && sub == 0) ||
           (state == 0x16 && (sub == 1 || (sub >= 6 && sub <= 8)));
}
bool menu_geometry(unsigned state, unsigned sub, MenuGeometry& g) {
    if (question(state, sub)) {
        g = {kAnswer, 0, 0, kAnswerBar};
        return true;
    }
    if (state == 8 || state == 0x3A || (state == 0x16 && sub == 0) || (state == 0xD && sub == 0) || (state == 0xC && sub == 7)) {
        g = {0x80172ED6, 0x80172ED4, 0x2E, 0x27};   // unit menus, the empty square's, the moved unit's
        return true;
    }
    if (state == 0x19 && sub == 0) {
        g = {0x80227A83, 0x80227A80, 0x2F, 0x28};   // spirit: which pilot
        return true;
    }
    return false;
}
// The weapon list (0x17 / 0, 801F9238): the row at 0x802271DB of 0x802271DC rows, each
// drawn at y = row * 16 + 0x2D.
constexpr uint32_t kWeaponRow = 0x802271DB, kWeaponRows = 0x802271DC;
// The spirit commands' six cells (801D6784, 0x19 / 1): the cell 0x80227A81, and for each of
// up, down, left, right a table of the cell each cell goes to (0x80217D08, six bytes each;
// two rows of three, both directions across the rows the same, left and right round a row).
constexpr uint32_t kSpiritCell = 0x80227A81, kSpiritMoves = 0x80217D08;
// The grid lists (801EDBE0: the sortie choice, the empty-square menu's lists): the block
// 0x8015DA08 with the column at +3 (0 to the last column at +4) and the row at +7 (of +6);
// left and right go round a row, up and down round the rows.
constexpr uint32_t kGrid = 0x8015DA08;
// The counter list (0x16 / 3, 反撃命令) keeps the same block with one row more: the line
// that changes every unit's order at once, above the units.
bool grid_state(unsigned state, unsigned sub) {
    return (state == 2 && sub == 1) || (state == 0x10 && sub == 3) || (state == 0x16 && (sub == 2 || sub == 3)) || (state == 0x37 && sub == 0);
}
int grid_rows(const uint8_t* ram, unsigned state, unsigned sub) {
    return int(read(ram, kGrid + 6, 1)) + (state == 0x16 && sub == 3 ? 1 : 0);
}
bool grid_sane(const uint8_t* ram, unsigned state, unsigned sub) {
    const unsigned last = read(ram, kGrid + 4, 1);
    const int rows = grid_rows(ram, state, sub);
    return last < 16 && rows >= 1 && rows <= 33 && read(ram, kGrid + 3, 1) <= last && int(read(ram, kGrid + 7, 1)) < rows;
}
// 部隊表 (0x16 / 2) and 反撃命令 (0x16 / 3) show one column of a page: the grid's column is
// the page (←→, "1/ 3" in the corner), ↑↓ the row; L and R change what the list shows and
// sorts by, the two boxes in the header (2026-12-08 live: R the 表示 box, L the 順 box).
bool paged_grid(const uint8_t* ram) {
    return read(ram, kState, 1) == 0x16 && (read(ram, kSub, 1) == 2 || read(ram, kSub, 1) == 3);
}
// The header boxes as drawn, in the centred 320 (2026-12-08 screenshots): 部隊表 has 表示 on
// the top row's right and the sort below it (with its value box); 反撃命令 both on the top row.
uint16_t header_key(const uint8_t* ram, float x, float y) {
    const bool counter = read(ram, kSub, 1) == 3;
    if (y >= 20 && y < 44) {
        if (counter) return x >= 157 && x < 236 ? kR : x >= 236 && x < 300 ? kL : 0;
        return x >= 189 && x < 300 ? kR : 0;
    }
    if (!counter && y >= 44 && y < 68 && x >= 140 && x < 300) return kL;
    return 0;
}
// The original's pages of information (the windows, the ability pages): L and R turn them.
// Main state 5 runs in every faction's phase: 801C988C gives it to the player's idle map
// (801C8B04) only while this byte is 1, and to the AI's driver (801C978C) otherwise.
constexpr uint32_t kPhase = 0x8010F5E8;
bool player_phase(const uint8_t* ram) { return read(ram, kPhase, 1) == 1; }
// The states that pick a unit or a square with the map's own free cursor (801C66E8), read
// from each state's function (mouse-controls.md §8): an attack's target (0x17 / 1), where a
// MAP weapon is aimed (0x17 / 2 to 5, 7, 9), and whom a spirit, a repair or a resupply is for.
// Some keep their state while the effect plays and count its steps in kPickStep, 0 while
// picking.
constexpr uint32_t kPickStep = 0x8022722C;
bool map_pick(const uint8_t* ram, unsigned state, unsigned sub) {
    switch (state) {
    case 0x17: return (sub >= 1 && sub <= 5) || sub == 7 || sub == 9;
    case 0x1B: case 0x2E: case 0x2F: case 0x34: case 0x3B: return read(ram, kPickStep, 4) == 0;
    case 0x22: case 0x30: case 0x3C: return true;
    case 0x29: return sub == 0 || sub == 5;
    case 0x36: return sub == 0;
    default: return false;
    }
}
// The keys that walk the spirit cells from one to the next, by the original's own tables.
constexpr uint16_t kSpiritDirs[4] = {kUp, kDown, kLeft, kRight};
void spirit_moves(const uint8_t* ram, int next[4][6]) {
    for (int d = 0; d < 4; ++d)
        for (int c = 0; c < 6; ++c) next[d][c] = std::min(5, int(read(ram, kSpiritMoves + uint32_t(d * 6 + c), 1)));
}
Keys spirit_walk(const uint8_t* ram, bool forward) {
    const int at = int(read(ram, kSpiritCell, 1));
    if (at > 5) return {};
    const int to = (at + (forward ? 1 : 5)) % 6;
    const auto& dirs = kSpiritDirs;
    int next[4][6];
    spirit_moves(ram, next);
    for (int d = 0; d < 4; ++d)
        if (next[d][at] == to) return keys(dirs[d]);
    for (int d = 0; d < 4; ++d)
        for (int e = 0; e < 4; ++e)
            if (next[e][next[d][at]] == to) return {{dirs[d], dirs[e]}, 2};
    return {};
}
// The keys that walk a grid list cell by cell, a row after the other.
Keys grid_walk(const uint8_t* ram, bool forward) {
    const unsigned column = read(ram, kGrid + 3, 1), last = read(ram, kGrid + 4, 1);
    if (forward) return column < last ? keys(kRight) : Keys{{kRight, kDown}, 2};
    return column > 0 ? keys(kLeft) : Keys{{kLeft, kUp}, 2};
}
bool choice_open(const uint8_t* ram) {
    return read(ram, kChoiceOwner + 0x30, 4) == kChoiceHandler && read(ram, kChoiceOwner + 0x26, 2) == 1;
}
// 能力 from the acted unit's menu keeps 0xD / 0 but frees the menu window's object and
// draws its own list in the bar object, 21 high: 機体能力, パイロット能力, 武器性能, the row in
// the menu's own index 0x80172ED6, ↑↓ round the three rows (2026-12-08 live: bars at y 16,
// 41, 65).
constexpr int kAbilityRows = 3;
constexpr float kAbilityPitch = 24.5f;
bool ability_list(const uint8_t* ram) {
    const uint32_t window = kObjects + 0x2E * kObjectSize, bar = kObjects + 0x27 * kObjectSize;
    return read(ram, bar + 0x10, 4) == 0x41A80000 /* 21.0f */ && read(ram, window, 4) == 0 && read(ram, window + 4, 4) == 0 &&
           read(ram, 0x80172ED6, 1) < kAbilityRows;
}
// An event's script runs and the map is its, not the player's. The sortie choice is opened by
// the script (3D3D) and stands inside it: main state 2, and the two windows its look at the
// map opens (9, 0xB), are the player's all the same.
bool scripted(const uint8_t* ram, unsigned mode, unsigned state) {
    return state != 2 && state != 9 && state != 0xB && touch_scene::story(mode, read(ram, touch_scene::script_status_address, 2));
}
// The sortie's look at the map (801C7FA0): the map's free cursor, A back to the choice and B
// the unit or the terrain under the cursor.
// A MAP weapon fired one way out of four (0x17 / 2, 3) takes its direction from where the
// cursor lies of the unit (801C99E4), worked out in main state 7 (801C9B08), where the
// original's own cursor passes its steps; the state after it is the one saved at + 1 and + 3.
constexpr unsigned kTurning = 7;
bool map_turn(unsigned state, unsigned sub) { return state == 0x17 && (sub == 2 || sub == 3); }
void turn(uint8_t* ram, unsigned state, unsigned sub) {
    write8(ram, kState + 1, uint8_t(state));
    write8(ram, kSub + 1, uint8_t(sub));
    write8(ram, kState, uint8_t(kTurning));
}
bool map_look(unsigned state, unsigned sub) { return state == 2 && sub == 3; }
bool tactical(unsigned mode) { return mode == 3 || mode == 0x11 || mode == 0x16 || mode == 0x22; }
// The scene as touch_scene.hpp tells it (mouse-controls.md §3), with the tactical states
// the map cursor takes apart.
Scene classify(const uint8_t* ram, bool& history) {
    const unsigned mode = read(ram, kMode, 1), state = read(ram, kState, 1), sub = read(ram, kSub, 1);
    const int major = intro::title_major();
    const bool reading = dialogue::reading();
    history = dialogue::reading_controls().history_open;
    if (choice_open(ram)) return Scene::choice;
    if (major == 13 && !reading) return Scene::prologue;
    switch (mode) {
    case 2: case 0x1A: case 0x1C: return Scene::battle;
    case 1: case 7: case 0x1D: case 0x1E:
        if (major == 3) return Scene::ring;
        return reading || history ? Scene::dialogue : Scene::title;
    case 0x20: return Scene::other;
    default: break;
    }
    if (reading || history) return Scene::dialogue;
    if (tactical(mode) && !scripted(ram, mode, state)) {
        if (map_look(state, sub)) return Scene::map_look;
        if ((state == 5 || state == 6) && !player_phase(ram)) return Scene::map_wait;
        if (state == 5 || state == 6) return Scene::map_idle;
        if (state == 9 || state == 0xB) return Scene::panel;   // B's terrain panel and unit window
        if (state == 0xC && sub == 0) return Scene::map_move;
        if (map_pick(ram, state, sub) || state == kTurning) return Scene::map_target;
        if (state == 0xD && sub == 0 && ability_list(ram)) return Scene::ability;
        MenuGeometry menu;
        if (menu_geometry(state, sub, menu)) return Scene::menu;
        // The weapon list, and 武器性能 on the ability page (0xD / 3: the same row 0x802271DB and
        // rows, A does nothing there).
        if ((state == 0x17 && sub == 0) || (state == 0xD && sub == 3)) return Scene::weapons;
        if (state == 0x19 && sub == 1) return Scene::spirit_grid;
        if (grid_state(state, sub) && grid_sane(ram, state, sub)) return Scene::grid;
        if (state == 0xD && (sub == 1 || sub == 2)) return Scene::pages;
    }
    return Scene::other;
}
// What one click or wheel step does in the scene: a button pressed from the next read, or
// map work for the dispatch.
uint16_t act_one(const Action& action, Scene scene, bool history) {
    const bool up = action.kind == Kind::wheel_up, down = action.kind == Kind::wheel_down;
    const bool map = scene == Scene::map_idle || scene == Scene::map_move || scene == Scene::map_target;
    if (scene == Scene::map_wait) return 0;   // another side's phase: nothing to press
    if (action.kind == Kind::back) return scene == Scene::battle || scene == Scene::title ? 0 : kL;
    if (action.kind == Kind::forward) return scene == Scene::battle || scene == Scene::title || scene == Scene::dialogue ? 0 : kR;
    // On the map and in the upright menus the click is the dispatch's (map_step): a square, or
    // a row taken there.
    if ((map || scene == Scene::menu) && action.kind == Kind::left) {
        map_click = {true, action.x, action.y, action.at};
        return 0;
    }
    if ((scene == Scene::map_idle && action.kind == Kind::right) || (scene == Scene::map_look && action.kind == Kind::left)) {
        map_click = {true, action.x, action.y, action.at, true};
        return 0;
    }
    switch (scene) {
    case Scene::battle:   // left does nothing here (mouse-controls.md §4); right aborts the animation
        if (action.kind == Kind::right) battle_abort_at = now_ms();
        return action.kind == Kind::right ? kB : 0;
    case Scene::title:
        return action.kind == Kind::left ? kStart : 0;
    case Scene::ring:
        return action.kind == Kind::left ? kStart : up ? kLeft : down ? kRight : 0;
    case Scene::prologue:
        return action.kind == Kind::left ? kA : 0;
    case Scene::choice:
        return action.kind == Kind::left ? kA : up ? kUp : down ? kDown : 0;
    case Scene::dialogue:
        // L opens the history, by the wheel either way (2026-12-18 user: down as well as up); in
        // it A, B or START close it and up / down scroll a line.
        if (action.kind == Kind::left) return kA;
        if (action.kind == Kind::right) return history ? kB : 0;
        return history ? (up ? kUp : kDown) : (up || down ? kL : 0);
    case Scene::map_idle:
        // The original's own L / R: the previous / next unit not yet moved. The map at rest
        // has nothing to cancel: right on a unit opens its window, the original's B, and on
        // an empty square does nothing (map_step; 2026-12-15 the user).
        return up ? kL : down ? kR : 0;
    case Scene::map_look:   // left on a unit its window, as right on the map at rest; A goes back
        return action.kind == Kind::right ? kA : 0;
    case Scene::panel:   // any key closes it, L and R turn between the unit and its terrain
        return action.kind == Kind::left ? kA : action.kind == Kind::right ? kB : up ? kL : kR;
    case Scene::map_target:
        return action.kind == Kind::right ? kB : up ? kL : down ? kR : 0;
    case Scene::map_move:
        if (up || down) map_ring = down ? 1 : -1;
        return action.kind == Kind::right ? kB : 0;
    case Scene::menu: case Scene::weapons: case Scene::spirit_grid: case Scene::grid: case Scene::pages: case Scene::ability: case Scene::other:
        return action.kind == Kind::left ? kA : action.kind == Kind::right ? kB : up ? kUp : down ? kDown : 0;
    }
    return 0;
}
// The screens that turn with L and R (2026-12-08 the user: clickable too; no arrows drawn,
// the click is enough): the pages (another unit, or the acted unit's 機体 / パイロット / 武器
// pages), 武器性能's pages, the spirit cells' pilot, the grid lists' pages. Their windows
// stand inside x 16 to 304 of the 320: a click left or right of that is L or R.
constexpr float kTurnEdge = 16;
bool turns(const uint8_t* ram, Scene scene) {
    return scene == Scene::pages || scene == Scene::spirit_grid || scene == Scene::grid || scene == Scene::weapons;
}
// The weapon list to attack with (0x17 / 0) pages its weapons seven to a page: the column
// 0x802271D8 is the page (of 0..0x802271D9, "1/ 2" in the corner), ← → turn it round keeping
// the row (the last one where the page is shorter), ↑ ↓ go round the page's rows
// (0x802271DC of them), L and R do nothing (2026-12-09 live). 武器性能 (0xD / 3) turns the unit's pages with L and R instead.
constexpr uint32_t kWeaponPage = 0x802271D8, kWeaponLastPage = 0x802271D9;
bool weapon_pages(const uint8_t* ram, Scene scene) { return scene == Scene::weapons && read(ram, kState, 1) == 0x17; }
// The page box ("1/ 2", the header's left box; 2026-12-09 screenshot): the next page.
bool weapon_page_box(float x, float y) { return x >= 22 && x < 74 && y >= 12 && y < 40; }
// The wheel goes on over the page's end: down from the last row is the next page's first,
// up from the first row the previous page's last. The turn keeps the row: up, from row 0, is
// ← and ↑ round to the last row; down has list_step walk to row 0 once the page has turned
// (`wheel_page`).
int wheel_page = 0;
Keys weapon_wheel(const uint8_t* ram, bool down) {
    const unsigned row = read(ram, kWeaponRow, 1), rows = read(ram, kWeaponRows, 1), last = read(ram, kWeaponLastPage, 1);
    if (last == 0 || last > 8 || rows == 0 || rows > 16) return keys(down ? kDown : kUp);
    if (down ? row + 1 < rows : row > 0) return keys(down ? kDown : kUp);
    if (!down) return Keys{{kLeft, kUp}, 2};
    wheel_page = 1;
    return keys(kRight);
}
int turn_side(float picture_x) {
    const float picture = frame::wide ? frame::picture_width.load() : frame::kWidth;
    const float x = picture_x - (picture - frame::kWidth) / 2;
    return x < kTurnEdge ? -1 : x > frame::kWidth - kTurnEdge ? 1 : 0;
}
bool walked(Scene scene) { return scene == Scene::weapons || scene == Scene::spirit_grid || scene == Scene::grid || scene == Scene::choice || scene == Scene::ability; }
Keys list_click(const uint8_t* ram, const Action& action, Scene scene);
float menu_x(float picture_x);
// The same, where a wheel step walks a grid (§7) and may take two presses.
Keys act(const uint8_t* ram, const Action& action, Scene scene, bool history) {
    const bool up = action.kind == Kind::wheel_up, down = action.kind == Kind::wheel_down;
    const bool weapons = weapon_pages(ram, scene);
    const bool paged = (scene == Scene::grid && paged_grid(ram)) || weapons;
    const bool sideways = action.kind == Kind::back || action.kind == Kind::forward;
    if (action.kind == Kind::left && turns(ram, scene))
        if (const int side = turn_side(action.x)) return keys(side < 0 ? (paged ? kLeft : kL) : (paged ? kRight : kR));
    if (action.kind == Kind::left && weapons && weapon_page_box(menu_x(action.x), action.y)) return keys(kRight);
    if (action.kind == Kind::left && paged && !weapons)
        if (const uint16_t key = header_key(ram, menu_x(action.x), action.y)) return keys(key);
    if (action.kind == Kind::left && walked(scene)) return list_click(ram, action, scene);
    if (paged && sideways) return keys(action.kind == Kind::back ? kLeft : kRight);
    if (weapons && (up || down)) return weapon_wheel(ram, down);
    if (scene == Scene::spirit_grid && (up || down)) return spirit_walk(ram, down);
    if (paged && (up || down)) return keys(up ? kUp : kDown);
    if (scene == Scene::grid && (up || down)) return grid_walk(ram, down);
    if (scene == Scene::pages && (up || down)) return keys(up ? kL : kR);
    return keys(act_one(action, scene, history));
}

float f32(const uint8_t* ram, uint32_t p) {
    const uint32_t bits = read(ram, p, 4);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}
void put_f32(uint8_t* ram, uint32_t p, float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    write32(ram, p, bits);
}
int32_t s32(const uint8_t* ram, uint32_t p) { return int32_t(read(ram, p, 4)); }
void call(uint8_t* ram, recomp_context* ctx, void (*function)(uint8_t*, recomp_context*), uint32_t a0) {
    auto c = *ctx;
    c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
    c.r4 = int32_t(a0);
    function(ram, &c);
}

// The original function with its arguments: the first four in a0-a3, the rest on the stack
// from sp + 0x10. Returns v0.
uint32_t call_with(uint8_t* ram, recomp_context* ctx, void (*function)(uint8_t*, recomp_context*), std::initializer_list<uint32_t> args) {
    auto c = *ctx;
    c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
    int i = 0;
    for (const uint32_t a : args) {
        if (i == 0) c.r4 = int32_t(a);
        else if (i == 1) c.r5 = int32_t(a);
        else if (i == 2) c.r6 = int32_t(a);
        else if (i == 3) c.r7 = int32_t(a);
        else write32(ram, uint32_t(c.r29) + 0x10 + 4 * uint32_t(i - 4), a);
        ++i;
    }
    function(ram, &c);
    return uint32_t(c.r2);
}

// ---- MAP weapons: what they hit, shown while aiming (aim_preview) ---------------------
// The MAP weapons aimed at a square (0x17 / 5 an area round it, 7 a line to it, 9 a charge to
// it) show only their range (render object 0x2E, part 0: 801E49A4 mode 0 over 0x80227BD0)
// while aiming; what they hit (part 1: mode 2 over 0x80223170) only after A, in the state
// after, where part 0 goes. Every square the cursor reaches in range now builds that shape
// with the aim's own function and shows both parts, as the four-way weapons show theirs
// (2026-12-18 user: 「射程保留，像母舰地图炮那样有高亮的影响范围随着格子显示」), with the keys
// as well as the mouse. The aim itself is the original's: A still opens the confirmation.
// 801E0B94 reads the range grid, which the shape leaves alone (801D3B04, 801D4044, 801D420C).
constexpr uint32_t kAimUnit = 0x80172EE2, kAimAreaUnit = 0x80172F02, kAimWeapon = 0x80223164;
void aim_preview(uint8_t* ram, recomp_context* ctx) {
    static unsigned shown_at = 0;   // state << 8 | sub the shape is shown in, 0 none
    static int shown_x = -1, shown_y = -1, tried_x = -1, tried_y = -1;
    static unsigned tried_at = 0;
    const unsigned state = read(ram, kState, 1), sub = read(ram, kSub, 1), at = state << 8 | sub;
    if (!(state == 0x17 && (sub == 5 || sub == 7 || sub == 9)) || !tactical(read(ram, kMode, 1))) {
        shown_at = tried_at = 0;
        return;
    }
    // The square the cursor is going to (a key's step glides there).
    const int cx = int(std::floor((f32(ram, kTargetX) - 32) / 16)), cy = int(std::floor((f32(ram, kTargetY) - 32) / 16));
    if (tried_at == at && cx == tried_x && cy == tried_y) return;
    tried_at = at; tried_x = cx; tried_y = cy;
    const uint32_t px = uint32_t(cx * 16 + 32), py = uint32_t(cy * 16 + 32);
    if (call_with(ram, ctx, load_000AB160_func_801E0B94, {1, px, py}) & 0xFF) {
        const uint32_t weapon = read(ram, kAimWeapon, 1);
        if (sub == 5) call_with(ram, ctx, load_000AB160_func_801D38C4, {uint32_t(int32_t(int16_t(read(ram, kAimAreaUnit, 2)))), weapon, px, py, 0});
        else call_with(ram, ctx, load_000AB160_func_801D3CA0, {uint32_t(int32_t(int16_t(read(ram, kAimUnit, 2)))), weapon, sub == 9 ? 1u : 0u, px, py, 0});
        call_with(ram, ctx, resident_func_8008B988, {0x2E, 0, 0});   // the range back on
        shown_at = at; shown_x = cx; shown_y = cy;
    } else if (shown_at == at) {
        call_with(ram, ctx, resident_func_8008B988, {0x2E, 1, 1});   // the shape off
        shown_at = 0;
    }
}

// ---- Lists walked to with the original's own keys --------------------------------------
// (§2; 2026-12-08 the user: moving the mouse highlights the item under it.) The weapons, the
// spirit cells, the grid lists and the story's choices move their bar only with their own
// keys, so the bar is walked to the item under the pointer a press at a time, and a click on
// an item walks there and presses A. Where the items are follows from the bar the original
// draws where the current one is (render objects, menu_geometry).
constexpr unsigned kListBar = 0x27;                          // the grid lists' and the spirit cells' bar
constexpr unsigned kChoiceWindow = 0x21, kChoiceBar = 0x23;  // 3D44's window and bar, rows 15 apart
float object(const uint8_t* ram, unsigned o, unsigned field) { return f32(ram, kObjects + o * kObjectSize + field); }
// A pointer on the picture in the menus' space: the original 320, centred.
float menu_x(float picture_x) {
    const float picture = frame::wide ? frame::picture_width.load() : frame::kWidth;
    return picture_x - (picture - frame::kWidth) / 2;
}
bool bar_sane(const uint8_t* ram, unsigned o, float widest) {
    const float w = object(ram, o, 0xC), h = object(ram, o, 0x10);
    return h == 16 && w > 8 && w <= widest;
}
int current_item(const uint8_t* ram, Scene scene) {
    switch (scene) {
    case Scene::weapons: return int(read(ram, kWeaponRow, 1));
    case Scene::spirit_grid: return int(read(ram, kSpiritCell, 1));
    case Scene::grid: return int(read(ram, kGrid + 7, 1));
    case Scene::choice: return int(read(ram, kChoiceOwner + 0x2C, 2));
    case Scene::ability: return int(read(ram, 0x80172ED6, 1));
    default: return -1;
    }
}
// The item under a point: `known` once the list's geometry reads sane, `item` -1 beside the
// items.
struct Hit { bool known = false; int item = -1; };
Hit list_hit(const uint8_t* ram, Scene scene, float picture_x, float y) {
    const unsigned state = read(ram, kState, 1), sub = read(ram, kSub, 1);
    const float x = menu_x(picture_x);
    const int at = current_item(ram, scene);
    switch (scene) {
    case Scene::weapons: {   // drawn at y = row * 16 + 0x2D
        const unsigned rows = read(ram, kWeaponRows, 1);
        if (rows == 0 || rows > 16) return {};
        // The window spans x 22 to 306 of the 320; the margins beside it turn the page.
        if (x < 22 || x >= 306) return {true, -1};
        const int row = int(std::floor((y - (0x2D - 4)) / 16));
        return {true, row >= 0 && row < int(rows) ? row : -1};
    }
    case Scene::spirit_grid: {   // two rows of three cells, 80 apart and 16 high
        if (at < 0 || at > 5 || !bar_sane(ram, kListBar, 80)) return {};
        const float ox = object(ram, kListBar, 0) - float(80 * (at % 3)), oy = object(ram, kListBar, 4) - float(16 * (at / 3));
        const int col = int(std::floor((x - ox + 8) / 80)), row = int(std::floor((y - oy) / 16));
        return {true, col >= 0 && col < 3 && row >= 0 && row < 2 ? row * 3 + col : -1};
    }
    case Scene::grid: {   // rows 16 apart; one column takes the window's width, centred
        if (!bar_sane(ram, kListBar, 320)) return {};
        const float bx = object(ram, kListBar, 0), bw = object(ram, kListBar, 0xC), by = object(ram, kListBar, 4);
        const bool one = read(ram, kGrid + 4, 1) == 0 || paged_grid(ram);
        const float left = one ? bx - 24 : bx, right = one ? frame::kWidth - left : bx + bw;
        if (x < left || x > right) return {true, -1};
        const int row = at + int(std::floor((y - by) / 16));
        return {true, row >= 0 && row < grid_rows(ram, state, sub) ? row : -1};
    }
    case Scene::choice: {
        const uint32_t pc = read(ram, kChoiceOwner + 0x1C, 4);
        if (!bar_sane(ram, kChoiceBar, 320) || !valid(pc, 6)) return {};
        const int count = int(read(ram, pc + 2, 2));
        const float wx = object(ram, kChoiceWindow, 0), ww = object(ram, kChoiceWindow, 0xC);
        if (count < 1 || count > 8 || !(ww > 16 && ww <= 320)) return {};
        if (x < wx || x > wx + ww) return {true, -1};
        const int row = at + int(std::floor((y - object(ram, kChoiceBar, 4)) / 15));
        return {true, row >= 0 && row < count ? row : -1};
    }
    case Scene::ability: {   // the bar spans the row; rows 24.5 apart
        const float bx = object(ram, kListBar, 0), bw = object(ram, kListBar, 0xC);
        if (at < 0 || !(bw > 8 && bw <= 160)) return {};
        if (x < bx || x > bx + bw) return {true, -1};
        const float top = object(ram, kListBar, 4) - kAbilityPitch * float(at);
        const int row = int(std::floor((y - top) / kAbilityPitch));
        return {true, row >= 0 && row < kAbilityRows ? row : -1};
    }
    default: return {};
    }
}
// The next key toward an item: up or down in a list, the original's own tables between the
// spirit cells (the first step of the shortest way).
uint16_t list_key(const uint8_t* ram, Scene scene, int at, int to) {
    if (scene != Scene::spirit_grid) return at < to ? kDown : kUp;
    if (at < 0 || at > 5 || to < 0 || to > 5) return 0;
    int next[4][6];
    spirit_moves(ram, next);
    int first[6], order[6], n = 0;
    std::fill_n(first, 6, -1);
    first[at] = 4;
    order[n++] = at;
    for (int i = 0; i < n; ++i)
        for (int d = 0; d < 4; ++d) {
            const int c = next[d][order[i]];
            if (first[c] >= 0) continue;
            first[c] = order[i] == at ? d : first[order[i]];
            order[n++] = c;
        }
    return first[to] >= 0 && first[to] < 4 ? kSpiritDirs[first[to]] : 0;
}
struct Walk { Scene scene = Scene::other; int target = -1; bool confirm = false; int64_t since = 0; } walk;
uint64_t last_step = 0;   // the read the last step of a walk began
uint32_t list_followed = 0;   // `moves` when the bar last followed the pointer
Keys list_click(const uint8_t* ram, const Action& action, Scene scene) {
    const Hit hit = list_hit(ram, scene, action.x, action.y);
    if (!hit.known) return keys(kA);   // a list this cannot read: the click is A, as before
    if (hit.item >= 0) walk = {scene, hit.item, true, now_ms()};
    record({{"kind", "list_click"}, {"scene", name(scene)}, {"item", hit.item}});
    return {};
}
// Each controller read: the bar follows the pointer, and a walk goes on a press at a time.
void list_step(const uint8_t* ram) {
    bool history = false;
    const Scene scene = classify(ram, history);
    // A list just opened keeps the row the original opens it on until the mouse moves
    // (2026-12-08 the user: the weapon list jumped to the row under the pointer left where
    // 攻撃 was).
    static Scene last_scene = Scene::other;
    const bool opened = scene != last_scene;
    last_scene = scene;
    if (!walked(scene)) {
        walk.target = -1;
        wheel_page = 0;
        return;
    }
    const uint32_t moved = moves.load();
    if (opened) list_followed = moved;
    // A page turned: a walk toward a row of the page before is dropped (on a shorter page it
    // went round and round).
    static int last_page = -1;
    const int page = weapon_pages(ram, scene) ? int(read(ram, kWeaponPage, 1)) : scene == Scene::grid && paged_grid(ram) ? int(read(ram, kGrid + 3, 1)) : -1;
    if (page != last_page) {
        last_page = page;
        walk.target = -1;
        if (wheel_page && page >= 0 && weapon_pages(ram, scene)) {
            const int rows = int(read(ram, kWeaponRows, 1));
            if (rows > 0 && rows <= 16) walk = {scene, 0, false, now_ms()};
        }
        wheel_page = 0;
    }
    if (moved != list_followed && inside && !covered && leading) {
        list_followed = moved;
        const Hit hit = list_hit(ram, scene, pointer_x.load(), pointer_y.load());
        if (hit.item >= 0 && !(walk.target >= 0 && walk.confirm)) walk = {scene, hit.item, false, now_ms()};
    }
    if (!leading && !walk.confirm) walk.target = -1;   // a key took over
    if (walk.target < 0 || polls < free_from) return;
    // A list that never gets there (a cell it skips, the scene gone) is let be.
    if (walk.scene != scene || now_ms() - walk.since > 600) {
        walk.target = -1;
        return;
    }
    const int at = current_item(ram, scene);
    if (at == walk.target) {
        // Right after a step the list may still be moving its bar and miss A (the choice box
        // did): a few reads' rest first.
        if (walk.confirm) start_press(kA, std::max(polls + 1, last_step + 8));
        walk.target = -1;
        return;
    }
    const uint16_t key = list_key(ram, scene, at, walk.target);
    if (!key) {
        walk.target = -1;
        return;
    }
    start_press(key, polls + 1);
    walk.since = now_ms();
    last_step = polls + 1;
}
}  // namespace

void configure(const std::filesystem::path& output) {
    if (!output.empty()) srw64::open_run_log(log, output / "mouse-events.jsonl");
}

bool event(const SDL_Event& e, SDL_Window* window) {
    if (e.type == SDL_WINDOWEVENT) {
        if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) focused_at = now_ms();
        if (e.window.event == SDL_WINDOWEVENT_LEAVE && !dragging) inside = false;
        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {   // a release we will not see
            end_drag();
            right_held = false;
            left_held = false;
        }
        return false;
    }
    if (e.type != SDL_MOUSEMOTION && e.type != SDL_MOUSEBUTTONDOWN && e.type != SDL_MOUSEBUTTONUP && e.type != SDL_MOUSEWHEEL) return false;
    if (finger(e)) return false;
    if (e.type == SDL_MOUSEMOTION) {
        place_pointer(window, float(e.motion.x), float(e.motion.y));
        motion_at = now_ms();
        travel += float(std::abs(e.motion.xrel) + std::abs(e.motion.yrel));
        if (leading || travel > kLeadTravel) {
            leading = true;
            ++moves;
        }
        if (right_held && !right_dragged && std::hypot(float(e.motion.x) - right_from_x, float(e.motion.y) - right_from_y) > kDragTravel) {
            right_dragged = true;
            if (settings::mouse_controls()) start_drag(SDL_BUTTON_RIGHT, right_from_px, right_from_py);
        }
        return settings::mouse_controls();
    }
    if (!settings::mouse_controls()) {
        right_held = false;
        left_held = false;
        end_drag();
        return false;
    }
    if (e.type == SDL_MOUSEBUTTONDOWN) {
        if (now_ms() - focused_at < kFocusMs) {
            swallowed |= button_bit(e.button.button);
            return true;
        }
        place_pointer(window, float(e.button.x), float(e.button.y));
        motion_at = now_ms();
        leading = true;
        ++moves;
        switch (e.button.button) {
        case SDL_BUTTON_LEFT:
            ++left_presses;
            left_down_at = now_ms();
            left_held = true;
            push(Kind::left);
            break;
        case SDL_BUTTON_RIGHT:
            // B goes on the release, so a held right button can still become a drag.
            right_held = true; right_dragged = false;
            right_from_x = float(e.button.x); right_from_y = float(e.button.y);
            right_from_px = pointer_x; right_from_py = pointer_y;
            break;
        case SDL_BUTTON_MIDDLE: start_drag(SDL_BUTTON_MIDDLE, pointer_x, pointer_y); break;
        case SDL_BUTTON_X1: push(Kind::back); break;
        case SDL_BUTTON_X2: push(Kind::forward); break;
        default: break;
        }
        return true;
    }
    if (e.type == SDL_MOUSEBUTTONUP) {
        if (e.button.button == SDL_BUTTON_LEFT) left_held = false;
        if (swallowed & button_bit(e.button.button)) {
            swallowed &= uint8_t(~button_bit(e.button.button));
            return true;
        }
        if (e.button.button == drag_button) end_drag();
        if (e.button.button == SDL_BUTTON_RIGHT && right_held) {
            right_held = false;
            if (!right_dragged) push(Kind::right);
        }
        return true;
    }
    // The wheel: whole steps of SDL's precise amount (a trackpad sends fractions), what is
    // left over forgotten after a pause. The system's scroll direction stands.
    const int64_t now = now_ms();
    if (now - wheel_at > 150) wheel_rest = wheel_rest_x = 0;
    wheel_at = now;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    float dy = e.wheel.preciseY, dx = e.wheel.preciseX;
#else
    float dy = float(e.wheel.y), dx = float(e.wheel.x);
#endif
    // Sideways (a tilting wheel, a trackpad's sideways swipe, Shift with the wheel): L and R,
    // as the side buttons (§2; the pages that turn with L / R).
    if (SDL_GetModState() & KMOD_SHIFT) { dx += -dy; dy = 0; }
    wheel_rest += dy;
    wheel_rest_x += dx;
    while (wheel_rest >= 1) { push(Kind::wheel_up); wheel_rest -= 1; }
    while (wheel_rest <= -1) { push(Kind::wheel_down); wheel_rest += 1; }
    while (wheel_rest_x >= 1) { push(Kind::forward); wheel_rest_x -= 1; }
    while (wheel_rest_x <= -1) { push(Kind::back); wheel_rest_x += 1; }
    return true;
}

void ui_took(const SDL_Event& e, SDL_Window* window) {
    if (finger(e)) return;
    if (e.type == SDL_MOUSEMOTION) {
        // A drag goes on over our controls; a still pointer there is not over the game.
        if (dragging) place_pointer(window, float(e.motion.x), float(e.motion.y));
        covered = true;
        motion_at = now_ms();
    }
    // A release over our controls still ends what the press began.
    if (e.type == SDL_MOUSEBUTTONUP) {
        if (e.button.button == SDL_BUTTON_LEFT) left_held = false;
        if (e.button.button == drag_button) end_drag();
        if (e.button.button == SDL_BUTTON_RIGHT) right_held = false;
        swallowed &= uint8_t(~button_bit(e.button.button));
    }
}

namespace {
// The pointer over the original's screens (mouse-controls.md §6.3): a blue octahedron
// turning on its upright axis, its middle the hot spot, as the blue gem turns over the
// unit under the cursor in Super Robot Wars Y; drawn here, no image. Our pages and the menu
// bar keep the system arrow. Four-fold, so a quarter turn in kGemFrames frames loops.
constexpr float kGemPoints = 40;   // tall, in points
constexpr int kGemFrames = 12;
constexpr float kPi = 3.14159265358979f;
constexpr int64_t kGemFrameMs = 42;   // a quarter turn in half a second
struct Vec { float x, y, z; };
Vec unit(Vec v) { const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); return {v.x / l, v.y / l, v.z / l}; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
struct GemFrame { SDL_Surface* surface; int hot_x, hot_y; };
GemFrame draw_gem(int h, float theta) {
    const float r = 0.36f * float(h), top = 0.42f * float(h), bottom = 0.58f * float(h);
    const float tilt = 14.f * kPi / 180.f, ct = std::cos(tilt), st = std::sin(tilt);
    // Seen a little from above: x right, y down, z toward the eye.
    const auto view = [&](float x, float y, float z) { return Vec{x, -(y * ct - z * st), y * st + z * ct}; };
    Vec v[6] = {view(0, top, 0), view(0, -bottom, 0)};
    for (int k = 0; k < 4; ++k) {
        const float a = theta + float(k) * kPi / 2;
        v[2 + k] = view(r * std::cos(a), 0, r * std::sin(a));
    }
    const int width = int(std::ceil(2 * r)) + 4, height = int(std::ceil(bottom * ct + top * ct)) + 4;
    const float ox = float(width) / 2, oy = top * ct + 2;
    for (auto& p : v) { p.x += ox; p.y += oy; }
    // The faces toward the eye, lit from the upper left and filled from below.
    const Vec key = unit({-0.45f, -0.75f, 0.55f}), fill = unit({0.35f, 0.55f, 0.75f}), half = unit({key.x, key.y, key.z + 1});
    struct Face { Vec a, b, c; uint8_t r, g, b2; };
    Face faces[8];
    int count = 0;
    const Vec centre{ox, oy, 0};
    for (int k = 0; k < 4; ++k)
        for (int lower = 0; lower < 2; ++lower) {
            const Vec a = v[lower], b = v[2 + k], c = v[2 + (k + 1) % 4];
            const Vec u{b.x - a.x, b.y - a.y, b.z - a.z}, w{c.x - a.x, c.y - a.y, c.z - a.z};
            Vec n = unit({u.y * w.z - u.z * w.y, u.z * w.x - u.x * w.z, u.x * w.y - u.y * w.x});
            const Vec mid{(a.x + b.x + c.x) / 3 - centre.x, (a.y + b.y + c.y) / 3 - centre.y, (a.z + b.z + c.z) / 3};
            if (dot(n, mid) < 0) n = {-n.x, -n.y, -n.z};
            if (n.z <= 0) continue;
            const float shade = 0.58f + 0.5f * std::max(0.f, dot(n, key)) + 0.22f * std::max(0.f, dot(n, fill));
            const float spec = 255 * 0.35f * std::pow(std::max(0.f, dot(n, half)), 30.f);
            const auto channel = [&](float base) { return uint8_t(std::min(255.f, base * shade + spec)); };
            faces[count++] = {a, b, c, channel(64), channel(158), channel(240)};
        }
    // The outline: the silhouette, a convex hull of the six points.
    std::vector<std::pair<float, float>> points;
    for (const auto& p : v) points.push_back({p.x, p.y});
    std::sort(points.begin(), points.end());
    const auto cross = [](std::pair<float, float> o, std::pair<float, float> a, std::pair<float, float> b) {
        return (a.first - o.first) * (b.second - o.second) - (a.second - o.second) * (b.first - o.first);
    };
    std::vector<std::pair<float, float>> hull;
    for (int pass = 0; pass < 2; ++pass) {
        const size_t floor = hull.size();
        for (size_t i = 0; i < points.size(); ++i) {
            const auto p = pass ? points[points.size() - 1 - i] : points[i];
            while (hull.size() >= floor + 2 && cross(hull[hull.size() - 2], hull.back(), p) <= 0) hull.pop_back();
            hull.push_back(p);
        }
        hull.pop_back();
    }
    float hx = 0, hy = 0;
    for (const auto& p : hull) { hx += p.first; hy += p.second; }
    hx /= float(hull.size()); hy /= float(hull.size());
    std::vector<Vec> edges;   // nx, ny, c: inside positive
    for (size_t i = 0; i < hull.size(); ++i) {
        const auto a = hull[i], b = hull[(i + 1) % hull.size()];
        float nx = b.second - a.second, ny = -(b.first - a.first);
        const float l = std::hypot(nx, ny);
        if (l < 1e-6f) continue;
        nx /= l; ny /= l;
        float c = nx * a.first + ny * a.second;
        if (nx * hx + ny * hy - c < 0) { nx = -nx; ny = -ny; c = -c; }
        edges.push_back({nx, ny, c});
    }
    const auto in_triangle = [](const Face& f, float x, float y) {
        const float d = (f.b.y - f.c.y) * (f.a.x - f.c.x) + (f.c.x - f.b.x) * (f.a.y - f.c.y);
        if (std::abs(d) < 1e-9f) return false;
        const float s = ((f.b.y - f.c.y) * (x - f.c.x) + (f.c.x - f.b.x) * (y - f.c.y)) / d;
        const float t = ((f.c.y - f.a.y) * (x - f.c.x) + (f.a.x - f.c.x) * (y - f.c.y)) / d;
        return s >= -1e-4f && t >= -1e-4f && 1 - s - t >= -1e-4f;
    };
    const float rim = std::max(1.f, float(h) / 20);
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return {};
    constexpr int kSamples = 4;
    auto* pixels = static_cast<uint32_t*>(surface->pixels);
    for (int py = 0; py < height; ++py)
        for (int px = 0; px < width; ++px) {
            int sr = 0, sg = 0, sb = 0, hits = 0;
            for (int sy = 0; sy < kSamples; ++sy)
                for (int sx = 0; sx < kSamples; ++sx) {
                    const float x = float(px) + (float(sx) + .5f) / kSamples, y = float(py) + (float(sy) + .5f) / kSamples;
                    float d = 1e9f;
                    for (const auto& e : edges) d = std::min(d, e.x * x + e.y * y - e.z);
                    if (d < 0) continue;
                    int cr = 8, cg = 22, cb = 58;   // the outline
                    if (d >= rim)
                        for (int i = 0; i < count; ++i)
                            if (in_triangle(faces[i], x, y)) { cr = faces[i].r; cg = faces[i].g; cb = faces[i].b2; break; }
                    sr += cr; sg += cg; sb += cb; ++hits;
                }
            pixels[py * (surface->pitch / 4) + px] = hits ? uint32_t(hits * 255 / (kSamples * kSamples)) << 24 | uint32_t(sr / hits) << 16 |
                                                              uint32_t(sg / hits) << 8 | uint32_t(sb / hits) : 0;
        }
    // The hot spot is the gem's middle (its girdle), so it stands centred on the square it points at.
    return {surface, width / 2, std::clamp(int(std::lround(oy)), 0, height - 1)};
}
SDL_Cursor* gem[kGemFrames] = {};
int gem_height = 0;
int gem_frame = -1;   // the frame set as the cursor; -1 the system arrow
// The gem's height in the cursor's pixels: macOS takes a cursor image in points, the others
// in pixels at the display's scale.
int gem_pixels(SDL_Window* window) {
#ifdef __APPLE__
    (void)window;
    return int(kGemPoints);
#else
    float dpi = 0;
    const int display = window ? SDL_GetWindowDisplayIndex(window) : 0;
    if (SDL_GetDisplayDPI(display < 0 ? 0 : display, &dpi, nullptr, nullptr) != 0 || dpi <= 0) dpi = 96;
    return int(std::lround(kGemPoints * std::clamp(dpi / 96.f, 1.f, 4.f)));
#endif
}
bool make_gem(int h) {
    SDL_Cursor* made[kGemFrames] = {};
    for (int i = 0; i < kGemFrames; ++i) {
        const GemFrame f = draw_gem(h, float(i) * kPi / 2 / kGemFrames);
        if (f.surface) {
            made[i] = SDL_CreateColorCursor(f.surface, f.hot_x, f.hot_y);
            SDL_FreeSurface(f.surface);
        }
        if (!made[i]) {
            for (auto* c : made) if (c) SDL_FreeCursor(c);
            return false;
        }
    }
    if (gem_frame >= 0) SDL_SetCursor(made[gem_frame]);   // never free the cursor in use
    for (int i = 0; i < kGemFrames; ++i) {
        if (gem[i]) SDL_FreeCursor(gem[i]);
        gem[i] = made[i];
    }
    gem_height = h;
    return true;
}
}  // namespace

namespace {
// The system's pointer to a window point. SDL 2.26 on Windows takes the point as pixels
// though the window is measured in points (SDL_HINT_WINDOWS_DPI_SCALING): at 200 % the
// pointer landed half way to the menu's row and the next click missed the menu (2026-12-15
// on the Windows desktop, real mouse). There the client area's own pixels are used.
void warp(SDL_Window* window, float x, float y, float w, float h) {
#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    RECT area{};
    if (SDL_GetWindowWMInfo(window, &info) && GetClientRect(info.info.win.window, &area) && area.right > 0 && area.bottom > 0) {
        POINT at{LONG(std::lround(x * float(area.right) / w)), LONG(std::lround(y * float(area.bottom) / h))};
        if (ClientToScreen(info.info.win.window, &at) && SetCursorPos(at.x, at.y)) return;
    }
#endif
    SDL_WarpMouseInWindow(window, int(std::lround(x)), int(std::lround(y)));
}
}  // namespace

void update_pointer(SDL_Window* window) {
    // A pointer just past the window's edge, the window in front: its place clamped to the
    // edge, for the edge scroll alone.
    bool past = false;
    if (window && settings::mouse_controls() && !inside && !dragging && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS)) {
        int gx = 0, gy = 0, wx = 0, wy = 0, w = 0, h = 0;
        SDL_GetGlobalMouseState(&gx, &gy);
        SDL_GetWindowPosition(window, &wx, &wy);
        SDL_GetWindowSize(window, &w, &h);
        const int lx = gx - wx, ly = gy - wy;
        if (w > 0 && h > 0 && (lx < 0 || ly < 0 || lx >= w || ly >= h) && lx > -kBeyond && ly > -kBeyond && lx < w + kBeyond && ly < h + kBeyond) {
            float px, py;
            if (to_picture(window, float(std::clamp(lx, 0, w - 1)), float(std::clamp(ly, 0, h - 1)), px, py)) {
                beyond_x = px;
                beyond_y = py;
                past = true;
            }
        }
    }
    beyond = past;
    // Only a pointer in the window is moved: a click from the debug interface leaves the
    // system's pointer alone.
    if (warp_due.exchange(false) && window && SDL_GetMouseFocus() == window) {
        int w = 0, h = 0;
        SDL_GetWindowSize(window, &w, &h);
        if (w > 0 && h > 0) {
            const float u = frame::scale(float(w), float(h)), picture = frame::width(float(w), float(h));
            const float wx = (warp_x.load() - (picture - frame::kWidth) / 2) * u + (float(w) - frame::kWidth * u) / 2;
            const float wy = warp_y.load() * u + (float(h) - frame::kHeight * u) / 2;
            warp(window, wx, wy, float(w), float(h));
        }
    }
    const bool want = settings::mouse_controls() && inside && !covered;
    if (want) {
        const int h = gem_pixels(window);
        if ((!gem[0] || h != gem_height) && !make_gem(h)) return;
        const int frame = int((now_ms() / kGemFrameMs) % kGemFrames);
        if (frame != gem_frame) { SDL_SetCursor(gem[frame]); gem_frame = frame; }
    } else if (gem_frame >= 0) {
        SDL_SetCursor(SDL_GetDefaultCursor());
        gem_frame = -1;
    }
}

bool pointer_idle() {
    // Over the game only, not while a button is held, and with the setting on.
    if (!settings::mouse_controls() || !inside || covered || dragging || left_held || right_held) return false;
    return motion_at && now_ms() - motion_at >= 3000;
}

bool fast_forward() {
    return settings::mouse_controls() && left_held && left_presses.load() == fast_press && now_ms() - left_down_at.load() >= 400;
}

void other_input() {
    leading = false;
    travel = 0;
}

uint16_t buttons(uint8_t* ram) {
    ++polls;
    if (!settings::mouse_controls()) {
        {
            std::lock_guard lock(mutex);
            queue.clear();
        }
        press = {};
        map_click = {};
        map_ring = 0;
        return 0;
    }
    const int64_t now = now_ms();
    // A click left for the map's dispatch that never came (the scene changed under it).
    if (map_click.due && now - map_click.at > kStaleMs) map_click = {};
    if (polls >= free_from && !map_click.due && !map_ring) {
        Action action{};
        bool taken = false;
        {
            std::lock_guard lock(mutex);
            while (!queue.empty() && now - queue.front().at > kStaleMs) queue.pop_front();
            if (!queue.empty()) {
                action = queue.front();
                queue.pop_front();
                taken = true;
            }
        }
        if (taken) walk.target = -1;   // a wheel step or a click of its own goes first
        if (taken && ram) {
            bool history = false;
            const Scene scene = classify(ram, history);
            const Keys k = act(ram, action, scene, history);
            if (k.count) start_press(k, polls);
            // A left press that turns a page fast-forwards while it is held (§7).
            if (action.kind == Kind::left) fast_press = scene == Scene::dialogue && !history ? action.press : UINT32_MAX;
            json masks = json::array();
            for (int i = 0; i < k.count; ++i) masks.push_back(k.masks[i]);
            json row = {{"kind", name(action.kind)}, {"scene", name(scene)}, {"buttons", masks}, {"x", action.x}, {"y", action.y},
                        {"map_click", map_click.due}, {"ring", map_ring}};
            record(row);
            std::lock_guard lock(mutex);
            last_action = row;
        }
    }
    if (ram) list_step(ram);
    return pressed_now();
}

namespace {
std::atomic_bool escape_due{false};
int escape_reads = 0;   // reads left of the B an Esc pressed: held two, let go one
uint16_t escape_key = kB;   // A where that goes back (map_look)
// The scenes where B cancels something (the right button's B, §3), not the map at rest
// where B is the unit's information.
bool cancels(Scene scene, bool history) {
    switch (scene) {
    case Scene::map_look: case Scene::map_move: case Scene::map_target: case Scene::panel: case Scene::menu: case Scene::weapons:
    case Scene::spirit_grid: case Scene::grid: case Scene::pages: case Scene::ability: case Scene::battle: case Scene::other:
        return true;
    case Scene::dialogue: return history;
    default: return false;
    }
}
}  // namespace

void escape() { escape_due = true; }

bool take_battle_abort() {
    const int64_t at = battle_abort_at.exchange(0);
    return at && now_ms() - at <= 500;
}

uint16_t escape_buttons(uint8_t* ram) {
    if (escape_reads > 0) return --escape_reads > 0 ? escape_key : 0;
    if (!escape_due.exchange(false) || !ram) return 0;
    bool history = false;
    const Scene scene = classify(ram, history);
    const bool cancel = cancels(scene, history);
    record({{"kind", "escape"}, {"scene", name(scene)}, {"cancel", cancel}});
    if (scene == Scene::battle) battle_abort_at = now_ms();
    if (cancel) {
        escape_reads = 2;
        return escape_key = scene == Scene::map_look ? kA : kB;
    }
    // Esc and the right button are the same cancel (2026-12-09 the user: 「右键和 esc 要大部分
    // 时候约等于取消」): where there is nothing to cancel both do nothing, and only the title,
    // the top of the game, offers to quit.
#ifdef SRW64_NATIVE_DIALOGUE
    if (scene == Scene::title || scene == Scene::ring) ui::ask_quit();
#endif
    return 0;
}

namespace {
// The row of an upright menu under a point, or -1.
int menu_row(const uint8_t* ram, const MenuGeometry& g, float x, float y) {
    const uint32_t window = kObjects + g.window * kObjectSize, bar = kObjects + g.bar * kObjectSize;
    const bool answers = g.count == 0;
    const unsigned count = answers ? 2 : read(ram, g.count, 1);
    const float top = answers ? float(s32(ram, kAnswerTop)) : std::trunc(f32(ram, window + 4)) + 8;
    const float left = f32(ram, bar), width = f32(ram, bar + 0xC);
    if (count == 0 || count > 16 || !(width > 8 && width <= 320)) return -1;
    // A page over the menu (能力 from the acted unit's menu keeps 0xD / 0) frees the window's
    // object and draws its own bar, 21 high, in the same bar object: the menu is not there.
    // The map menu's settings (0x16 / 6) are a question's window with a bar 18 high.
    const float height = f32(ram, bar + 0x10);
    if (!(height == 16 || (answers && height == 18)) || (!answers && f32(ram, window) == 0 && f32(ram, window + 4) == 0)) return -1;
    if (x < left - 2 || x > left + width + 2 || y < top) return -1;
    const int row = int((y - top) / 16);
    return row < int(count) ? row : -1;
}
void select_row(uint8_t* ram, recomp_context* ctx, const MenuGeometry& g, int row) {
    write8(ram, g.index, uint8_t(row));
    if (g.count == 0) {   // a question's states move the bar only for the key
        put_f32(ram, kObjects + g.bar * kObjectSize + 4, float(s32(ram, kAnswerTop) + row * 16));
        call(ram, ctx, resident_func_8007E8A8, kCursorSound);
        return;
    }
    auto c = *ctx;
    c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
    c.r4 = int32_t(g.window); c.r5 = int32_t(g.bar); c.r6 = 0; c.r7 = row;
    load_000AB160_func_801CA6C0(ram, &c);
    call(ram, ctx, resident_func_8007E8A8, kCursorSound);
}
// The menus that know their rows (§2, 2026-12-08: the user wants the menus clicked
// directly): the highlight follows the pointer when it moves over a row, and a click on a
// row takes it; a click beside the menu does nothing.
void menu_step(uint8_t* ram, recomp_context* ctx, unsigned state, unsigned sub) {
    const float x = menu_x(pointer_x.load()), y = pointer_y.load();
    const bool usable = inside.load() && !covered.load() && leading.load();
    const uint32_t moved = moves.load();
    MenuGeometry g;
    // The menu a click on the map opened (2026-12-08 the user): the turn menu (0x16 / 0, an
    // empty square) and a unit's menu (8 / 0, a unit not yet moved) get the pointer on their
    // first row, ターン終了 and 移動, the row each opens on, once the window stands.
    const bool click_menu = (state == 0x16 && sub == 0) || (state == 8 && sub == 0);
    if (click_menu_armed && (!click_menu || now_ms() - click_menu_armed > 1500)) click_menu_armed = 0;
    if (click_menu_armed && menu_geometry(state, sub, g)) {
        const uint32_t window = kObjects + g.window * kObjectSize, bar = kObjects + g.bar * kObjectSize;
        const float top = std::trunc(f32(ram, window + 4)) + 8, left = f32(ram, bar), width = f32(ram, bar + 0xC);
        if (f32(ram, bar + 0x10) == 16 && width > 8 && width <= 320 && f32(ram, window + 4) != 0) {
            const float picture = frame::wide ? frame::picture_width.load() : frame::kWidth;
            warp_x = left + width / 2 + (picture - frame::kWidth) / 2;
            warp_y = top + 8;
            pointer_x = warp_x.load();
            pointer_y = warp_y.load();
            warp_due = true;
            followed = moves.load();
            click_menu_armed = 0;
            record({{"kind", "click_menu_pointer"}, {"x", warp_x.load()}, {"y", warp_y.load()}});
        }
    }
    if (menu_geometry(state, sub, g)) {
        if (usable && moved != followed) {
            followed = moved;
            const int row = menu_row(ram, g, x, y);
            if (row >= 0 && row != int(read(ram, g.index, 1))) select_row(ram, ctx, g, row);
        }
        if (map_click.due && map_click.right) map_click = {};   // meant for the map at rest
        if (map_click.due) {
            map_click.due = false;
            const int row = menu_row(ram, g, menu_x(map_click.x), map_click.y);
            if (row >= 0) {
                if (row != int(read(ram, g.index, 1))) select_row(ram, ctx, g, row);
                start_press(kA, polls + 1);
            }
            record({{"kind", "menu_click"}, {"row", row}, {"state", state}, {"sub", sub}});
        }
    }
}
}  // namespace

void map_step(uint8_t* ram, recomp_context* ctx) {
    // After the mouse has moved the cursor, and with the mouse off too (the keys' cursor).
    struct AtEnd { uint8_t* ram; recomp_context* ctx; ~AtEnd() { aim_preview(ram, ctx); } } at_end{ram, ctx};
    if (!settings::mouse_controls()) return;
    const unsigned mode = read(ram, kMode, 1), state = read(ram, kState, 1), sub = read(ram, kSub, 1);
    const bool idle = state == 5 && player_phase(ram), move = state == 0xC && sub == 0, look = map_look(state, sub), target = map_pick(ram, state, sub);
    if (!move) map_ring = 0;
    // A pick opens on the original's first target and keeps it until the mouse moves: the
    // pointer still stands on the list or the spirit the click chose (as the lists, §4).
    // States 6 and 7 are the cursor on its way within the same pick.
    static unsigned last_state = 0;
    if (state != 6 && state != kTurning) {
        if (target && last_state != (state << 8 | sub)) followed = moves.load();
        last_state = state << 8 | sub;
    }
    MenuGeometry menu;
    if (tactical(mode) && menu_geometry(state, sub, menu) && !scripted(ram, mode, state)) {
        menu_step(ram, ctx, state, sub);
        return;
    }
    // A click waits while the cursor finishes a move (states 6 and 7), up to kStaleMs (buttons()).
    if (!(idle || look || move || target) || !tactical(mode)) return;
    if (read(ram, kFollowOther, 1) == 1 && int16_t(read(ram, kFollowed, 2)) != -1) return;
    if (scripted(ram, mode, state)) return;
    const int32_t width = s32(ram, kMapWidth), height = s32(ram, kMapHeight);
    const int columns = (width - 64) / 16, rows = (height - 64) / 16;
    if (columns <= 0 || rows <= 0) return;
    const int extra = std::max(0, int(wide_map::extra())), view = int(frame::kWidth) + extra;
    const float left = wide_map::view_left_now();
    int32_t sx = s32(ram, kScrollX), sy = s32(ram, kScrollY);

    // The square under a point of the map's screen, kept where 801FFADC leaves the camera.
    const auto square = [&](float x, float y, int& cx, int& cy) {
        cx = int(std::floor((x - float(sx) - 32) / 16));
        cy = int(std::floor((y - float(sy) - 32) / 16));
        const int lo_x = int(std::ceil(double(kInnerLeft - 32 - sx) / 16)), hi_x = int(std::floor(double(kInnerRight + extra - 32 - sx) / 16));
        const int lo_y = int(std::ceil(double(kInnerTop - 32 - sy) / 16)), hi_y = int(std::floor(double(kInnerBottom - 32 - sy) / 16));
        if (lo_x <= hi_x) cx = std::clamp(cx, lo_x, hi_x);
        if (lo_y <= hi_y) cy = std::clamp(cy, lo_y, hi_y);
        cx = std::clamp(cx, 0, columns - 1);
        cy = std::clamp(cy, 0, rows - 1);
    };
    // As the original places the cursor (801C8E20): cursor and target together, still.
    const auto place = [&](int cx, int cy, bool sound = true) {
        const float mx = float(cx * 16 + 32), my = float(cy * 16 + 32);
        if (f32(ram, kCursorX) == mx && f32(ram, kCursorY) == my) return false;
        put_f32(ram, kCursorX, mx); put_f32(ram, kTargetX, mx);
        put_f32(ram, kCursorY, my); put_f32(ram, kTargetY, my);
        write32(ram, kVelocityX, 0); write32(ram, kVelocityY, 0);
        if (sound && polls - last_sound >= 4) {
            call(ram, ctx, resident_func_8007E8A8, kCursorSound);
            last_sound = polls;
        }
        return true;
    };
    const auto in_band = [&](float x, float y) { return x < kEdge || x >= float(view - kEdge) || y < kEdge || y >= frame::kHeight - kEdge; };

    const bool past = !inside.load() && beyond.load();
    const float x = (past ? beyond_x.load() : pointer_x.load()) - left, y = past ? beyond_y.load() : pointer_y.load();
    const bool drag = dragging.load();
    const bool usable = (inside.load() || past) && !covered.load() && leading.load() && !drag;
    // The camera's range on each axis; a map that fits the view keeps the original's camera.
    const auto fit_x = [&](int64_t v) { return width <= view ? sx : int32_t(std::clamp<int64_t>(v, view - width, 0)); };
    const auto fit_y = [&](int64_t v) { return height <= int(frame::kHeight) ? sy : int32_t(std::clamp<int64_t>(v, int(frame::kHeight) - height, 0)); };

    // A middle or right drag (§5.3): the map moves with the hand from where the button went
    // down; the cursor stays where it is unless the camera would leave it outside the inner
    // area, where 801FFADC would pull the camera back.
    if (drag) {
        if (drag_id.load() != drag_seen) {
            drag_seen = drag_id.load();
            drag_scroll_x = sx;
            drag_scroll_y = sy;
        }
        // Toward the hand, eased and at most 15 pixels a frame: the original never moves the
        // camera more than a cell at once, and a faster camera left the edge it uncovered
        // black for a frame and stepped unevenly (user, 2026-12-08).
        const auto toward = [](int32_t from, int64_t to) {
            const int64_t gap = to - from;
            if (std::abs(gap) <= 1) return int32_t(to);
            const int64_t step = std::clamp<int64_t>(int64_t(std::lround(double(gap) * 0.6)), -15, 15);
            return int32_t(from + (step ? step : (gap > 0 ? 1 : -1)));
        };
        const int32_t nx = toward(sx, fit_x(drag_scroll_x + std::lround(x + left - drag_from_x.load())));
        const int32_t ny = toward(sy, fit_y(drag_scroll_y + std::lround(y - drag_from_y.load())));
        if (nx != sx || ny != sy) {
            write32(ram, kScrollX, uint32_t(nx));
            write32(ram, kScrollY, uint32_t(ny));
            sx = nx; sy = ny;
        }
        int cx = int(std::floor((f32(ram, kCursorX) - 32) / 16)), cy = int(std::floor((f32(ram, kCursorY) - 32) / 16));
        // square() of the cursor's own place on the screen keeps it in the inner area.
        square(float(cx * 16 + 32 + sx) + 8, float(cy * 16 + 32 + sy) + 8, cx, cy);
        place(cx, cy, false);
        followed = moves.load();
        edge_since = 0;
    }

    // The picture's edge scrolls the map (§5.2): 4 pixels a frame in the band's inner half,
    // 8 in its outer half, once the pointer has stayed there kEdgeDwellMs.
    int dx = 0, dy = 0;
    if (usable) {
        dx = x < 16 ? -8 : x < kEdge ? -4 : x >= view - 16 ? 8 : x >= view - kEdge ? 4 : 0;
        dy = y < 16 ? -8 : y < kEdge ? -4 : y >= frame::kHeight - 16 ? 8 : y >= frame::kHeight - kEdge ? 4 : 0;
    }
    const int64_t now = now_ms();
    if (!(dx || dy)) edge_since = 0;
    else if (!edge_since) edge_since = now;
    bool scrolled = false;
    if ((dx || dy) && now - edge_since >= kEdgeDwellMs) {
        const int32_t nx = fit_x(sx - dx), ny = fit_y(sy - dy);
        if (nx != sx || ny != sy) {
            write32(ram, kScrollX, uint32_t(nx));
            write32(ram, kScrollY, uint32_t(ny));
            sx = nx; sy = ny;
            scrolled = true;
        }
    }

    // A click: the cursor to its square, A from the next read. In the band it only scrolls.
    if (map_click.due) {
        const float cx_screen = map_click.x - left, cy_screen = map_click.y;
        map_click.due = false;
        if (!in_band(cx_screen, cy_screen)) {
            int cx, cy;
            square(cx_screen, cy_screen, cx, cy);
            if (place(cx, cy) && map_turn(state, sub)) {
                turn(ram, state, sub);
                map_click.due = true;   // A once the weapon points that way
                return;
            }
            if (map_click.right) {
                // The unit under the cursor, as the original's B asks (801C2BFC).
                auto c = *ctx;
                c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
                load_000AB160_func_801C2BFC(ram, &c);
                const bool unit = (idle || look) && int16_t(uint32_t(c.r2)) != -1;
                if (unit) start_press(kB, polls + 1);
                followed = moves.load();
                record({{"kind", "map_info"}, {"square", {cx, cy}}, {"unit", unit}});
                return;
            }
            start_press(kA, polls + 1);
            followed = moves.load();
            if (idle) click_menu_armed = now_ms();
            record({{"kind", "map_click"}, {"square", {cx, cy}}, {"state", state}, {"sub", sub}});
            return;
        }
        record({{"kind", "map_click_edge"}, {"state", state}});
    }
    if (move && map_ring) {
        move_jump::ring_step(ram, ctx, map_ring > 0);
        map_ring = 0;
        followed = moves.load();
        return;
    }
    // The cursor follows the pointer, only when the pointer moved (§4, §5.1).
    const uint32_t moved = moves.load();
    if (usable && (moved != followed || scrolled)) {
        followed = moved;
        int cx, cy;
        square(x, y, cx, cy);
        if (place(cx, cy) && map_turn(state, sub)) turn(ram, state, sub);
    }
}

json state() {
    std::lock_guard lock(mutex);
    return {{"on", settings::mouse_controls()}, {"pointer", {pointer_x.load(), pointer_y.load()}}, {"inside", inside.load()}, {"beyond", beyond.load()}, {"covered", covered.load()},
            {"leading", leading.load()}, {"moves", moves.load()}, {"queued", queue.size()}, {"last", last_action},
            {"dragging", dragging.load()}, {"left_held", left_held.load()}, {"view_left", wide_map::view_left_now()}, {"view_extra", wide_map::extra()}};
}
}  // namespace srw64::mouse
