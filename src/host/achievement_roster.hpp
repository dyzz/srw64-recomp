#pragma once
#include <cstdint>

// Four achievements whose memory rules are too long for RecompLauncher's List Builder, which keeps the
// first 4000 characters of a trigger (2026-12-18): No One Left Behind, Endless Waltz, Ugly Duckling and
// Operation Meteor each read all 140 unit records. The host checks the same conditions once per frame
// and fires an event instead. The rules stay in tools/achievements/build_list.py (roster_event) as the
// reference, and tests/native_achievement_roster.cpp compares the two on rcheevos.
namespace srw64::achievement_roster {
// RDRAM offsets, as in build_list.py.
inline constexpr uint32_t mode = 0x15DA02;      // u8: 7 title, 0x1C title demo, 0x1A karaoke
inline constexpr uint32_t cleared = 0x10F5F1;   // u8: scene just cleared
inline constexpr uint32_t hero = 0x1602EE;      // u16: 0x3DD1 Ark, 0x3DD2 Selain
inline constexpr uint32_t units = 0x16A210, unit_size = 0x54, unit_count = 140;
inline constexpr uint32_t unit_number = 2;      // u16 in each record; 0xFFFF when free
inline constexpr uint32_t levels = 0x4C;        // five upgrade levels, one byte each
inline constexpr uint16_t ark = 0x3DD1, selain = 0x3DD2;
inline constexpr uint16_t trio[3] = {55, 54, 58};               // Gundam, Guncannon, Guntank
inline constexpr uint16_t ew[5] = {116, 121, 125, 129, 131};   // the five Gundam Wing Custom forms

// The event of each condition bit, as the list names them.
inline constexpr const char* events[4] = {"rx_trio_saved", "ew_custom", "upgrades_all_15", "ew_custom_all"};

// Which of the four rules hold now (bit i: events[i]). read(offset) is the guest's byte at an RDRAM offset.
template <class Read8>
unsigned conditions(const Read8& read) {
    const auto u8 = [&](uint32_t a) { return unsigned(read(a)) & 0xFF; };
    const auto u16 = [&](uint32_t a) { return u8(a) << 8 | u8(a + 1); };
    const unsigned m = u8(mode);
    if (m == 7 || m == 28 || m == 26) return 0;   // title, title demo, karaoke
    unsigned have = 0;   // bits 0-2: trio, bits 3-7: ew
    bool full = false;
    for (uint32_t k = 0; k < unit_count; ++k) {
        const uint32_t record = units + k * unit_size;
        const unsigned number = u16(record + unit_number);
        for (unsigned i = 0; i < 3; ++i) if (number == trio[i]) have |= 1u << i;
        for (unsigned i = 0; i < 5; ++i) if (number == ew[i]) have |= 8u << i;
        bool all = true;
        for (uint32_t i = 0; i < 5 && all; ++i) all = u8(record + levels + i) == 15;
        full = full || all;
    }
    const unsigned who = u16(hero);
    unsigned now = 0;
    if (u8(cleared) == 14 && who >= ark && who <= selain && (have & 7) == 7) now |= 1;
    if (have & 0xF8) now |= 2;
    if (full) now |= 4;
    if ((have & 0xF8) == 0xF8) now |= 8;
    return now;
}

// Like an rcheevos trigger: it fires only once it has been false for a frame, and then only once.
struct Tracker {
    unsigned armed = 0, fired = 0;
    // The rules that fire this frame.
    unsigned step(unsigned now) {
        const unsigned fire = armed & now & ~fired;
        fired |= fire;
        armed |= ~now & 0xFu;
        return fire;
    }
};
}  // namespace srw64::achievement_roster
