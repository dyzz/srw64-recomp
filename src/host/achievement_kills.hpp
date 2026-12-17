#pragma once
#include "achievements.hpp"
#include "guest_memory.hpp"
#include <cstdint>

// The two achievements a memory rule can't see (docs/design/achievements-design.md §4.2):
// the kill is decided and gone within one call, and nothing in memory keeps who did it.
// 801FF63C(handle) is the shot-down step (each crew member's 801FF4E0), called once for
// every unit destroyed: by a battle (801FB460), by the spirit 自爆 (801D8110, at 801D8294,
// for a target whose HP is at most the caster's), by a MAP weapon's shot (801FE068, at
// 801FE5D4, which settles every target of the shot in one call) and by events. Around the
// two callers that matter it counts the other sides' units the player's side destroys.
namespace srw64::achievement_kills {
// Unit handles: 0x42 + slot the player's side, 0x60 the enemy's, 0x7E the third's.
inline bool players(uint32_t handle) { return handle >= 0x42 && handle < 0x60; }
inline bool others(uint32_t handle) { return handle >= 0x60 && handle < 0x7E + 30; }

inline constexpr uint32_t self_destruct_caster = 0x802277E9;   // u8, 801D8110 reads it
inline constexpr uint32_t attacker_handle = 0x8018B6E8;        // u16, participant cell 0 (801FE068
                                                               // rebuilds the table first, 801F7B74)
inline constexpr unsigned map_shot_kills = 5;

enum class Caller { none, self_destruct, map_weapon };
struct State { Caller caller = Caller::none; uint32_t by = 0; unsigned kills = 0; };
inline State& state() { static State s; return s; }

inline void begin(const uint8_t* ram, Caller caller) {
    auto& s = state();
    s.caller = caller;
    s.by = caller == Caller::self_destruct ? srw64::guest::read(ram, self_destruct_caster, 1) : 0;
    s.kills = 0;
}
// 801FF63C's handle, before the original.
inline void shot_down(const uint8_t* ram, uint32_t handle) {
    auto& s = state();
    if (s.caller == Caller::map_weapon) s.by = srw64::guest::read(ram, attacker_handle, 2);
    if (s.caller == Caller::none || !players(s.by) || !others(handle & 0xFFFF)) return;
    if (++s.kills == 1 && s.caller == Caller::self_destruct) srw64::achievements::event("self_destruct_kill");
}
inline void end() {
    auto& s = state();
    if (s.caller == Caller::map_weapon && s.kills >= map_shot_kills) srw64::achievements::event("map_weapon_five");
    s.caller = Caller::none;
}
}  // namespace srw64::achievement_kills
