#pragma once
#include "json/json.hpp"
#include "../native/app/rom_import_codec.hpp"   // relative: the tests build without -Isrc/native
#include "battle_steps.hpp"
#include "mod_sprites.hpp"
#include "table_window.hpp"
#include <filesystem>
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <map>
#include <set>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// New units and weapons (docs/design/new-unit-ids.md): data/new_units.json of a package
// names its new units, weapons and battle scenes; the host gives them numbers of their own,
// past the ROM's (table_window.hpp), and lays their rows out in the table window: the
// records copied from the unit or weapon each copies, its weapon list, its animation, its
// name records. Upgrade inheritance still borrows rows of the resident tables no script
// reaches.
//
//   { "schema": "srw64.new-units.v2",
//     "sprites": { "stand": { "image": "art/battle/stand.png", "origin": [59, 90], "hd": "art/battle/stand-hd.png" } },
//     "scenes":  { "stance": [2324, 1724, 2016], "pose": "@stand" },
//     "weapons": { "cannon": { "copy": 875, "inherits_from": 875, "animation": { … } } },
//     "units":   { "final": { "copy": 224, "pose": [2324, 1724, 2016], "icon": 978, "flame": 224,
//                             "weapons": [870, 871, "@cannon"], "inherits_from": 224 } } }
//
// Elsewhere a package names them "@final" (its own) or "other.package@final".
namespace srw64::mod_units {
using json=nlohmann::json;
using Bytes=std::map<uint32_t,uint8_t>;
namespace tw=table_window;

inline constexpr const char* schema="srw64.new-units.v2";
inline constexpr const char* dancouga_package="srw64.final-dancouga";
inline constexpr unsigned old_dancouga=314;
inline constexpr std::array<std::pair<unsigned,const char*>,3> old_dancouga_weapons{{
    {1209,"sword"},{882,"cannon"},{881,"kougaken"},
}};

// Only Final Dancouga 0.1 used the shipped v1 format. Its folder and original ZIP
// feed the same definitions into the v2 tables, with the keys the new package uses.
inline bool legacy_dancouga(const std::string& package,const json& document) {
    if(package!=dancouga_package || !document.is_object() ||
        document.value("schema",json())!="srw64.new-units.v1")return false;
    const auto units=document.find("units"),weapons=document.find("weapons");
    if(units==document.end() || !units->is_object() || units->size()!=1 || !units->contains("314") ||
        weapons==document.end() || !weapons->is_object() || weapons->size()!=old_dancouga_weapons.size())return false;
    for(const auto& [old,_]:old_dancouga_weapons)
        if(!weapons->contains(std::to_string(old)))return false;
    return true;
}

inline json dancouga_definition(const json& source) {
    json document=source;
    document["schema"]=schema;
    auto& units=document["units"];
    units["final"]=std::move(units["314"]);
    units.erase("314");
    // The original ordered list includes the numeric weapon aliases resolved below.
    auto& weapons=document["weapons"];
    for(const auto& [old,name]:old_dancouga_weapons) {
        const auto number=std::to_string(old);
        weapons[name]=std::move(weapons[number]);
        weapons.erase(number);
    }
    // Its own scenes were numbers then free (1003, 1051, 1052), and its animations' actors name
    // them by number. Here those numbers are the ROM's scenes (rom_scenes 1053): the 光牙剑 drew
    // other scenes' pieces and a 1-pixel framebuffer at address 0, and crashed the Deck. They
    // name the package's own scenes, which keep those numbers as their names.
    const auto scenes=document.find("scenes");
    for(auto& weapon:weapons) {
        if(scenes==document.end() || !scenes->is_object() || !weapon.is_object())break;
        const auto animation=weapon.find("animation");
        if(animation==weapon.end() || !animation->is_object())continue;
        const auto actors=animation->find("actors");
        if(actors==animation->end() || !actors->is_array())continue;
        for(auto& actor:*actors) {
            const auto scene=actor.is_object()?actor.find("scene"):actor.end();
            if(scene==actor.end() || !scene->is_number_integer())continue;
            const auto number=std::to_string(scene->get<int64_t>());
            if(scenes->contains(number))*scene="@"+number;
        }
    }
    return document;
}
inline constexpr uint32_t resident(uint32_t ram){return ram-0x80076610+0x1000;}
inline constexpr uint32_t unit_record_size=0x24, weapon_record_size=0x10, battle_row=14, list_row=12;
inline constexpr unsigned battle_units_with_rows=354;   // the units whose battle record is their own
inline constexpr uint32_t animation_window=0x3C0;        // an animation record is read as 0x3C0 bytes
// Upgrade inheritance (docs/gameplay/upgrade-inheritance.md): the predecessor table, (new, old)
// u16 pairs, 30 read by 800AA814; row 7 (128 <- 127) is one no script reaches, which the host
// fills for a package's new unit just before it answers the lookup with that row.
inline constexpr uint32_t predecessor_table=0x800CA3A0, predecessor_rows=30, borrowed_predecessor_row=7;
// Text table 0 (8008C510): u32 count, then (offset, size) per record from the table's start.
inline constexpr uint32_t text_table=0x01A34980;

// --- Numbers -----------------------------------------------------------------------------

// A name in new_units.json: lower-case letters, digits, '-', '_' and '.'.
inline bool valid_name(const std::string& name) {
    return !name.empty() && name.size()<=40 && std::all_of(name.begin(),name.end(),[](char c){
        return (c>='a' && c<='z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.';});
}
inline uint32_t fnv1a(const std::string& text) {
    uint32_t h=2166136261u;
    for(const unsigned char c:text){h^=c;h*=16777619u;}
    return h;
}
// "package@name" -> number, for the units and the weapons of every active package.
struct Numbers {
    std::map<std::string,unsigned> units,weapons,pilots;
    std::map<unsigned,std::string> unit_keys,weapon_keys,pilot_keys;   // the reverse
    bool legacy_dancouga{};
};
// Each name's number comes from its key's hash, the next free one on a clash, the keys taken
// in the order of their hashes: the same packages give the same numbers on any machine, in
// any order, and a package added later moves another's only when they clash.
inline void place(const std::vector<std::string>& keys,unsigned first,unsigned last,
                  std::map<std::string,unsigned>& out,std::map<unsigned,std::string>& reverse) {
    std::vector<std::pair<uint32_t,std::string>> order;
    for(const auto& k:keys)order.emplace_back(fnv1a(k),k);
    std::sort(order.begin(),order.end());
    const unsigned span=last-first+1;
    for(const auto& [h,k]:order) {
        if(out.count(k))continue;
        for(unsigned step=0;step<span;++step) {
            const unsigned n=first+(h+step)%span;
            if(reverse.count(n))continue;
            out[k]=n;reverse[n]=k;break;
        }
    }
}
// The packages' new_units.json documents (package id, document), bottom first.
inline Numbers assign(const std::vector<std::pair<std::string,json>>& documents) {
    std::vector<std::string> units,weapons,pilots;
    Numbers n;
    for(const auto& [id,document]:documents) {
        if(!document.is_object())continue;
        if(legacy_dancouga(id,document)) {
            n.legacy_dancouga=true;
            units.push_back(id+"@final");
            for(const auto& [_,name]:old_dancouga_weapons)weapons.push_back(id+"@"+name);
            continue;
        }
        for(const auto& [part,list]:{std::pair<const char*,std::vector<std::string>*>{"units",&units},{"weapons",&weapons},{"pilots",&pilots}}) {
            const auto found=document.find(part);
            if(found==document.end() || !found->is_object())continue;
            for(const auto& [name,_]:found->items())if(valid_name(name))list->push_back(id+"@"+name);
        }
    }
    place(units,tw::first_new_unit,tw::last_new_unit,n.units,n.unit_keys);
    place(weapons,tw::first_new_weapon,tw::last_new_weapon,n.weapons,n.weapon_keys);
    place(pilots,tw::first_new_pilot,tw::last_new_pilot,n.pilots,n.pilot_keys);
    return n;
}
// A unit or weapon as a package writes it: the ROM's number, "@name" (its own) or
// "package@name". Nothing when it names no such thing.
enum class Of { unit, weapon, pilot };
inline std::optional<unsigned> resolve(const json& value,const std::string& package,const Numbers& numbers,Of of) {
    const unsigned rom=of==Of::unit?tw::rom_units:of==Of::weapon?tw::rom_weapons:tw::rom_pilots;
    const auto& table=of==Of::unit?numbers.units:of==Of::weapon?numbers.weapons:numbers.pilots;
    const auto numeric=[&](int64_t v)->std::optional<unsigned> {
        const char* alias=nullptr;
        if(numbers.legacy_dancouga && package==dancouga_package) {
            if(of==Of::unit && v==old_dancouga)alias="final";
            if(of==Of::weapon)
                for(const auto& [old,name]:old_dancouga_weapons)
                    if(v==old)alias=name;
        }
        if(alias) {
            const auto found=table.find(package+"@"+alias);
            return found==table.end()?std::nullopt:std::optional<unsigned>(found->second);
        }
        return v>=0 && v<int64_t(rom)?std::optional<unsigned>(unsigned(v)):std::nullopt;
    };
    if(value.is_number_integer()) {
        return numeric(value.get<int64_t>());
    }
    if(!value.is_string())return std::nullopt;
    const auto text=value.get<std::string>();
    const auto at=text.find('@');
    if(at==std::string::npos) {   // a number written as a string, as JSON keys are
        if(text.empty() || text.size()>4 || !std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';}) || (text.size()>1 && text[0]=='0'))return std::nullopt;
        return numeric(std::stoul(text));
    }
    const std::string key=(at==0?package:text.substr(0,at))+"@"+text.substr(at+1);
    const auto found=table.find(key);
    return found==table.end()?std::nullopt:std::optional<unsigned>(found->second);
}

// --- The bytes ---------------------------------------------------------------------------

// A byte as the game would read it with `over` (these packages' bytes) on the ROM: the table
// window reads its rows (table_window.hpp).
inline uint8_t read_byte(const Bytes& over,std::span<const uint8_t> rom,uint32_t at) {
    const auto plain=[&](uint32_t a)->uint8_t{
        if(const auto f=over.find(a);f!=over.end())return f->second;
        return a<rom.size()?rom[a]:0;
    };
    if(const auto f=over.find(at);f!=over.end())return f->second;
    if(tw::inside(at))return tw::window_byte(at,plain,[](uint16_t,uint32_t&,uint32_t&){return false;});
    return plain(at);
}

// A package's sprite (mod_sprites.hpp) as the game draws it: its three resource numbers, and
// the files the host draws in its place (HD) or shows on its own pages.
struct Sprite {
    std::string key;                       // "package@name"
    uint16_t scene=0, atlas=0, palette=0;
    // "around": copies of the scene in the resource numbers before and after its own. An
    // actor's scene (+0x2C) is a resource number, and some routines move it to the one next to
    // it (801C5700 with +k: the beam, 118, to +1 and +2, its ROM scenes 3559 and 3560); a
    // picture in their place has to be there too, or the atlas after it is read as a scene.
    uint8_t before=0, after=0;
    unsigned frames=0, width=0, height=0;  // the first frame's size
    std::filesystem::path picture;         // the first frame's PNG
    std::vector<std::filesystem::path> hd; // per frame, empty when none
    // What the wide battle spread does with it (battle_spread.hpp), by the rule its ROM scenes
    // are sorted with (battle_spread_scenes.py): 1 a beam, 2 a backdrop, 0 moved only.
    uint8_t spread=0;
    // The scale it is drawn at on the pages the game draws itself (page_pose_fit.hpp): under 1
    // when its opaque part does not fit the picture box there.
    float page_scale=1;
};
// The scale for a pose whose opaque part reaches left, right, up and down of its origin (the
// feet), on the pages the game draws itself: their picture box (176-302 by 8-132) less its
// frame and the name plate under it. The pose stands on its origin, so its height counts from
// there up, and its width is centred on the origin by the larger side (page_pose_fit.hpp).
inline float page_fit(int left,int right,int up,int down) {
    const float width=2.f*float(std::max(left,right)),height=float(up+std::max(down,0));
    if(!(width>0) || !(height>0))return 1;
    return std::min({1.f,120.f/width,108.f/height});
}
// A sprite as the host's pages show a unit's pose (battle_assets.py's entries): the first
// frame's PNG at its own size, and the HD one when there is.
inline json art(const Sprite& s) {
    json a={{"path",s.picture.string()},{"width",s.width},{"height",s.height},{"facing","left"},{"frame",0}};
    if(!s.hd.empty())a["hd"]=s.hd.front().string();
    return a;
}
// What the packages so far have taken, so a later package or file does not reuse it.
struct Taken {
    unsigned resource_next=tw::rom_resources;
    std::map<unsigned,std::vector<uint8_t>> resources;   // resource number -> its decoded bytes
    std::map<std::string,Sprite> sprites;                // "package@name" -> the sprite
    uint32_t list_next=tw::base(tw::weapon_lists)+tw::lists_copy+(tw::lists_rom_end-tw::layouts[tw::weapon_lists].rom);
    uint32_t animation_next=tw::base(tw::anim_records);
    unsigned scene_next=tw::rom_scenes;
    std::map<unsigned,unsigned> predecessors;                          // a new unit -> the unit it inherits from
    std::map<unsigned,std::vector<std::pair<unsigned,unsigned>>> carries;   // a new unit -> its weapons' (new, old)
    std::map<unsigned,std::vector<unsigned>> crews;                    // a new unit -> its pilots, the main one first
    // A new unit combined from parts (mod_combine.hpp): its parts in order, and the ROM's
    // combined units whose map 合体 it takes over when its other parts join in.
    struct Combine { std::vector<unsigned> parts,over; };
    std::map<unsigned,Combine> combines;
    std::map<unsigned,int> works;            // a new unit -> its work in the Library (text 60 + it)
    // Form families (mod_forms.hpp): the base form -> every form of the family, the base first.
    std::map<unsigned,std::vector<unsigned>> forms;
    // A new weapon that is a combination attack (mod_combos.hpp): the units taking part (any of
    // them with the weapon in its list leads), each one's component weapon, the multiplier
    // of their average power, and the pilot pairings of which one must be present.
    struct Combination { std::vector<unsigned> units,parts; float multiplier=1.5f; std::vector<std::vector<unsigned>> pilots; };
    std::map<unsigned,Combination> combinations;
    // New characters (docs/design/unit-mod-kit.md §5.4): the character each copies (its records,
    // portrait, song, names) and the one whose battle quotes it speaks.
    std::map<unsigned,unsigned> pilot_copies,voices;
    // A new character's own portrait: its two resources (CI8 96x96 image, 64-colour palette),
    // the package's pictures, and the FNV-1a 64 digests of the index and palette data the
    // draw points at, by which the HD picture replaces it (native_portrait.cpp).
    struct Portrait { unsigned image=0, palette=0; std::filesystem::path pixels, hd; uint64_t pixel_digest=0, palette_digest=0; };
    std::map<unsigned,Portrait> portraits;
    // Love / friendship rows a package adds (holder, partner), and the original character a new
    // one counts as in combination attacks' pilot checks (mod_pilots.hpp).
    std::vector<std::pair<unsigned,unsigned>> loves;
    std::map<unsigned,unsigned> combo_as;
    std::map<std::string,unsigned> scenes;   // "package@name" -> battle scene registry number
    std::map<std::string,std::string> scene_sprites;   // "package@name" scene -> its "package@sprite"
    // A recoloured original scene's own palette resource -> the ROM palette it was made from,
    // by which the HD picture of the original is found and recoloured (native_sprite.cpp).
    std::map<unsigned,unsigned> palette_sources;
    std::map<unsigned,unsigned> copies;      // a new unit -> the unit it copies
    std::map<unsigned,unsigned> weapon_copies;
    std::map<uint16_t,std::pair<uint32_t,uint32_t>> names;   // private text id -> source record (ROM address, size)
};

template<class T,size_t N> bool listed(const T (&list)[N],unsigned value) {
    for(const auto x:list)if(x==value)return true;
    return false;
}
// The flame behind a unit as it comes on in battle (801C4160): its scene is the unit's
// battle record +0xA (801C30D0(unit, 5); 0 none), one of 65 scenes of the same two frames
// of atlas 3141, each placing them at its own unit's nozzle. The frames are cut flat on the
// side towards the unit, which the unit's own body hides (2026-12-01, a player's package:
// a new pose kept its copy's flame, and the flat side stood out past the new picture). The
// code picks the atlas and palette by unit number: 207-209 a palette of their own, 242-258,
// 320 and 344 atlas 3143; a new number gets the common pair, so their flames are not lent.
inline constexpr uint32_t flame_field=0xA;
inline bool own_flame_art(unsigned unit) {
    return (unit>=207 && unit<=209) || (unit>=242 && unit<=258) || unit==320 || unit==344;
}
inline bool integer(const json& v,int64_t low,int64_t high) {
    return v.is_number_integer() && v.get<int64_t>()>=low && v.get<int64_t>()<=high;
}

// A sprite's file, inside the package's folder (or its .srw64mod, read as a folder: file_source.hpp).
inline std::optional<std::filesystem::path> inside(const std::filesystem::path& folder,const json& value) {
    if(!value.is_string())return std::nullopt;
    const std::filesystem::path relative=value.get<std::string>();
    if(relative.empty() || relative.is_absolute())return std::nullopt;
    for(const auto& piece:relative)if(piece==".." || piece==".")return std::nullopt;
    return folder/relative;
}
// The "sprites" of one package: PNGs into resources (mod_sprites.hpp build).
inline constexpr int max_around=32;
inline std::string sprites(const json& part,const std::string& package,const std::filesystem::path& folder,Taken& t) {
    if(!part.is_object())return "sprites 要是对象";
    for(const auto& [name,entry]:part.items()) {
        const std::string where="sprites."+name;
        if(!valid_name(name))return where+"：名字只能用小写字母、数字和 - _ .";
        if(!entry.is_object())return where+"：要是对象";
        for(const auto& [field,_]:entry.items())
            if(field!="image" && field!="frames" && field!="origin" && field!="mirror" && field!="ticks" && field!="loop" && field!="hd" && field!="around")
                return where+"：未知字段 "+field+"（image、frames、origin、mirror、ticks、loop、hd、around）";
        json files=entry.contains("frames")?entry["frames"]:json::array({entry.value("image",json())});
        if(entry.contains("frames") && entry.contains("image"))return where+"：image 和 frames 只写一个";
        if(!files.is_array() || files.empty() || files.size()>64)return where+"：image 要是一张 PNG，frames 要是 1–64 张";
        std::vector<mod_sprites::Frame> frames;
        Sprite sprite;sprite.key=package+"@"+name;
        for(const auto& f:files) {
            const auto file=inside(folder,f);
            if(!file)return where+"：图片要写包里的相对路径";
            std::string why;
            auto frame=mod_sprites::load(*file,why);
            if(!why.empty())return where+"："+why;
            if(sprite.picture.empty()){sprite.picture=*file;sprite.width=frame.width;sprite.height=frame.height;}
            frames.push_back(std::move(frame));
        }
        const auto& origin=entry.value("origin",json());
        if(!origin.is_array() || origin.size()!=2 || !integer(origin[0],-2048,2048) || !integer(origin[1],-2048,2048))
            return where+".origin：要写 [x, y]：图里哪个像素是场景原点（站姿是脚下中间）";
        const bool mirror=entry.value("mirror",true);
        std::vector<mod_sprites::Step> steps;
        const json ticks=entry.value("ticks",json::array());
        if(!ticks.is_array() || (!ticks.empty() && ticks.size()!=frames.size()))return where+".ticks：要每张图一个拍数";
        for(size_t k=0;k<frames.size();++k) {
            const json tick=ticks.empty()?json(1):ticks[k];
            if(!integer(tick,1,255))return where+".ticks：拍数要是 1–255";
            steps.push_back({unsigned(k),tick.get<unsigned>()});
        }
        const json loop=entry.value("loop",json(0));
        if(!integer(loop,0,int64_t(steps.size())-1))return where+".loop：要是 0 到图数减 1";
        // The HD frames' transparency decides which see-through tiles still need a part
        // (mod_sprites.hpp build); one that does not read is checked below as before.
        std::vector<mod_sprites::Frame> hd_frames;
        if(entry.contains("hd")) {
            const json hd=entry["hd"].is_array()?entry["hd"]:json::array({entry["hd"]});
            for(const auto& h:hd) {
                std::string why;
                const auto file=inside(folder,h);
                hd_frames.push_back(file && presentation::file_exists(*file)?mod_sprites::load(*file,why):mod_sprites::Frame{});
            }
        }
        mod_sprites::Built built;
        if(auto why=mod_sprites::build(frames,origin[0].get<int>(),origin[1].get<int>(),mirror,steps,loop.get<unsigned>(),built,
                                       hd_frames.size()==frames.size()?&hd_frames:nullptr);!why.empty())
            return where+"："+why;
        {
            // The scene's extent over all frames, from its origin, as battle_spread_scenes.py
            // measures the ROM's: a package's beam reached only the original's edge in a wide
            // picture, not being in the ROM's list (2026-12-01, a player's ship).
            int x0=0,x1=0,y0=0,y1=0;bool any=false;
            for(const auto& f:frames) {
                const int l=-origin[0].get<int>(),r=int(f.width)-origin[0].get<int>(),t=-origin[1].get<int>(),b=int(f.height)-origin[1].get<int>();
                if(!any){x0=l;x1=r;y0=t;y1=b;any=true;}else{x0=std::min(x0,l);x1=std::max(x1,r);y0=std::min(y0,t);y1=std::max(y1,b);}
            }
            const double left=std::max(0,-x0),right=std::max(0,x1),width=x1-x0,height=y1-y0;
            if(std::min(left,right)>=120 && height>=170)sprite.spread=2;
            else if(width>=96 && std::min(left,right)<=0.25*std::max(left,right) && (width>=2*height || width>=160))sprite.spread=1;
        }
        {
            // Its opaque part around the origin, over all frames, for the pages' picture box.
            int left=0,right=0,up=0,down=0;
            for(const auto& f:frames)
                for(unsigned y=0;y<f.height;++y)for(unsigned x=0;x<f.width;++x)
                    if(f.rgba[(size_t(y)*f.width+x)*4+3]>=128) {
                        const int dx=int(x)-origin[0].get<int>(),dy=int(y)-origin[1].get<int>();
                        left=std::max(left,-dx);right=std::max(right,dx+1);up=std::max(up,-dy);down=std::max(down,dy+1);
                    }
            sprite.page_scale=page_fit(left,right,up,down);
        }
        const json around=entry.value("around",json::array({0,0}));
        if(!around.is_array() || around.size()!=2 || !integer(around[0],0,max_around) || !integer(around[1],0,max_around))
            return where+".around：要写 [前, 后]：自己的场景前后还要几份（0–"+std::to_string(max_around)+"）";
        sprite.before=around[0].get<uint8_t>();sprite.after=around[1].get<uint8_t>();
        const unsigned scenes=1u+sprite.before+sprite.after;
        if(t.resource_next+scenes+2>tw::host_resources)return where+"：资源号用完了";
        sprite.scene=uint16_t(t.resource_next+sprite.before);
        sprite.atlas=uint16_t(t.resource_next+scenes);sprite.palette=uint16_t(t.resource_next+scenes+1);
        sprite.frames=built.frames;
        for(unsigned k=0;k<scenes;++k)t.resources[t.resource_next+k]=built.scene;
        t.resources[sprite.atlas]=std::move(built.atlas);t.resources[sprite.palette]=std::move(built.palette);
        t.resource_next+=scenes+2;
        if(entry.contains("hd")) {
            const json hd=entry["hd"].is_array()?entry["hd"]:json::array({entry["hd"]});
            if(hd.size()!=frames.size())return where+".hd：要每张图一张 HD 图";
            for(const auto& h:hd) {
                const auto file=inside(folder,h);
                if(!file || !presentation::file_exists(*file))return where+".hd：找不到 "+h.dump();
                sprite.hd.push_back(*file);
            }
        }
        t.sprites[sprite.key]=std::move(sprite);
    }
    return {};
}

// A recoloured original scene ("scenes.<name>": {"recolor": row, "colors": {"index": "#rrggbb"}}):
// the ROM row's scene and atlas with a palette of the package's own, the ROM palette with those
// entries changed (each keeps its transparency bit). Same length as the original, so whatever
// a routine does with the scene (the steps to the resources next to it included) still holds.
inline constexpr uint32_t rom_resource_table=0x00A20BD0;
inline std::string recolor(const json& value,const std::string& where,std::span<const uint8_t> rom,
                           const std::function<uint8_t(uint32_t)>& at,Taken& t,std::optional<std::array<unsigned,3>>& picture) {
    for(const auto& [field,_]:value.items())
        if(field!="recolor" && field!="colors")return where+"：未知字段 "+field+"（recolor、colors）";
    if(!integer(value.value("recolor",json()),0,tw::rom_scenes-1))return where+".recolor：要是原版战斗场景号（0–"+std::to_string(tw::rom_scenes-1)+"）";
    const unsigned row=value["recolor"].get<unsigned>();
    const uint32_t r=tw::row(tw::scenes,row);
    const auto u16=[&](uint32_t a){return unsigned(at(a))<<8|at(a+1);};
    const unsigned scene=u16(r),atlas=u16(r+2),palette=u16(r+4);
    if(!palette || palette>=tw::rom_resources)return where+".recolor：这个场景没有原版调色板";
    std::vector<uint8_t> bytes;
    try{bytes=srw64::app::rom_import::resource(rom,rom_resource_table,palette).bytes;}
    catch(const std::exception&){return where+".recolor：读不出原版调色板 "+std::to_string(palette);}
    if(bytes.size()<10 || (bytes[0]<<8|bytes[1])!=3)return where+".recolor：原版调色板 "+std::to_string(palette)+" 不是调色板";
    const size_t count=std::min<size_t>({256,size_t(bytes[2]<<8|bytes[3])/2,(bytes.size()-8)/2});
    const json& colors=value.value("colors",json::object());
    if(!colors.is_object() || colors.empty())return where+".colors：要写 {\"格号\": \"#rrggbb\"}，至少一格";
    for(const auto& [key,c]:colors.items()) {
        size_t index=0;
        if(key.empty() || key.size()>3 || key.find_first_not_of("0123456789")!=std::string::npos || (index=std::stoul(key))>=count)
            return where+".colors："+key+" 不是这张调色板的格号（0–"+std::to_string(count-1)+"）";
        const std::string text=c.is_string()?c.get<std::string>():"";
        if(text.size()!=7 || text[0]!='#' || text.find_first_not_of("0123456789abcdefABCDEF",1)!=std::string::npos)
            return where+".colors."+key+"：颜色要写 #rrggbb";
        const unsigned rgb=unsigned(std::stoul(text.substr(1),nullptr,16));
        const uint8_t* old=bytes.data()+8+2*index;
        const unsigned v=((rgb>>19&31)<<11)|((rgb>>11&31)<<6)|((rgb>>3&31)<<1)|(old[1]&1u);
        bytes[8+2*index]=uint8_t(v>>8);bytes[9+2*index]=uint8_t(v);
    }
    if(t.resource_next+1>tw::host_resources)return where+"：资源号用完了";
    const unsigned own=t.resource_next++;
    t.resources[own]=std::move(bytes);
    t.palette_sources[own]=palette;
    picture=std::array<unsigned,3>{scene,atlas,own};
    return {};
}

// One package's file into bytes, all or nothing; `below` is what earlier files and packages
// wrote; `folder` is the package's, where its sprites' PNGs are.
inline std::string parse(const json& source,const std::string& package,const Numbers& numbers,
                         std::span<const uint8_t> rom,const Bytes& below,Bytes& out,Taken& taken,
                         const std::filesystem::path& folder={}) {
    const auto converted=legacy_dancouga(package,source)?dancouga_definition(source):json();
    const auto& document=converted.is_null()?source:converted;
    if(!document.is_object())return "顶层要是对象";
    if(document.value("schema","")!=schema)return std::string("schema 要是 ")+schema;
    for(const auto& [key,_]:document.items())
        if(key!="schema" && key!="units" && key!="weapons" && key!="scenes" && key!="sprites" && key!="pilots")
            return "未知分区 "+key+"（sprites、units、weapons、scenes、pilots）";
    Bytes bytes;
    Taken t=taken;
    Bytes view=below;   // below, then this file's bytes as they come
    // A copy of another of this file's new units or weapons starts from the original that
    // one copies: entries are built in name order, so the one named may not be built yet.
    // Its own number changes (data/*.json "@name" rows) are its own, not the copy's.
    const auto rooted=[&](const json& part,json value)->json{
        for(int hop=0;hop<16 && value.is_string();++hop) {
            std::string text=value.get<std::string>();
            if(text.rfind(package+"@",0)==0)text=text.substr(package.size());
            if(text.size()<2 || text[0]!='@' || !part.is_object())break;
            const auto found=part.find(text.substr(1));
            if(found==part.end() || !found->is_object() || !found->contains("copy"))break;
            value=(*found)["copy"];
        }
        return value;
    };
    const auto at=[&](uint32_t a){return read_byte(view,rom,a);};
    const auto u16=[&](uint32_t a){return unsigned(at(a))<<8|at(a+1);};
    const auto u32=[&](uint32_t a){return uint32_t(u16(a))<<16|u16(a+2);};
    const auto put8=[&](uint32_t a,unsigned v){bytes[a]=uint8_t(v);view[a]=uint8_t(v);};
    const auto put16=[&](uint32_t a,unsigned v){put8(a,v>>8);put8(a+1,v&255);};
    const auto put32=[&](uint32_t a,uint32_t v){put16(a,v>>16);put16(a+2,v&0xFFFF);};
    const auto copy=[&](uint32_t to,uint32_t from,uint32_t size){
        std::vector<uint8_t> row(size);
        for(uint32_t i=0;i<size;++i)row[i]=at(from+i);
        for(uint32_t i=0;i<size;++i)put8(to+i,row[i]);
    };
    // A text record of table 0: where it is and how long.
    const auto record=[&](uint16_t id){
        const uint32_t entry=text_table+4+uint32_t(id)*8;
        return std::pair<uint32_t,uint32_t>(text_table+u32(entry),u32(entry+4));
    };
    // The weapons a unit's list gives it (rows naming the unit among their forms).
    const auto carried=[&](unsigned unit) {
        std::vector<unsigned> list;
        const uint32_t lists=tw::base(tw::weapon_lists);
        for(uint32_t row=lists+u32(lists+unit*4),k=0;u16(row)!=0xFFFF && k<64;row+=list_row,++k)
            for(unsigned f=1;f<6;++f)if(u16(row+f*2)==unit){list.push_back(u16(row));break;}
        return list;
    };
    const auto own=[&](const std::string& name){return package+"@"+name;};
    if(document.contains("sprites"))
        if(auto why=sprites(document["sprites"],package,folder,t);!why.empty())return why;
    // A picture: [scene, atlas, palette] resource numbers, or "@sprite" (a package's sprite).
    const auto triple=[&](const json& v)->std::optional<std::array<unsigned,3>>{
        if(v.is_array() && v.size()==3 && integer(v[0],1,0xFFFF) && integer(v[1],1,0xFFFF) && integer(v[2],1,0xFFFF))
            return std::array<unsigned,3>{v[0].get<unsigned>(),v[1].get<unsigned>(),v[2].get<unsigned>()};
        if(!v.is_string())return std::nullopt;
        const auto text=v.get<std::string>();
        const auto a=text.find('@');
        if(a==std::string::npos)return std::nullopt;
        const auto found=t.sprites.find((a==0?package:text.substr(0,a))+"@"+text.substr(a+1));
        if(found==t.sprites.end())return std::nullopt;
        return std::array<unsigned,3>{found->second.scene,found->second.atlas,found->second.palette};
    };

    // Scenes first: animations name them.
    const auto& scene_part=document.value("scenes",json::object());
    if(!scene_part.is_object())return "scenes 要是对象";
    for(const auto& [name,value]:scene_part.items()) {
        const std::string where="scenes."+name;
        if(!valid_name(name))return where+"：名字只能用小写字母、数字和 - _ .";
        auto picture=triple(value);
        if(value.is_object()) {
            if(auto why=recolor(value,where,rom,at,t,picture);!why.empty())return why;
        }
        if(!picture)return where+"：要是 [场景, 图集, 调色板] 三个资源号、@图片名（sprites 里的），或 {\"recolor\": 场景号, \"colors\": {…}}";
        if(t.scene_next>=tw::host_scenes)return where+"：战斗场景总表的空位用完了";
        const unsigned n=t.scene_next++;
        t.scenes[own(name)]=n;
        if(value.is_string()) {
            const auto text=value.get<std::string>();
            const auto a=text.find('@');
            t.scene_sprites[own(name)]=(a==0?package:text.substr(0,a))+"@"+text.substr(a+1);
        }
        for(unsigned k=0;k<3;++k)put16(tw::row(tw::scenes,n)+k*2,(*picture)[k]);
    }
    const auto scene_of=[&](const json& v)->std::optional<unsigned>{
        if(integer(v,0,tw::rom_scenes-1))return v.get<unsigned>();
        if(!v.is_string())return std::nullopt;
        const auto text=v.get<std::string>();
        const auto a=text.find('@');
        if(a==std::string::npos)return std::nullopt;
        const auto found=t.scenes.find((a==0?package:text.substr(0,a))+"@"+text.substr(a+1));
        return found==t.scenes.end()?std::nullopt:std::optional<unsigned>(found->second);
    };

    // Weapons.
    const auto& weapon_part=document.value("weapons",json::object());
    if(!weapon_part.is_object())return "weapons 要是对象";
    std::map<unsigned,unsigned> weapon_inherits;   // new weapon -> the old one its upgrades come from
    for(const auto& [name,entry]:weapon_part.items()) {
        const std::string where="weapons."+name;
        if(!valid_name(name))return where+"：名字只能用小写字母、数字和 - _ .";
        const auto number=numbers.weapons.find(own(name));
        if(number==numbers.weapons.end())return where+"：新武器的编号用完了";
        const unsigned n=number->second;
        if(!entry.is_object())return where+"：要是对象";
        for(const auto& [field,_]:entry.items())
            if(field!="copy" && field!="animation" && field!="inherits_from" && field!="combination")return where+"：未知字段 "+field+"（copy、animation、inherits_from、combination）";
        const auto source=resolve(rooted(weapon_part,entry.value("copy",json())),package,numbers,Of::weapon);
        if(!source || *source==n)return where+".copy：要写照抄的武器（原版武器号或 @名字）";
        t.weapon_copies[n]=*source;
        copy(tw::row(tw::weapons,n),tw::row(tw::weapons,*source),weapon_record_size);
        copy(tw::row(tw::battle_weapons,n),tw::row(tw::battle_weapons,*source),battle_row);   // [0] keeps the source's quotes
        // The name records copy the source's, which the host shows its own way (mod_names).
        for(const auto kind:{tw::NameKind::weapon,tw::NameKind::weapon_menu}) {
            const uint16_t mine=tw::name_record(kind,n),theirs=tw::name_record(kind,*source);
            if(const auto inherited=t.names.find(theirs);inherited!=t.names.end())t.names[mine]=inherited->second;
            else t.names[mine]=record(theirs);
        }
        if(entry.contains("inherits_from")) {
            const auto from=resolve(entry["inherits_from"],package,numbers,Of::weapon);
            if(!from)return where+".inherits_from：要是武器号或 @名字";
            weapon_inherits[n]=*from;
        }
        if(entry.contains("combination")) {
            const auto& c=entry["combination"];
            const std::string why=where+".combination：要写 {\"units\": [2–5 台], \"parts\": [每台的组成武器], \"multiplier\": 倍率}";
            if(!c.is_object())return why;
            for(const auto& [k,_]:c.items())if(k!="units" && k!="parts" && k!="multiplier" && k!="pilots")return why;
            if(!c.contains("units") || !c["units"].is_array() || c["units"].size()<2 || c["units"].size()>5)return why;
            if(!c.contains("parts") || !c["parts"].is_array() || c["parts"].size()!=c["units"].size())return where+".combination.parts：每台参加机体写一件组成武器，顺序和 units 一样";
            Taken::Combination combination;
            for(const auto& u:c["units"]) {
                const auto found=resolve(u,package,numbers,Of::unit);
                if(!found || std::find(combination.units.begin(),combination.units.end(),*found)!=combination.units.end())
                    return where+".combination.units：要是不重复的机体号或 @名字";
                combination.units.push_back(*found);
            }
            for(const auto& w:c["parts"]) {
                const auto found=resolve(w,package,numbers,Of::weapon);
                if(!found)return where+".combination.parts："+w.dump()+" 不是武器号或 @名字";
                combination.parts.push_back(*found);
            }
            if(c.contains("multiplier")) {
                if(!c["multiplier"].is_number() || c["multiplier"].get<double>()<0.5 || c["multiplier"].get<double>()>5)return where+".combination.multiplier：要是 0.5–5 的数";
                combination.multiplier=c["multiplier"].get<float>();
            }
            if(c.contains("pilots")) {
                if(!c["pilots"].is_array() || c["pilots"].empty())return where+".combination.pilots：要写人物组合的数组，如 [[184, 185]]";
                for(const auto& row:c["pilots"]) {
                    if(!row.is_array() || row.empty() || row.size()>4)return where+".combination.pilots：每组 1–4 个人物";
                    std::vector<unsigned> ids;
                    for(const auto& id:row) {
                        const auto found=resolve(id,package,numbers,Of::pilot);
                        if(!found)return where+".combination.pilots："+id.dump()+" 不是人物号或 @名字";
                        ids.push_back(*found);
                    }
                    combination.pilots.push_back(ids);
                }
            }
            // The weapon record's combination bit (+0xF 0x02; 800A6A68 copies it to the
            // instance's +0x22): 8020178C then looks at it each time the list opens.
            put8(tw::row(tw::weapons,n)+0xF,at(tw::row(tw::weapons,n)+0xF)|0x02);
            // No upgrades, as the original's 25 (+0xE 0): its power is worked out each time the
            // list opens. A number file can still give it a type.
            put8(tw::row(tw::weapons,n)+0xE,0);
            t.combinations[n]=combination;
        }
        const json animation=entry.value("animation",json{{"copy",entry.value("copy",json())}});
        if(!animation.is_object())return where+".animation：要是 {\"copy\": 武器} 或整条记录";
        if(animation.contains("copy")) {
            const auto from=resolve(animation["copy"],package,numbers,Of::weapon);
            if(animation.size()!=1 || !from)return where+".animation.copy：要是武器号或 @名字，且不和别的字段同写";
            put32(tw::row(tw::anim_offsets,n),u32(tw::row(tw::anim_offsets,*from)));
            continue;
        }
        // The record (battle_graphics.py parse_animation): camera, hit, action, defender, sounds,
        // FFFF, actors of 16 bytes, FFFF; at most 8 sounds, 24 actors and the 0x3C0 window.
        static const std::set<std::string> fields{"camera","hit","action","defender","sounds","actors"};
        for(const auto& [field,_]:animation.items())if(!fields.count(field))return where+".animation：未知字段 "+field;
        std::vector<uint8_t> data;
        const auto push16=[&](int v){data.push_back(uint8_t(unsigned(v)>>8));data.push_back(uint8_t(v&255));};
        for(const char* field:{"camera","hit","action","defender"}) {
            if(!animation.contains(field) || !integer(animation[field],0,0x7FFF))return where+".animation."+field+"：要是整数";
            push16(animation[field].get<int>());
        }
        const auto& sounds=animation.value("sounds",json::array());
        if(!sounds.is_array() || sounds.size()>8)return where+".animation.sounds：最多 8 个音效号";
        for(const auto& s:sounds){if(!integer(s,-2,0x7FFF))return where+".animation.sounds：音效号是整数（-2 静音）";push16(s.get<int>());}
        push16(-1);
        const auto& actors=animation.value("actors",json::array());
        if(!actors.is_array() || actors.empty() || actors.size()>24)return where+".animation.actors：要 1–24 个";
        // A record with a routine that computes with scene numbers (battle_steps.hpp complex)
        // keeps the original's pictures, a cut-in's (240) aside.
        bool complex_record=false;
        for(const auto& a:actors)
            if(a.is_object() && integer(a.value("behavior",json()),3,382) && battle_steps::is_complex(a["behavior"].get<unsigned>()))complex_record=true;
        for(size_t k=0;k<actors.size();++k) {
            const auto& a=actors[k];
            const std::string here=where+".animation.actors["+std::to_string(k)+"]";
            if(!a.is_object())return here+"：要是对象";
            const auto scene=scene_of(a.value("scene",json()));
            if(!scene)return here+".scene：要是战斗场景总表的号（0–1052）或 @场景名";
            push16(int(*scene));
            for(const char* f:{"x","y","z"}){if(!integer(a.value(f,json(0)),-32768,32767))return here+"."+f+"：要是整数";push16(a.value(f,0));}
            for(const char* f:{"h4","h5","h6"}){if(!integer(a.value(f,json(0)),0,0xFFFF))return here+"."+f+"：要是 0–65535";push16(a.value(f,0));}
            if(!integer(a.value("behavior",json()),3,382))return here+".behavior：要是行为例程号（3–382）";
            push16(a["behavior"].get<int>());
            // A package picture on a routine that moves to the scene resources next to its own:
            // its sprite has to have copies of the scene there (battle_steps.hpp).
            if(const auto& v=a["scene"];v.is_string()) {
                const auto text=v.get<std::string>();
                const auto at=text.find('@');
                const auto scene=t.scene_sprites.find((at==0?package:text.substr(0,at))+"@"+text.substr(at+1));
                const auto sprite=scene==t.scene_sprites.end()?t.sprites.end():t.sprites.find(scene->second);
                const unsigned behaviour=a["behavior"].get<unsigned>();
                if(sprite!=t.sprites.end() && complex_record && behaviour!=240)
                    return here+"：这条演出里有按场景号计算的行为例程，演员只能用原版的图（cut-in 除外）";
                if(const auto* reach=battle_steps::of(behaviour);reach && sprite!=t.sprites.end() &&
                   (sprite->second.before<reach->before || sprite->second.after<reach->after))
                    return here+"：行为 "+std::to_string(reach->behaviour)+" 会切到场景前后的资源，图片 "+scene->second+
                           " 要写 \"around\": ["+std::to_string(reach->before)+", "+std::to_string(reach->after)+"]";
            }
        }
        push16(-1);
        if(data.size()>animation_window)return where+".animation：记录太长";
        // The game reads 0x3C0 bytes from the record's start: keep each a window apart.
        if(t.animation_next+animation_window>tw::base(tw::anim_records)+tw::host_animations)return where+".animation：动画记录的空位用完了";
        for(size_t i=0;i<data.size();++i)put8(t.animation_next+uint32_t(i),data[i]);
        put32(tw::row(tw::anim_offsets,n),t.animation_next-tw::animation_bank);
        t.animation_next+=animation_window;
    }

    // Units.
    const auto& unit_part=document.value("units",json::object());
    if(!unit_part.is_object())return "units 要是对象";
    std::map<unsigned,std::vector<unsigned>> unit_weapons;   // each new unit's own list, for its family's
    std::vector<std::pair<std::string,std::vector<unsigned>>> families;   // where, the base form first
    for(const auto& [name,entry]:unit_part.items()) {
        const std::string where="units."+name;
        if(!valid_name(name))return where+"：名字只能用小写字母、数字和 - _ .";
        const auto number=numbers.units.find(own(name));
        if(number==numbers.units.end())return where+"：新机体的编号用完了";
        const unsigned n=number->second;
        if(!entry.is_object())return where+"：要是对象";
        for(const auto& [field,_]:entry.items())
            if(field!="copy" && field!="pose" && field!="icon" && field!="flame" && field!="weapons" && field!="inherits_from" && field!="crew" && field!="combine" && field!="work" && field!="forms")
                return where+"：未知字段 "+field+"（copy、pose、icon、flame、weapons、inherits_from、crew、combine、work、forms）";
        const auto source=resolve(rooted(unit_part,entry.value("copy",json())),package,numbers,Of::unit);
        if(!source || *source==n || (*source<tw::rom_units && *source>=battle_units_with_rows))
            return where+".copy：要写照抄的机体（原版 0–353 或 @名字）";
        t.copies[n]=*source;
        const uint32_t unit=tw::row(tw::units,n);
        copy(unit,tw::row(tw::units,*source),unit_record_size);
        // 変形, 分離 and 合体 (+1C's 0x2, 0x40, 0x100) need the unit in the form and combination
        // tables, which a new number is in none of: the copy drops them, and the status pages
        // stop naming them (Final Dancouga showed 分離, copied from 224).
        put8(unit+0x1E,at(unit+0x1E)&~0x01);
        put8(unit+0x1F,at(unit+0x1F)&~0x42);
        // +4's 0x80 is the form that goes out (800A8CE8 copies it to the instance's +0xC): a
        // family's base and every unit of its own have it, its other forms not (49, 229). A
        // new unit stands alone unless its family says otherwise below.
        put8(unit+4,at(unit+4)|0x80);
        for(const auto table:{tw::battle_units,tw::status_offsets,tw::unit_songs,tw::poses,tw::map_icons})
            copy(tw::row(table,n),tw::row(table,*source),tw::layouts[table].stride);
        {
            const uint16_t mine=tw::name_record(tw::NameKind::unit,n),theirs=tw::name_record(tw::NameKind::unit,*source);
            if(const auto inherited=t.names.find(theirs);inherited!=t.names.end())t.names[mine]=inherited->second;
            else t.names[mine]=record(theirs);
        }
        if(entry.contains("pose")) {
            const auto picture=triple(entry["pose"]);
            if(!picture)return where+".pose：要是 [场景, 图集, 调色板] 三个资源号，或 @图片名（sprites 里的）";
            for(unsigned k=0;k<3;++k)put16(tw::row(tw::poses,n)+k*2,(*picture)[k]);
        }
        // A pose of its own puts no flame behind it (its copy's sits at the copy's nozzle),
        // nor does a copy of a unit whose flame is its own art (drawn from the common atlas
        // under the new number, 242-258's would be other pictures' tiles); "flame" lends an
        // original unit's (its placement), or false for none.
        if(entry.contains("flame")) {
            const json& flame=entry["flame"];
            if(flame.is_boolean() && !flame.get<bool>())put16(tw::row(tw::battle_units,n)+flame_field,0);
            else if(!integer(flame,0,battle_units_with_rows-1))
                return where+".flame：要是原版机体号（0–353，借它的加速火焰位置），或 false（不喷火）";
            else {
                const unsigned lender=flame.get<unsigned>();
                if(own_flame_art(lender))return where+".flame：机体 "+std::to_string(lender)+" 的火焰用它自己的图，借不了";
                // One the lender lacks lends none (the pages and the validator don't know whose).
                put16(tw::row(tw::battle_units,n)+flame_field,u16(tw::row(tw::battle_units,lender)+flame_field));
            }
        } else if(entry.contains("pose") || own_flame_art(*source)) put16(tw::row(tw::battle_units,n)+flame_field,0);
        if(entry.contains("icon")) {
            if(!integer(entry["icon"],688,1009))return where+".icon：要是地图图标资源号（688–1009）";
            put16(tw::row(tw::map_icons,n),entry["icon"].get<unsigned>());
        }
        if(!entry.contains("weapons") || !entry["weapons"].is_array() || entry["weapons"].empty() || entry["weapons"].size()>63)
            return where+".weapons：要是 1–63 件武器的数组";
        std::vector<unsigned> weapons;
        for(const auto& w:entry["weapons"]) {
            const auto found=resolve(w,package,numbers,Of::weapon);
            if(!found)return where+".weapons："+w.dump()+" 不是原版武器号，也不是新武器的 @名字";
            weapons.push_back(*found);
        }
        const uint32_t lists=tw::base(tw::weapon_lists);
        const uint32_t size=uint32_t(weapons.size()+1)*list_row;
        if(t.list_next+size>lists+tw::host_lists)return where+".weapons：武器表的空位用完了";
        put32(tw::row(tw::weapon_lists,n),t.list_next-lists);
        for(size_t k=0;k<weapons.size();++k) {
            const uint32_t row=t.list_next+uint32_t(k)*list_row;
            put16(row,weapons[k]);put16(row+2,n);
            for(unsigned f=2;f<6;++f)put16(row+f*2,0xFFFF);
        }
        for(unsigned f=0;f<6;++f)put16(t.list_next+uint32_t(weapons.size())*list_row+f*2,0xFFFF);
        t.list_next+=size;
        unit_weapons[n]=weapons;
        // Other forms it changes into (変形): new units of this file, two at most, as the
        // original's families have (ゲッター, ダイターン3); written once every unit is read.
        if(entry.contains("forms")) {
            const auto& f=entry["forms"];
            if(!f.is_array() || f.empty() || f.size()>2)return where+".forms：要写 1–2 个别的形态（同一文件里的新机体 @名字）";
            std::vector<unsigned> members{n};
            for(const auto& other:f) {
                const auto u=resolve(other,package,numbers,Of::unit);
                if(!u || !tw::new_unit(*u) || std::find(members.begin(),members.end(),*u)!=members.end())
                    return where+".forms：要写同一文件里别的新机体 @名字";
                members.push_back(*u);
            }
            families.emplace_back(where,members);
        }
        // The Library's work (the original's 25, text 60 + n); without it, the copied unit's.
        if(entry.contains("work")) {
            if(!integer(entry["work"],0,24))return where+".work：要是原版作品号 0–24";
            t.works[n]=entry["work"].get<int>();
        }
        if(entry.contains("crew")) {
            const auto& crew=entry["crew"];
            if(!crew.is_array() || crew.empty() || crew.size()>5)return where+".crew：要写 1–5 个人物号，第一个是主驾驶";
            std::vector<unsigned> pilots;
            for(const auto& c:crew) {
                // An original character (0–360) or a package's new one by name (#37).
                const auto found=resolve(c,package,numbers,Of::pilot);
                if(!found)return where+".crew："+c.dump()+" 不是人物号（0–360）或新人物的 @名字";
                pilots.push_back(*found);
            }
            t.crews[n]=pilots;
        }
        if(entry.contains("combine")) {
            const auto& c=entry["combine"];
            const std::string why=where+".combine：要写 {\"parts\": [2–5 台部件，第一台领队], \"over\": [原版合体机，可不写]}";
            if(!c.is_object() || !c.contains("parts") || !c["parts"].is_array() || c["parts"].size()<2 || c["parts"].size()>5)return why;
            for(const auto& [k,_]:c.items())if(k!="parts" && k!="over")return why;
            Taken::Combine combine;
            for(const auto& part:c["parts"]) {
                const auto u=resolve(part,package,numbers,Of::unit);
                if(!u)return where+".combine.parts：要是机体号或 @名字";
                combine.parts.push_back(*u);
            }
            if(c.contains("over")) {
                if(!c["over"].is_array())return why;
                for(const auto& o:c["over"]) {
                    const auto u=resolve(o,package,numbers,Of::unit);
                    if(!u || *u>=tw::rom_units)return where+".combine.over：要是原版合体机的机体号";
                    combine.over.push_back(*u);
                }
            }
            t.combines[n]=combine;
            // It is in the combined-unit table now (mod_combine.hpp): 分離 again on its pages.
            put8(unit+0x1F,at(unit+0x1F)|0x40);
        }
        if(!entry.contains("inherits_from"))continue;
        const auto from=resolve(entry["inherits_from"],package,numbers,Of::unit);
        if(!from)return where+".inherits_from：要是机体号或 @名字";
        // The host answers the predecessor lookup for it (800AA814, game_hooks.cpp) and carries
        // the weapons' levels after the original's (800AA8F4): no rows of the ROM's tables.
        t.predecessors[n]=*from;
        const auto old_ones=carried(*from);
        auto& pairs=t.carries[n];
        for(const unsigned w:weapons) {
            const auto inherits=weapon_inherits.find(w);
            const unsigned old=inherits!=weapon_inherits.end()?inherits->second:w;
            if(std::find(old_ones.begin(),old_ones.end(),old)!=old_ones.end() || weapon_inherits.count(w))pairs.push_back({w,old});
        }
    }
    // Form families: one weapon list the forms share, each row naming the forms that have the
    // weapon (as the original's: ダイターン3's lists name 216, 217, 218 per row), every form's
    // list pointing at it, and 変形 (+1C's 0x2) back on.
    std::set<unsigned> in_family;
    for(const auto& [where,members]:families) {
        for(const unsigned m:members) {
            if(!unit_weapons.count(m))return where+".forms：要写同一文件里别的新机体 @名字";
            if(!in_family.insert(m).second)return where+".forms：一台机体只能在一个变形族里";
        }
        std::vector<unsigned> shared;
        for(const unsigned m:members)
            for(const unsigned w:unit_weapons[m])if(std::find(shared.begin(),shared.end(),w)==shared.end())shared.push_back(w);
        if(shared.size()>63)return where+".forms：各形态的武器合起来最多 63 件";
        const uint32_t lists=tw::base(tw::weapon_lists);
        const uint32_t size=uint32_t(shared.size()+1)*list_row;
        if(t.list_next+size>lists+tw::host_lists)return where+".forms：武器表的空位用完了";
        for(size_t k=0;k<shared.size();++k) {
            const uint32_t row=t.list_next+uint32_t(k)*list_row;
            put16(row,shared[k]);
            unsigned slot=1;
            for(const unsigned m:members)
                if(const auto& own_list=unit_weapons[m];std::find(own_list.begin(),own_list.end(),shared[k])!=own_list.end())put16(row+slot++*2,m);
            for(;slot<6;++slot)put16(row+slot*2,0xFFFF);
        }
        for(unsigned f=0;f<6;++f)put16(t.list_next+uint32_t(shared.size())*list_row+f*2,0xFFFF);
        for(const unsigned m:members) {
            put32(tw::row(tw::weapon_lists,m),t.list_next-lists);
            const uint32_t unit=tw::row(tw::units,m);
            put8(unit+0x1F,at(unit+0x1F)|0x02);
            // Only the base form goes out; the others wait in the family (a copy of ZZ 47, a
            // base in the original, went out as a unit of its own beside its family).
            put8(unit+4,m==members[0]?at(unit+4)|0x80:at(unit+4)&~0x80);
        }
        t.list_next+=size;
        t.forms[members[0]]=members;
    }
    // New characters: a copy of an original character's ability record, thresholds, spirit
    // learning, portrait, battle song and names at the character's own rows (its records are
    // its own number), then the package's changes (data/pilots.json, names.json).
    const json pilots=document.value("pilots",json::object());
    for(const auto& [name,entry]:pilots.items()) {
        const auto where="pilots."+name;
        if(!valid_name(name))return where+"：名字只能用小写字母、数字和 - _ .";
        const auto number=numbers.pilots.find(own(name));
        if(number==numbers.pilots.end())return where+"：新人物的编号用完了";
        const unsigned n=number->second;
        if(!entry.is_object())return where+"：要是对象";
        for(const auto& [field,_]:entry.items())
            if(field!="copy" && field!="voice" && field!="portrait" && field!="love" && field!="combo_as")
                return where+"：未知字段 "+field+"（copy、voice、portrait、love、combo_as）";
        const auto stats_of=[&](unsigned p){return int(int16_t(u16(resident(tw::pilot_map_ram)+p*2)));};
        const auto spirits_of=[&](unsigned p){return int(int16_t(u16(resident(tw::spirit_map_ram)+p*2)));};
        const auto original=[&](const json& v)->std::optional<unsigned>{
            if(!integer(v,0,int64_t(tw::rom_pilot_maps)-1) || stats_of(v.get<unsigned>())<0)return std::nullopt;
            return v.get<unsigned>();
        };
        const auto source=original(entry.value("copy",json()));
        if(!source)return where+".copy：要写照抄的原版人物（0–359，有能力记录的）";
        const auto voice=entry.contains("voice")?original(entry["voice"]):source;
        if(!voice)return where+".voice：要写借台词的原版人物（0–359，有能力记录的）";
        const unsigned stats=unsigned(stats_of(*source));
        copy(tw::row(tw::pilot_records,n),tw::row(tw::pilot_records,stats),tw::layouts[tw::pilot_records].stride);
        copy(tw::row(tw::thresholds,n),tw::row(tw::thresholds,stats),tw::layouts[tw::thresholds].stride);
        if(const int s=spirits_of(*source);s>=0)
            copy(tw::row(tw::spirit_records,n),tw::row(tw::spirit_records,unsigned(s)),tw::layouts[tw::spirit_records].stride);
        else for(uint32_t i=0;i<tw::layouts[tw::spirit_records].stride;++i)put8(tw::row(tw::spirit_records,n)+i,0);
        copy(tw::row(tw::portraits,n),tw::row(tw::portraits,*source),tw::layouts[tw::portraits].stride);
        copy(tw::row(tw::pilot_songs,n),tw::row(tw::pilot_songs,*source),tw::layouts[tw::pilot_songs].stride);
        if(entry.contains("portrait")) {
            const auto& p=entry["portrait"];
            if(p.is_object()) {
                // The package's own: a 96x96 picture of up to 63 colours (RGBA5551, half alpha
                // and under transparent) and an HD one drawn in its place.
                const std::string why_shape=where+".portrait：要写 {\"image\": 96×96 的 PNG, \"hd\": 高清 PNG}";
                for(const auto& [k,_]:p.items())if(k!="image" && k!="hd")return why_shape;
                const auto image=inside(folder,p.value("image",json()));
                if(!image)return why_shape;
                std::string why;
                const auto frame=mod_sprites::load(*image,why);
                if(!why.empty())return where+".portrait.image："+why;
                if(frame.width!=96 || frame.height!=96)return where+".portrait.image：要是 96×96 像素";
                Taken::Portrait own;
                own.pixels=*image;
                if(p.contains("hd")) {
                    const auto hd=inside(folder,p["hd"]);
                    if(!hd || !presentation::file_exists(*hd))return where+".portrait.hd：包里没有这张图";
                    own.hd=*hd;
                }
                std::vector<uint16_t> colors{0};
                std::map<uint16_t,uint8_t> index;
                std::vector<uint8_t> pixels(96*96,0);
                for(unsigned i=0;i<96*96;++i) {
                    const uint8_t* px=&frame.rgba[size_t(i)*4];
                    if(px[3]<128)continue;
                    const uint16_t c=mod_sprites::rgba5551(px);
                    auto [at,added]=index.emplace(c,uint8_t(colors.size()));
                    if(added) {
                        if(colors.size()>=64)return where+".portrait.image：颜色太多，最多 63 种不透明颜色（tools/mods/sprite_pixels.py --size 96 96 --colors 63）";
                        colors.push_back(c);
                    }
                    pixels[i]=at->second;
                }
                std::vector<uint8_t> picture={0,15,0,96,0,96,0,0},palette={0,3,0,0x80,0,0,0,0};
                picture.insert(picture.end(),pixels.begin(),pixels.end());
                for(unsigned k=0;k<64;++k){const uint16_t c=k<colors.size()?colors[k]:0;palette.push_back(uint8_t(c>>8));palette.push_back(uint8_t(c));}
                const auto digest=[](const uint8_t* data,size_t size){uint64_t v=0xCBF29CE484222325ull;for(size_t i=0;i<size;++i)v=(v^data[i])*0x100000001B3ull;return v;};
                own.pixel_digest=digest(pixels.data(),pixels.size());
                own.palette_digest=digest(palette.data()+8,128);
                if(t.resource_next+2>tw::host_resources)return where+".portrait：资源号用完了";
                own.image=t.resource_next;own.palette=t.resource_next+1;t.resource_next+=2;
                t.resources[own.image]=std::move(picture);t.resources[own.palette]=std::move(palette);
                put16(tw::row(tw::portraits,n),own.image);put16(tw::row(tw::portraits,n)+2,own.palette);
                t.portraits[n]=std::move(own);
            } else {
                if(!p.is_array() || p.size()!=2 || !integer(p[0],1,0xFFFF) || !integer(p[1],1,0xFFFF))
                    return where+".portrait：要是头像的两个资源号 [图, 调色板]，或 {\"image\": …, \"hd\": …}";
                put16(tw::row(tw::portraits,n),p[0].get<unsigned>());put16(tw::row(tw::portraits,n)+2,p[1].get<unsigned>());
            }
        }
        for(const auto kind:{tw::NameKind::pilot,tw::NameKind::pilot_full}) {
            const uint16_t mine=tw::name_record(kind,n),theirs=tw::name_record(kind,*source);
            t.names[mine]=record(theirs);
        }
        t.pilot_copies[n]=*source;t.voices[n]=*voice;
        // 愛／友情 (801F4908): the character gains 30 % next to a partner; "mutual" gives the
        // partner the same next to it.
        if(entry.contains("love")) {
            const auto& love=entry["love"];
            const std::string why=where+".love：要写 [{\"with\": 人物号或 @名字, \"mutual\": true/false}]";
            if(!love.is_array() || love.empty())return why;
            for(const auto& l:love) {
                if(!l.is_object() || !l.contains("with"))return why;
                for(const auto& [k,_]:l.items())if(k!="with" && k!="mutual")return why;
                const auto partner=resolve(l["with"],package,numbers,Of::pilot);
                if(!partner || *partner==n)return where+".love.with：要是另一个人物号（0–360）或新人物的 @名字";
                if(l.contains("mutual") && !l["mutual"].is_boolean())return why;
                t.loves.push_back({n,*partner});
                if(l.value("mutual",false))t.loves.push_back({*partner,n});
            }
            if(t.loves.size()>tw::love_rows-tw::love_rom_rows)return where+".love：所有包合计最多 "+std::to_string(tw::love_rows-tw::love_rom_rows)+" 行";
        }
        if(entry.contains("combo_as")) {
            const auto as=original(entry["combo_as"]);
            if(!as)return where+".combo_as：要写原版人物号（0–359）";
            t.combo_as[n]=*as;
        }
    }
    taken=t;
    for(const auto& [a,v]:bytes)out[a]=v;
    return {};
}
}
