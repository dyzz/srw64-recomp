#pragma once
// A package unit's pose larger than the picture box of the pages the game draws itself (the
// map's 機体データ page, 176-302 by 8-132): the game puts the pose there one pixel for one, as
// it does in battle, so a ship drawn 240 wide ran out of the box over the page (2026-12-01, a
// player's MOD). Outside the battle animation, a slot drawing such a pose's scene is scaled
// down for the matrices (8008261C) and put back after, as battle_spread does in battle; the
// battle itself keeps the picture's own size. The host's own pages fit their pictures already
// (frontend.cpp original_side).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "battle_spread.hpp"
#include "guest_memory.hpp"

namespace srw64::page_pose_fit {
inline constexpr uint32_t kGameMode = 0x8015DA02, kBattleMode = 2;

// Each package sprite's scene with the scale it is drawn at on a page (under 1), sorted:
// mod_units.hpp page_fit, set when the packages are taken (host.cpp).
inline std::mutex mutex;
inline std::vector<std::pair<uint16_t, float>> scales;
inline void set(std::vector<std::pair<uint16_t, float>> next) {
    // SRW64_POSE_FIT_TEST=scene=scale (a ROM pose, to see the scaling without a package unit).
    if (const char* test = std::getenv("SRW64_POSE_FIT_TEST"); test && *test) {
        const std::string spec(test);
        if (const size_t eq = spec.find('='); eq != std::string::npos)
            next.push_back({uint16_t(std::strtoul(spec.c_str(), nullptr, 10)), std::strtof(spec.c_str() + eq + 1, nullptr)});
    }
    std::sort(next.begin(), next.end());
    std::lock_guard lock(mutex);
    scales = std::move(next);
}
inline float of(uint32_t scene) {
    std::lock_guard lock(mutex);
    const auto found = std::lower_bound(scales.begin(), scales.end(), std::pair<uint16_t, float>{uint16_t(scene), -1.f});
    return found != scales.end() && found->first == scene ? found->second : 1.f;
}

struct Saved { uint32_t address; uint32_t x, y; };
inline void apply(uint8_t* ram, std::vector<Saved>& saved) {
    if (guest::read(ram, kGameMode, 1) == kBattleMode) return;
    {
        std::lock_guard lock(mutex);
        if (scales.empty()) return;
    }
    using namespace battle_spread;
    for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
        const uint32_t record = kSlots + slot * kSlotSize;
        const uint32_t mode = guest::read(ram, record, 1);
        if (mode < 0xE || mode > 0x10 || !guest::read(ram, record + 1, 1)) continue;
        uint32_t sub = 0;
        for (uint32_t s = 0; s < 3 && !sub; ++s)
            if (draws_scene(ram, record + kSubs + s * kSubSize)) sub = record + kSubs + s * kSubSize;
        if (!sub) continue;
        const float scale = of(guest::read(ram, sub + 0xC, 2));
        if (!(scale < 1) || !(scale > 0)) continue;
        const uint32_t x = guest::read(ram, record + 0x10, 4), y = guest::read(ram, record + 0x14, 4);
        saved.push_back({record, x, y});
        float fx, fy;
        std::memcpy(&fx, &x, 4); std::memcpy(&fy, &y, 4);
        if (!std::isfinite(fx) || !std::isfinite(fy)) { saved.pop_back(); continue; }
        fx *= scale; fy *= scale;
        uint32_t wx, wy;
        std::memcpy(&wx, &fx, 4); std::memcpy(&wy, &fy, 4);
        guest::write32(ram, record + 0x10, wx);
        guest::write32(ram, record + 0x14, wy);
    }
}
inline void restore(uint8_t* ram, const std::vector<Saved>& saved) {
    for (const Saved& keep : saved) {
        guest::write32(ram, keep.address + 0x10, keep.x);
        guest::write32(ram, keep.address + 0x14, keep.y);
    }
}
}  // namespace srw64::page_pose_fit
