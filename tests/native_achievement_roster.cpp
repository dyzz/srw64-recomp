// The host's check of four rules (src/host/achievement_roster.hpp) against the rules themselves on
// rcheevos (tests/test_achievements.py builds this with the library's rcheevos and passes the rules that
// build_list.py --reference writes). Fake RDRAM is kept twice: big-endian, as rcheevos reads it, and
// word-swapped, as the host keeps it and achievements.cpp reads it (rdram[a ^ 3]). Every frame both must
// fire the same achievements.
#include "../src/host/achievement_roster.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" {
#include "rc_runtime.h"
}

namespace roster = srw64::achievement_roster;
namespace {
std::vector<uint8_t> ram(0x800000), swapped(0x800000);
rc_runtime_t runtime;
roster::Tracker tracker;
unsigned fired_rc, frames, mismatches, positives[4];
uint32_t seed = 12345;

uint32_t next() { seed = seed * 1103515245u + 12345u; return seed >> 8; }
void w8(uint32_t a, unsigned v) { ram[a] = uint8_t(v); swapped[a ^ 3] = uint8_t(v); }
void w16(uint32_t a, unsigned v) { w8(a, v >> 8); w8(a + 1, v); }
uint32_t record(unsigned k) { return roster::units + k * roster::unit_size; }
void set_unit(unsigned k, unsigned number) { w16(record(k) + roster::unit_number, number); }
void set_levels(unsigned k, const unsigned (&v)[5]) { for (unsigned i = 0; i < 5; ++i) w8(record(k) + roster::levels + i, v[i]); }

uint32_t peek(uint32_t a, uint8_t* b, uint32_t n, void*) {
    if (a >= ram.size() || n > ram.size() - a) return 0;
    std::memcpy(b, &ram[a], n);
    return n;
}
void on_event(const rc_runtime_event_t* e) {
    if (e->type == RC_RUNTIME_EVENT_ACHIEVEMENT_TRIGGERED) fired_rc |= 1u << (e->id - 1);
}
void frame(const char* what) {
    fired_rc = 0;
    rc_runtime_do_frame(&runtime, on_event, peek, nullptr, nullptr);
    const unsigned host = tracker.step(roster::conditions([](uint32_t a) { return swapped[a ^ 3]; }));
    ++frames;
    for (unsigned i = 0; i < 4; ++i) positives[i] += host >> i & 1;
    if (host != fired_rc && ++mismatches <= 10)
        std::printf("mismatch at frame %u (%s): rules %x, host %x\n", frames, what, fired_rc, host);
}
// A fresh list load: both start waiting for a false frame.
void restart(const char* const* rules) {
    rc_runtime_destroy(&runtime);
    rc_runtime_init(&runtime);
    for (unsigned i = 0; i < 4; ++i)
        if (rc_runtime_activate_achievement(&runtime, i + 1, rules[i], nullptr, 0) != RC_OK) {
            std::printf("rule %u didn't parse\n", i + 1);
            std::exit(3);
        }
    tracker = {};
}
void empty_table() {
    for (unsigned k = 0; k < roster::unit_count; ++k) {
        for (unsigned i = 0; i < roster::unit_size; ++i) w8(record(k) + i, 0);
        set_unit(k, 0xFFFF);
    }
}
const unsigned numbers[] = {55, 54, 58, 116, 121, 125, 129, 131};
}  // namespace

int main(int argc, char** argv) {
    if (argc != 5) return 1;
    const char* const* rules = argv + 1;   // rx_trio_saved, ew_custom, upgrades_all_15, ew_custom_all
    rc_runtime_init(&runtime);

    // Each number and each level pattern in every record, after a title frame.
    for (unsigned k = 0; k < roster::unit_count; ++k) {
        for (unsigned i = 0; i < 8; ++i) {
            restart(rules); empty_table();
            w8(roster::cleared, 14); w16(roster::hero, roster::ark);
            w8(roster::mode, 7); frame("title");
            w8(roster::mode, 4); set_unit(k, numbers[i]); frame("one unit");
            for (unsigned j = 0; j < 8; ++j) if (j != i) set_unit((k + j + 1) % roster::unit_count, numbers[j]);
            frame("all units");
            set_unit(k, 256 + numbers[i]); frame("high byte");
        }
        for (unsigned m = 0; m < 32; ++m) {
            restart(rules); empty_table();
            w8(roster::mode, 7); frame("title");
            unsigned a[5], b[5];
            for (unsigned j = 0; j < 5; ++j) { a[j] = m >> j & 1 ? 15 : 14; b[j] = m >> j & 1 ? 16 : 15; }
            set_levels(k, a); set_levels((k + 1) % roster::unit_count, b);
            w8(roster::mode, 4); frame("levels");
        }
    }
    // Modes, protagonists and the scene just cleared, with every subset of the eight units.
    for (unsigned mask = 0; mask < 256; ++mask) {
        const unsigned modes[] = {7, 26, 28, 4, 36, 0x12};
        const unsigned heroes[] = {0x3DD0, roster::ark, roster::selain, 0x3DD3, 0x3DD4};
        for (unsigned h : heroes)
            for (unsigned c : {13u, 14u, 15u}) {
                restart(rules); empty_table();
                for (unsigned i = 0; i < 8; ++i)
                    if (mask >> i & 1) { set_unit(i, numbers[i]); set_unit(roster::unit_count - 1 - i, numbers[i]); }
                const unsigned full[5] = {15, 15, 15, 15, 15};
                if (mask & 1) set_levels(roster::unit_count - 1, full);
                w16(roster::hero, h); w8(roster::cleared, c);
                for (unsigned m : modes) { w8(roster::mode, m); frame("mode"); }
                w8(roster::mode, 7); frame("back to title");
                w8(roster::mode, 4); frame("play again");
            }
    }
    // Long random runs without restarting: conditions come and go, each fires once.
    for (unsigned run = 0; run < 400; ++run) {
        restart(rules); empty_table();
        for (unsigned f = 0; f < 60; ++f) {
            const unsigned modes[] = {4, 4, 4, 36, 7, 26, 28, 0x12};
            w8(roster::mode, modes[next() % 8]);
            w8(roster::cleared, 12 + next() % 4);
            w16(roster::hero, 0x3DD0 + next() % 6);
            for (unsigned n = next() % 6; n; --n) {
                const unsigned k = next() % roster::unit_count, pick = next() % 12;
                set_unit(k, pick < 8 ? numbers[pick] : pick == 8 ? 0xFFFF : pick == 9 ? 256 + numbers[next() % 8] : next() & 0xFFFF);
                unsigned v[5];
                for (unsigned i = 0; i < 5; ++i) v[i] = next() % 8 ? 15 : 14 + next() % 3;
                set_levels(k, v);
            }
            frame("random");
        }
    }
    std::printf("%u frames, %u mismatches; fired %u %u %u %u\n", frames, mismatches,
                positives[0], positives[1], positives[2], positives[3]);
    rc_runtime_destroy(&runtime);
    return mismatches ? 2 : 0;
}
