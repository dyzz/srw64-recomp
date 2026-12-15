#pragma once
#include "recomp.h"
// host.cpp: an overlay's bytes are being copied in (a frame hook must not switch modes then).
bool srw64_overlay_loading();

// Installed before starting guest threads. Empty callbacks preserve the original
// routines in the CPU-only and fixed-frame diagnostic hosts.
struct SRW64GameHooks {
    bool (*battle_step)(uint8_t*, recomp_context*, unsigned){};
    void (*battle_built)(uint8_t*, recomp_context*){};  // after 801D4CCC built the original confirmation
    bool (*battle_spirit_return)(uint8_t*, recomp_context*){};
    void (*presentation_step)(uint8_t*){};
    bool (*dialogue_step)(uint8_t*, recomp_context*){};
    void (*text_loaded)(uint8_t*, unsigned){};
    void (*text_drawn)(uint8_t*, uint32_t, uint32_t){};
    // The text engine's two passes wrote [begin, end): 8008DC40 (front = false: the body
    // pool, class 1 labels, numbers of types 1-6) and 8008EB5C (front: class 2 labels drawn
    // over pop-up windows, numbers of types 7+). docs/native/native-ui-text.md
    void (*ui_text_drawn)(uint8_t*, uint32_t begin, uint32_t end, bool front){};
    // 80209900 (tactical map overlay) wrote [begin, end): the damage or recovery figure a
    // map battle without animation shows, up to six 8x8 cells of resource 1159.
    void (*damage_drawn)(uint8_t*, uint32_t begin, uint32_t end){};
    // 800945D4 (tactical map and other mode 8/9 sprites) wrote [begin, end) for sprite slot/sub.
    void (*map_drawn)(uint8_t*, uint32_t begin, uint32_t end, uint32_t slot, uint32_t sub){};
    // 8009504C (sprite mode 10) wrote [begin, end): a banner through 800945D4 (map_drawn
    // already saw it), then the number beside it, up to five 8x16 cells of resource 1159.
    void (*banner_number_drawn)(uint8_t*, uint32_t begin, uint32_t end){};
    // 800945D4 is about to draw slot/sub: true when its rectangles should stretch across a
    // picture wider than 4:3 (the focus lines, layouts 610-612, behind the title and prologue).
    bool (*map_stretch)(uint8_t*, uint32_t slot, uint32_t sub){};
    // 800945D4 is about to draw slot/sub at the display list cursor `cursor` (a Gfx**):
    // the host may append commands drawn beneath it.
    void (*map_underlay)(uint8_t*, int32_t cursor, uint32_t slot, uint32_t sub){};
    // 801E2D54: the terrain panel drew the cursor cell (docs/design/tactical-map-hd-kit.md §4).
    void (*terrain_panel_drawn)(uint8_t*, uint32_t begin, uint32_t end){};
    // 801E2C5C (a map unit icon, sub 0) wrote [begin, end) for slot, after it was turned to
    // its side (unit_icon_facing.hpp).
    void (*unit_icon_drawn)(uint8_t*, uint32_t slot, uint32_t begin, uint32_t end){};
    void (*unit_shadow_drawn)(uint8_t*, uint32_t begin, uint32_t end){};
    // 800964E4 (sprite mode 7: every character portrait) wrote [begin, end) for slot/sub.
    void (*portrait_drawn)(uint8_t*, uint32_t begin, uint32_t end, uint32_t slot, uint32_t sub){};
    // 80095974 is about to draw slot/sub: true when it should also be drawn one 320-pixel
    // period to each side (the battle's wrapping sky in a picture wider than 4:3).
    bool (*background_sides)(uint8_t*, uint32_t slot, uint32_t sub){};
    // The rows of the battle's sky that wrap around to the other edge where the bands are
    // gone (positive: at the top, negative: at the bottom); 0 to draw it as it is.
    float (*background_wrap)(uint8_t*, uint32_t slot, uint32_t sub){};
    // True when an HD picture replaces the battle sky whole (native_background.cpp
    // battle_sky): the drawer runs once, without side copies or wrapped rows.
    bool (*background_whole)(uint8_t*, uint32_t slot, uint32_t sub){};
    // 80095974 (sprite modes 2 and 4: intermission backgrounds) wrote [begin, end) for slot/sub.
    // sides: it was drawn to each side as well (background_sides).
    void (*background_drawn)(uint8_t*, uint32_t begin, uint32_t end, uint32_t slot, uint32_t sub, bool sides){};
    // 80096CD8 (sprite modes 11-13, texture rectangles) or 8009761C (modes 14-16, quads) wrote
    // [begin, end) for one scene frame of slot/sub.
    void (*scene_drawn)(uint8_t*, uint32_t begin, uint32_t end, uint32_t slot, uint32_t sub, bool quads){};
    // After scene_drawn for 80096CD8: draw it again a period to each side (the title's
    // flames across a picture wider than 4:3).
    bool (*scene_sides)(uint8_t*, uint32_t begin, uint32_t end, uint32_t slot, uint32_t sub){};
    // A render node's function (a sprite drawer with slot/sub, or a callback with slot ~0u) is
    // about to write at the display list cursor `cursor` (a Gfx**). True: the host appended
    // commands placing the draw in the widened map view (wide_map.hpp) and map_space_end
    // closes them after it.
    // The frame boundary, after the original's (80085F30): the map view's width for the frame.
    void (*frame_start)(uint8_t*){};
    // The battle viewer (battle_viewer.hpp): at the frame boundary, true starts the title
    // demo battle (mode 0x1C) as the title overlay itself does; after 8009C2DC has filled the
    // demo's participant records, the viewer writes its own choices over them.
    bool (*viewer_start)(uint8_t*, int* song){};
    void (*demo_battle_filled)(uint8_t*){};
    // The battle viewer's demo battle (battle_viewer.hpp): true while one plays, when the
    // battle quote pick skips its after-a-map checks (generate_cpu.py). The pick (8022245C)
    // says whose quote it chooses (the participant record, 0 after), and a combination
    // attack's pair (80221ACC) asks for the speaking side's characters, the lead first:
    // their count, or -1 outside the demo battle (the original reads the map's slot).
    bool (*quote_demo)(uint8_t*){};
    void (*quote_pick)(uint8_t*, uint32_t record){};
    int (*quote_participants)(uint8_t*, unsigned* actors, unsigned max){};
    bool (*map_space_begin)(uint8_t*, int32_t cursor, uint32_t function, uint32_t slot, uint32_t sub){};
    void (*map_space_end)(uint8_t*, int32_t cursor){};
    void (*reset)(uint8_t*){};
    bool (*script_before)(uint8_t*, uint32_t){};
    // After a poll of the script `owner`: the status the poll returned (0x80: the event ended).
    void (*script_after)(uint8_t*, uint32_t owner, uint16_t status){};
    void (*choice)(uint8_t*){};
    // 3D44 (8009FA94) runs for the script VM context `vm`. True: the host answered the
    // choice and the original handler does not run (the naming choice, unit_name.hpp).
    bool (*choice_step)(uint8_t*, uint32_t vm){};
    // 3D5E (world-map overlay 801C517C) would open the 部隊名 page. True: it does nothing.
    bool (*unit_name_page)(uint8_t*){};
    void (*intro_step)(uint8_t*, recomp_context*){};
    void (*name_begin)(uint8_t*, unsigned){};
    bool (*name_step)(uint8_t*, recomp_context*, unsigned){};
    // The upgrade-refund rule just paid `amount` back for the player's machine `unit`.
    void (*refund)(uint8_t*, uint16_t unit, uint32_t amount){};
    // An EW swap the intermission menu made for a machine already past its cap (issue #34).
    void (*refitted)(uint8_t*, uint16_t from, uint16_t to){};
    // The リンク screen opens / steps. True: the native series page owns it, and the
    // original set-up or step does not run this time.
    bool (*link_begin)(uint8_t*){};
    bool (*link_step)(uint8_t*, recomp_context*){};
    // The インターミッション main menu builds / steps. True: the native page did it.
    // The frame callback runs at every frame boundary.
    // The ユニット改造 screens: machine list build / step (weapons: the 武器改造 list),
    // five-stat build / step, and whether the native page replaces the stat drawing.
    bool (*upgrade_list_build)(uint8_t*, recomp_context*, bool weapons){};
    bool (*upgrade_list_step)(uint8_t*, recomp_context*, void (*step)(uint8_t*, recomp_context*)){};
    bool (*upgrade_stats_build)(uint8_t*, recomp_context*){};
    bool (*upgrade_stats_step)(uint8_t*, recomp_context*){};
    bool (*upgrade_stats_view)(uint8_t*){};
    // 武器改造: the weapon list build / step and the confirm screen build / step.
    bool (*weapon_list_build)(uint8_t*, recomp_context*){};
    bool (*weapon_list_step)(uint8_t*, recomp_context*){};
    bool (*weapon_confirm_build)(uint8_t*, recomp_context*){};
    bool (*weapon_confirm_step)(uint8_t*, recomp_context*){};
    void (*upgrade_frame)(uint8_t*){};
    // 強化パーツ: screens 7 (machine list), 18 (slots and inventory), 19 (owned copies).
    bool (*parts_build)(uint8_t*, recomp_context*, unsigned screen){};
    bool (*parts_step)(uint8_t*, recomp_context*, unsigned screen, void (*step)(uint8_t*, recomp_context*)){};
    void (*parts_frame)(uint8_t*){};
    // ユニット能力／パイロット能力: screens 4 (units), 13 (unit page), 14 (weapons), 5 (pilots), 15 (pilot page).
    bool (*ability_build)(uint8_t*, recomp_context*, unsigned screen){};
    bool (*ability_step)(uint8_t*, recomp_context*, unsigned screen, void (*step)(uint8_t*, recomp_context*)){};
    void (*ability_frame)(uint8_t*){};
    // のりかえ: screens 6 (pilots), 16 (machines), 17 (confirm), 20 (fairies), 21 (fairy targets).
    bool (*swap_build)(uint8_t*, recomp_context*, unsigned screen){};
    bool (*swap_step)(uint8_t*, recomp_context*, unsigned screen, void (*step)(uint8_t*, recomp_context*)){};
    void (*swap_frame)(uint8_t*){};
    // SRAM transfers through 80090E5C (direction 1 write / 0 read, cartridge address, RDRAM
    // buffer, length); true: the host answered it and the original does not run (save_store.hpp).
    bool (*sram_transfer)(uint8_t*, unsigned direction, uint32_t cart, uint32_t buffer, uint32_t length){};
    // Autosaves (autosave.cpp): the intermission entered (801D8F74; 0 after a map, 1-2 a
    // load), each menu frame after its step (801CE19C), the tactical map's idle frame
    // before anything else (801C8B04), a map restored (800936A0; true from the suspend
    // area) and the random numbers seeded (800821B0).
    void (*intermission_enter)(uint8_t*, unsigned how){};
    void (*intermission_after_step)(uint8_t*, recomp_context*){};
    void (*turn_idle)(uint8_t*, recomp_context*){};
    void (*tactical_restored)(uint8_t*, bool from_sram){};
    void (*rng_seeded)(uint8_t*){};
    // データセーブ: screens 1 (medium choice) and 9 (slots, overwrite window, pak messages).
    bool (*save_build)(uint8_t*, recomp_context*, unsigned screen){};
    bool (*save_step)(uint8_t*, recomp_context*, unsigned screen, void (*step)(uint8_t*, recomp_context*)){};
    void (*save_frame)(uint8_t*){};
    // Title overlay screens behind the ring menu (docs/native/native-title-menus.md), by
    // SRW64TitleScreen: build and per-frame functions. True: the native page did it and
    // the original does not run this time. title_frame follows every title-overlay frame.
    bool (*title_build)(uint8_t*, recomp_context*, unsigned screen){};
    bool (*title_step)(uint8_t*, recomp_context*, unsigned screen, void (*original)(uint8_t*, recomp_context*)){};
    void (*title_frame)(uint8_t*){};
    bool (*intermission_build)(uint8_t*, recomp_context*){};
    bool (*intermission_step)(uint8_t*, recomp_context*){};
    void (*intermission_frame)(uint8_t*){};
    // Cheats (cheats.cpp): every frame, before each インターミッション menu step, and
    // after a save is restored (800927A4 and 800936A0).
    void (*cheats_frame)(uint8_t*){};
    void (*cheats_intermission)(uint8_t*, recomp_context*){};
    // Before every インターミッション menu step, after the cheats: finished hidden elements
    // of earlier playthroughs join (legacy.hpp, docs/design/new-game-plus.md).
    void (*legacy_intermission)(uint8_t*, recomp_context*){};
    void (*cheats_restored)(uint8_t*, recomp_context*){};
    // Tactical map, choosing a move destination (docs/native/move-jump.md): 801CBB04 runs
    // (state 0xC, sub-state 0); true: the host handled this frame and the original does not
    // run. 801E4760 drew the move range into the display list whose Gfx* is at `list`.
    bool (*move_select)(uint8_t*, recomp_context*){};
    void (*move_range_drawn)(uint8_t*, uint32_t list){};
    // A move range wider than the original's tables (move_range.hpp): each returns true
    // if the host did the function's work, false to run the original. move_cleared is
    // after 801C3D34; move_draw_begin true is followed by move_draw_end after 801E4760.
    bool (*move_fill)(uint8_t*, recomp_context*){};
    void (*move_cleared)(){};
    bool (*move_draw_begin)(uint8_t*){};
    void (*move_draw_end)(uint8_t*){};
    bool (*move_query)(uint8_t*, recomp_context*){};
    bool (*move_path)(uint8_t*, recomp_context*){};
    bool (*move_step)(uint8_t*, recomp_context*){};
    bool (*ai_near_unit)(uint8_t*, recomp_context*){};
    bool (*ai_near_target)(uint8_t*, recomp_context*){};
    bool (*unit_on_range)(uint8_t*, recomp_context*){};
    bool (*range_paint)(uint8_t*, recomp_context*){};
    // Tactical map idle (state 5, docs/native/enemy-cycle.md): 801C8B04 runs; true: the
    // host moved the cursor this frame and the original does not run.
    bool (*map_idle)(uint8_t*, recomp_context*){};
    // The tactical map's per-frame dispatch (801DFBD0), before the original's: the mouse
    // (mouse.hpp) puts the cursor where the pointer is and scrolls at the picture's edge.
    void (*map_dispatch_before)(uint8_t*, recomp_context*){};
    // The player ended a battle animation early (battle_animation_probe.hpp): the MOD battle
    // voice fades with the picture (music.cpp battle_aborted).
    void (*battle_aborted)(){};
};
// ロード: 801C6F3C / 801C709C medium choice, 801C7328 / 801C783C slots, 801C7A48 load window,
// 801C7C90 / 801C8074 Controller Pak message. オプション: 801C697C / 801C6B14. サウンドセレクト:
// 801C86A8 / 801C8724 (list) / 801C89E4 (EXIT); カラオケモード: 801C9888 / 801C9904 / 801C9ADC;
// 801C83D0 draws either list.
enum SRW64TitleScreen : unsigned {
    srw64_title_medium, srw64_title_slots, srw64_title_confirm, srw64_title_message, srw64_title_options,
    srw64_title_sound, srw64_title_karaoke, srw64_title_sound_exit, srw64_title_karaoke_exit, srw64_title_list_draw,
};
extern SRW64GameHooks srw64_game_hooks;
// The sound effects 8007E8A8 would play are dropped while set (the native dialogue reader
// runs 8008D748 with an A it sends itself, and plays the confirm sound for the player's press).
extern bool srw64_sound_effects_muted;
extern "C" void srw64_original_dialogue_step(uint8_t*, recomp_context*);
