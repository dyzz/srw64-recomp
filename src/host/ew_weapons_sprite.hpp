#pragma once
// The host's own battle picture for the rule ew-keep-weapons (ew_weapons.hpp): サンドロックカスタム
// with its front arm straight, the firing pose its ビームマシンガン plays (docs/gameplay/rule-fixes.md
// §2.8). It exists only as the art pack's HD drawing (ew/sandrock-custom-bmg.png, 8x the stance;
// host-images in content/art/stage1-hd.json): in HD image mode with the drawing there the
// animation shows it (ew_weapons::picture_shown), else it plays the TV record as it is.
// The drawing is drawn in place of a scene's frame, so it needs one of its own: the stance's
// scene, atlas and palette (scene 2320, one frame over the whole 96x96 canvas the drawing
// covers) copied from the player's ROM to the last three resource numbers (table_window.hpp
// host_resources); the battle scene table's last row names them (ew_weapons::animation_byte).
// Until the drawing is ready its first time, the stance shows there.
#include "app/rom_import_codec.hpp"
#include "mod_tables.hpp"
#include "table_window.hpp"
#include <cstdio>
#include <span>

namespace srw64::ew_weapons::sprite {
inline constexpr const char* hd_file="ew/sandrock-custom-bmg.png";
inline constexpr unsigned scene=table_window::host_resources, atlas=scene+1, palette=scene+2;
inline constexpr uint16_t stance_scene=2320, stance_atlas=1720, stance_palette=2020;   // unit_poses row 125
inline constexpr size_t rom_resources=0xA20BD0;   // the resource table (srw64_rom.resources)

// Before mod_data's first publish (mod_tables::publish_resources keeps them in every one).
inline bool configure(std::span<const uint8_t> rom) {
    auto& r=mod_tables::host_resources();
    try {
        for(const auto& [number,from]:{std::pair{scene,stance_scene},{atlas,stance_atlas},{palette,stance_palette}})
            r[number]=app::rom_import::resource(rom,rom_resources,from).bytes;
    } catch(const std::exception& e) {
        r.erase(scene);r.erase(atlas);r.erase(palette);
        std::fprintf(stderr,"SRW64_EW_WEAPONS {\"action\":\"sprite\",\"error\":\"%s\"}\n",e.what());
        return false;
    }
    return true;
}
}
