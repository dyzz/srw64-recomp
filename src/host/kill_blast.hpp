#pragma once
// A unit shot down (docs/design/battle-animation-rendering.md §6.4): what the game's memory
// says of the explosion now. The kill is battle state 22; its script (hit 156 for the bosses,
// 157 and 158 for the rest) runs in the hit's block with seven actors of behaviour 80220734:
// five small fireballs (scene 4813), then a disc (4817, actor 5) and over it the sparks (4860)
// or the boss's ball (4859, five ticks later), actor 6. Both of these grow by a fixed step
// every tick, through their fade too, so a slot's scale alone tells how old the blast is:
// nothing is counted here, whatever the speed, a skipped picture or an abort. Any thread.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "guest_memory.hpp"

namespace srw64::kill_blast {
inline constexpr uint32_t kState = 0x80250000, kBlock = 0x80250400, kActors = 0x9C, kActorSize = 0x50, kCount = 7;
inline constexpr uint32_t kSlots = 0x800FFA70, kSlotSize = 0xC4, kSlotCount = 300, kBehaviour = 0x80220734;
inline constexpr uint8_t kKilled = 22;
inline constexpr int kDisc = 5, kLast = 6;       // the actors of the big blast
inline constexpr int kFadeTicks = 11;            // after the last tick at full alpha

inline float real(const uint8_t* ram, uint32_t p) {
    const uint32_t bits = guest::read(ram, p, 4);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}
inline bool battle_killing(const uint8_t* ram) { return guest::read(ram, kState, 1) == kKilled; }

// The kill's script, from the tick it starts (its actors are set up at once, each waiting for
// its own tick).
struct Script {
    bool boss = false;
    int slots[kCount]{};         // each actor's sprite slot
    bool active[kCount]{};       // it is on the screen
    float unit_scale = 1;        // the unit's own, which every actor starts from
};
inline bool script(const uint8_t* ram, Script& out) {
    if (!battle_killing(ram) || guest::read(ram, kBlock + 0x26, 1) != kCount) return false;
    for (uint32_t i = 0; i < kCount; ++i) {
        const uint32_t actor = kBlock + kActors + i * kActorSize;
        const int slot = int16_t(guest::read(ram, actor, 2));
        // +4: its registration (battle_scenes 1042 to 1045); +0x4C: its behaviour.
        const uint32_t kind = guest::read(ram, actor + 4, 2);
        const bool expected = i < 5 ? kind == 1042 : i == 5 ? kind == 1043 : kind == 1044 || kind == 1045;
        if (!expected || guest::read(ram, actor + 0x4C, 4) != kBehaviour) return false;
        out.slots[i] = slot;
        out.active[i] = slot >= 0 && slot < int(kSlotCount) && guest::read(ram, actor + 0x3C, 2) == 1;
        if (i == uint32_t(kLast)) out.boss = kind == 1044;
    }
    const int unit = int16_t(guest::read(ram, kBlock + 0x4C, 2));
    if (unit < 0 || unit >= int(kSlotCount)) return false;
    out.unit_scale = real(ram, kSlots + uint32_t(unit) * kSlotSize + 0x10);
    return out.unit_scale >= .5f && out.unit_scale <= 1.5f;
}

// The big blast's age in ticks from the script's 50th (the unit goes, the screen flashes), by
// the scale of one of its two actors; -1 when it is not one of them.
inline int age(int actor, bool boss, float scale, float unit_scale) {
    if (actor != kDisc && actor != kLast) return -1;
    const float step = actor == kDisc ? .08f : .06f, grown = (scale - unit_scale) / step;
    if (!(grown > -1 && grown < 100)) return -1;
    const int ticks = int(std::lround(grown)) - 1;
    return ticks < 0 ? -1 : ticks + (actor == kLast && boss ? 5 : 0);
}

// The last tick at full alpha for a unit of this scale: the last actor grows by 0.06 until it
// has reached 2.5 and fades from there, so a larger unit's blast is shorter.
inline int growth_end(bool boss, float unit_scale) {
    float scale = unit_scale;
    int ticks = 0;
    while (scale < 2.5f && ticks < 100) { scale += 6.f / 100.f; ++ticks; }
    return ticks - 1 + (boss ? 5 : 0);
}
// The blast's tick on the art's own time (made for one scale, with its growth ending at `end`).
inline int art_tick(int k, int growth, int end) {
    if (k > growth) return end + (k - growth);
    return growth > 0 ? int(std::lround(double(k) * end / growth)) : k;
}

// Half the width and height, in the world's units, of a sequence's picture `ticks` after its
// first: `span` is its width, the height follows the picture's own proportions.
struct Half { float x = 0, y = 0; };
inline Half picture_size(float span, float grow, int ticks, uint32_t width, uint32_t height) {
    const float x = span / 2 * std::pow(grow, float(std::max(0, ticks)));
    return {x, width ? x * float(height) / float(width) : x};
}

// What is drawn of the blast now: the last actor once it is on, the disc before.
struct Blast {
    Script script;
    int actor = 0, slot = 0, k = 0;
    float scale = 1, at[3]{};
};
inline bool blast(const uint8_t* ram, Blast& out) {
    if (!script(ram, out.script)) return false;
    out.actor = out.script.active[kLast] ? kLast : kDisc;
    if (!out.script.active[out.actor]) return false;
    out.slot = out.script.slots[out.actor];
    const uint32_t record = kSlots + uint32_t(out.slot) * kSlotSize;
    for (uint32_t i = 0; i < 3; ++i) out.at[i] = real(ram, record + 4 + 4 * i);
    out.scale = real(ram, record + 0x10);
    out.k = age(out.actor, out.script.boss, out.scale, out.script.unit_scale);
    return out.k >= 0;
}
}  // namespace srw64::kill_blast
