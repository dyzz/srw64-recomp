#include "achievements.hpp"
#ifdef SRW64_ACHIEVEMENTS
#include "achievement_roster.hpp"
#include "app/sram.hpp"
#include "campaign.hpp"
#include "cheats.hpp"
#include "debug_server.hpp"
#include "mod_data.hpp"
#include "mod_library.hpp"
#include "rule_fixes.hpp"
#include <rl_achievements.h>
#include <cstdio>

#ifndef SRW64_VERSION
#define SRW64_VERSION "0.0.0"
#endif

namespace srw64::achievements {
namespace {
namespace sram = srw64::app::sram;
// The catalog id RecompLauncher lists the game under (tools/release/recomplauncher.json).
constexpr const char* game_id = "srw64-recomp";
constexpr uint32_t rdram_size = 8u * 1024 * 1024;
constexpr uint32_t cart_base = 0x08000000;   // SRAM as 80090E5C addresses it (save_store.cpp)
uint8_t* rdram = nullptr;
bool debug_noted = false;
unsigned cheats_noted = 0;
unsigned rules_noted = 0;
bool mods_noted = false;
unsigned mods_seen = ~0u;
srw64::mods::Version mods_game{-2, -2, -2};
srw64::achievement_roster::Tracker roster;

// Whether a package in use, or the rules file, changes the game's numbers, units or story.
// Pictures, music, voices and text change nothing a rule reads. The randomizer (rules.json)
// counts from a game that uses it on, not for being switched on.
bool mods_change_play() {
    if (!srw64::mod_data::state().rules.empty()) return true;
    for (const auto& package : srw64::mods::installed(srw64::mods::game_version())) {
        if (!package.active) continue;
        const auto& c = package.contents;
        if (c.data || c.story || c.challenge) return true;
    }
    return false;
}

// Whether this game's pilots are randomized now (its package may be off).
bool randomized() { return srw64::randomizer::game() && srw64::randomizer::offer(); }

// N64Recomp keeps RDRAM word-swapped: the byte at address A sits at rdram[A ^ 3].
uint32_t read_rdram(uint32_t address, uint8_t* buffer, uint32_t count, void*) {
    address &= 0x1FFFFFFF;   // KSEG0/KSEG1 addresses too
    if (!rdram || address >= rdram_size) return 0;
    if (address + count > rdram_size) count = rdram_size - address;
    for (uint32_t i = 0; i < count; ++i) buffer[i] = rdram[(address + i) ^ 3];
    return count;
}
}  // namespace

void start(uint8_t* ram) {
    rdram = ram;
    rl_ach_set_info(game_id, SRW64_VERSION);
    const bool connected = rl_ach_init("n64", read_rdram, nullptr) != 0;
    if (connected) std::fprintf(stderr, "SRW64_ACHIEVEMENTS connected to RecompLauncher\n");
}

void frame(uint8_t* ram) {
    if (!rdram) return;
    (void)ram;
    // The debug interface reads and writes memory and drives the game: nothing after it is Ranked.
    if (!debug_noted && srw64::debug::enabled()) { debug_noted = true; casual("debug"); }
    // A cheat switched on (cheats.hpp); each newly set switch says so once.
    if (const unsigned on = srw64::cheats::active(); on & ~cheats_noted) { cheats_noted |= on; casual("cheats"); }
    // The difficulty options of rule_fixes.hpp change the original balance on purpose. Inherited
    // recruits say so themselves when they are given (legacy.cpp), not for the option being on.
    if (const unsigned on = srw64::rules::active_fixes() & srw64::rules::difficulty & ~unsigned(srw64::rules::inherit_hidden);
        on & ~rules_noted) { rules_noted |= on; casual("rules"); }
    // Packages: looked at again whenever the set in use changes.
    if (!mods_noted) {
        const unsigned revision = srw64::mods::revision();
        const auto game = srw64::mods::game_version();
        if (revision != mods_seen || !(game == mods_game)) {
            mods_seen = revision; mods_game = game;
            if (mods_change_play()) { mods_noted = true; casual("mods"); }
        }
        if (!mods_noted && randomized()) { mods_noted = true; casual("mods"); }
    }
    // A MOD campaign borrows the original's scene numbers and its memory: the list's rules
    // would read its stages as the story's. They wait until the player is back in the game.
    if (srw64::campaign::active()) return;
    // Four rules too long for the List Builder, checked here (achievement_roster.hpp).
    const unsigned fire = roster.step(srw64::achievement_roster::conditions([](uint32_t a) { return rdram[a ^ 3]; }));
    for (unsigned i = 0; i < 4; ++i)
        if (fire >> i & 1) rl_ach_event(srw64::achievement_roster::events[i]);
    rl_ach_frame();
}

void sram_transfer(unsigned direction, uint32_t cart, uint32_t length) {
    if (direction != 0 || cart < cart_base) return;
    const uint32_t offset = cart - cart_base;
    const bool slot = length == sram::slot_size && (offset == sram::slot_offsets[0] || offset == sram::slot_offsets[1]);
    const bool suspend = length == sram::suspend_size && offset == sram::suspend_offset;
    if (slot || suspend) rl_ach_save_loaded();
}

void casual(const char* reason) { rl_ach_casual(reason); }
void event(const char* name) { rl_ach_event(name); }
}  // namespace srw64::achievements
#else
// The Switch: no launcher to tell.
namespace srw64::achievements {
void start(uint8_t*) {}
void frame(uint8_t*) {}
void sram_transfer(unsigned, uint32_t, uint32_t) {}
void casual(const char*) {}
void event(const char*) {}
}
#endif
