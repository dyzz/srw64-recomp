#pragma once
// The host's own battle picture for the rule ew-keep-weapons (ew_weapons.hpp): サンドロックカスタム
// with its front arm straight, the firing pose its ビームマシンガン plays (docs/gameplay/rule-fixes.md
// §2.8). The repository holds no ROM pixels: at start the host renders the machine's stance from
// the player's ROM (scene 2320 frame 0, as battle_graphics.py render_scene) and lays the drawing's
// patch over it (ew_weapons_art.hpp, tools/content/ew_weapon_art.py). The 96x96 result becomes a
// scene, an atlas and a palette as a package's sprite does (mod_sprites.hpp), at the last three
// resource numbers (table_window.hpp host_resources); the battle scene table's last row names
// them (ew_weapons::animation_byte). The HD drawing is the art pack's (ew/sandrock-custom-bmg.png,
// 8x; host-images in content/art/stage1-hd.json), drawn in its place in HD image mode.
#include "app/rom_import_codec.hpp"
#include "ew_weapons.hpp"
#include "ew_weapons_art.hpp"
#include "mod_sprites.hpp"
#include "mod_tables.hpp"
#include "table_window.hpp"
#include <cstdio>
#include <span>
#include <string>

namespace srw64::ew_weapons::sprite {
inline constexpr const char* hd_file="ew/sandrock-custom-bmg.png";
inline constexpr unsigned scene=table_window::host_resources, atlas=scene+1, palette=scene+2;
inline constexpr size_t rom_resources=0xA20BD0;   // the resource table (srw64_rom.resources)

// As mod_sprites::rgba5551, a pixel under half alpha 0.
inline uint16_t rgba5551(const uint8_t* p){return p[3]>=128?mod_sprites::rgba5551(p):0;}
// FNV-1a over the pixels as RGBA5551 (ew_weapon_art.py checksum).
inline uint32_t checksum(const std::vector<uint8_t>& rgba) {
    uint32_t h=0x811C9DC5u;
    for(size_t i=0;i+3<rgba.size();i+=4) {
        const uint16_t v=rgba5551(&rgba[i]);
        for(const uint8_t b:{uint8_t(v>>8),uint8_t(v&0xFF)})h=(h^b)*0x01000193u;
    }
    return h;
}

// The stance's first frame on its canvas (the scene's bounds over every frame), RGBA8. Empty
// string when it worked, else why not.
inline std::string stance(std::span<const uint8_t> rom,std::vector<uint8_t>& rgba) {
    namespace ri=app::rom_import;
    try {
        const auto scene_bytes=ri::resource(rom,rom_resources,art::stance_scene).bytes;
        const auto image_bytes=ri::resource(rom,rom_resources,art::stance_atlas).bytes;
        const auto palette_bytes=ri::resource(rom,rom_resources,art::stance_palette).bytes;
        const ri::Bytes s(scene_bytes),image(image_bytes),pal(palette_bytes);
        // The atlas (original_images.py decode_indexed; battle_graphics.py decode_atlas keeps the
        // colours an index can reach).
        const unsigned kind=ri::be16(image,0),aw=ri::be16(image,2),ah=ri::be16(image,4);
        const bool ci4=kind==5 || kind==14;
        if(ri::be16(pal,0)!=3)return "palette kind";
        const unsigned colours=std::min(ri::be16(pal,2)/2u,ci4?16u:256u);
        ri::slice(image,8,ci4?(size_t(aw)*ah+1)/2:size_t(aw)*ah);
        const auto expand=[](unsigned v){return uint8_t((v*510+31)/62);};   // round(v*255/31)
        const auto texel=[&](unsigned x,unsigned y,uint8_t* out) {
            const size_t n=size_t(y)*aw+x;
            const unsigned index=ci4?(image[8+n/2]>>(n&1?0:4))&15:image[8+n];
            if(index>=colours)return false;
            const unsigned v=ri::be16(pal,8+index*2);
            if(!(v&1))return false;
            out[0]=expand(v>>11&31);out[1]=expand(v>>6&31);out[2]=expand(v>>1&31);out[3]=255;
            return true;
        };
        // The scene (battle_graphics.py parse_scene): steps, the frame table, parts of 16 bytes.
        const unsigned count=ri::slice(s,0,2)[0];
        const size_t table=2+size_t(count)*2+2;
        const unsigned first=ri::be16(s,table);
        if(first<=table || (first-table)%2)return "scene frame table";
        struct Part{unsigned flags,s,t,w,h;int x,y;};
        std::vector<std::vector<Part>> frames;
        for(size_t f=0;f<(first-table)/2;++f) {
            std::vector<Part> parts;
            for(size_t at=ri::be16(s,table+f*2);;at+=16) {
                const unsigned flags=ri::be16(s,at);
                if(flags&0x8000)break;
                parts.push_back({flags,ri::be16(s,at+2),ri::be16(s,at+4),ri::slice(s,at+6,1)[0],ri::slice(s,at+7,1)[0],
                                 int16_t(ri::be16(s,at+8)),int16_t(ri::be16(s,at+10))});
            }
            frames.push_back(std::move(parts));
        }
        if(frames.empty() || frames[0].empty())return "no stance frame";
        int x0=1<<20,y0=1<<20,x1=-(1<<20),y1=-(1<<20);
        for(const auto& f:frames)for(const auto& p:f) {
            x0=std::min(x0,p.x);y0=std::min(y0,p.y);x1=std::max(x1,p.x+int(p.w));y1=std::max(y1,p.y+int(p.h));
        }
        if(x0!=-int(art::origin_x) || y0!=-int(art::origin_y) || x1-x0!=int(art::width) || y1-y0!=int(art::height))
            return "stance bounds";
        rgba.assign(size_t(art::width)*art::height*4,0);
        for(const auto& p:frames[0])
            for(unsigned py=0;py<p.h;++py)for(unsigned px=0;px<p.w;++px) {
                const unsigned sx=p.s+((p.flags&0x10)?p.w-1-px:px), sy=p.t+py;
                uint8_t c[4];
                if(sx>=aw || sy>=ah || !texel(sx,sy,c))continue;
                const size_t o=(size_t(p.y-y0+int(py))*art::width+size_t(p.x-x0+int(px)))*4;
                std::copy(c,c+4,&rgba[o]);
            }
    } catch(const std::exception& e) {
        return e.what();
    }
    if(checksum(rgba)!=art::stance_checksum)return "stance pixels differ from the patch's";
    return {};
}

// The firing pose: the stance with the drawing's patch laid over it.
inline std::string pose(std::span<const uint8_t> rom,std::vector<uint8_t>& rgba) {
    if(auto why=stance(rom,rgba);!why.empty())return why;
    for(size_t i=0;i<std::size(art::patch_at);++i)
        std::copy(&art::patch_rgba[i*4],&art::patch_rgba[i*4+4],&rgba[size_t(art::patch_at[i])*4]);
    return {};
}

// Before mod_data's first publish (mod_tables::publish_resources keeps them in every one). Without
// the picture the animation leaves out the actor that shows it (ew_weapons::picture_ready).
inline bool configure(std::span<const uint8_t> rom) {
    mod_sprites::Frame frame{art::width,art::height,{}};
    mod_sprites::Built built;
    std::string why=pose(rom,frame.rgba);
    if(why.empty())why=mod_sprites::build({frame},int(art::origin_x),int(art::origin_y),true,{{0,1}},0,built);
    if(!why.empty()) {
        std::fprintf(stderr,"SRW64_EW_WEAPONS {\"action\":\"sprite\",\"error\":\"%s\"}\n",why.c_str());
        return picture_ready()=false;
    }
    auto& r=mod_tables::host_resources();
    r[scene]=std::move(built.scene);r[atlas]=std::move(built.atlas);r[palette]=std::move(built.palette);
    std::fprintf(stderr,"SRW64_EW_WEAPONS {\"action\":\"sprite\",\"parts\":%u,\"colors\":%u}\n",built.parts,built.colors);
    return picture_ready()=true;
}
}
