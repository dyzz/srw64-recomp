#pragma once
// EW machines keep their TV weapons (the difficulty rule ew-keep-weapons; docs/gameplay/
// rule-fixes.md §2.8). Maxing a W Gundam's five stats swaps it for its Endless Waltz machine
// (801CF85C, D_801DC6E4), and four of the five lose weapons the TV machine had:
// アルトロンカスタム its ビームキャノン, サンドロックカスタム its ホーミングミサイル,
// シールドフラッシュ and ビームマシンガン, デスサイズHカスタム its バスターシールド,
// ヘビーアームズカスタム its アーミーナイフ (ウイングゼロカスタム keeps all five).
//
// With the rule on, those four machines' weapon lists (ROM 0x7E210, read at the table window,
// table_window.hpp) are served longer: the TV weapons under their own numbers, each after the
// weapon it followed on the TV machine. A weapon's battle record, animation and quotes are
// keyed by its number, so they are the TV machine's. Three pieces follow from that list:
//  - a swap made with the rule on builds the EW machine with them (800A6E68 reads the list),
//    and their levels come over from the TV machine (800AA8F4: the ROM's map has no rows for
//    them; `inherit` writes them after it, as rules::inherit_missing_weapons does);
//  - an EW machine made before (an old save, or the rule turned on later) gets a new weapon
//    block in the intermission (`rebuild`): 800A68BC allocates the list's block, the weapons
//    it already had move into it whole (level, flags, ammo), the old block is freed
//    (800A674C) and the machine recomputed (800A5254); the added weapons start at 0;
//  - a save holds each weapon slot's number and its first form (80092498), and the loader
//    rebuilds the slot from the unit's list (800A8E5C), writing the slot's forms only when the
//    list names the weapon. With the rule off the list does not, so `restored` writes the
//    forms of these weapons after a load: weapons once added stay, as the levels of
//    upgrade-cap-break do. Turning the rule off only stops new swaps from getting them.
//
// The TV weapons' animations place their props and muzzles for the TV machine's sprite. For the
// ones that miss on the EW machine, the battle plays a copy with those actors moved
// (`animations`): the battle loop (801C9710) turns the side record's animation number (+0x06,
// what 800AB470 gave for the unit and weapon) into a host number whose offset, record and
// battle record the table window serves (`animation_byte`). The battle record is the TV
// weapon's, so its [0] keeps the pilot's quotes.
#include "guest_memory.hpp"
#include "recomp.h"
#include "rule_fixes.hpp"
#include "table_window.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace srw64::ew_weapons {
using guest::read;
using guest::valid;
using guest::write8;
using guest::write16;
using guest::write32;
namespace tw=table_window;

struct Machine {
    uint16_t ew, tv;
    std::array<uint16_t,8> list;    // the served list, in order
    uint8_t count;
    std::array<uint16_t,3> added;   // the TV weapons in it
    uint8_t added_count;
};
inline constexpr Machine machines[]={
    {116,115,{471,467,472,473,1291},5,{467},1},                 // アルトロンカスタム: ビームキャノン
    {125,126,{502,506,503,508,509,504},6,{506,508,509},3},       // サンドロックカスタム
    {129,128,{517,518,516},3,{516},1},                           // デスサイズHカスタム: バスターシールド
    {131,132,{526,527,537,528,529,530,531,532},8,{537},1},       // ヘビーアームズカスタム: アーミーナイフ
};
inline const Machine* machine(unsigned number) {
    for(const auto& m:machines)if(m.ew==number)return &m;
    return nullptr;
}
inline bool added(const Machine& m,unsigned weapon) {
    for(unsigned i=0;i<m.added_count;++i)if(m.added[i]==weapon)return true;
    return false;
}
// A TV weapon one of the EW machines is given (the numbers belong to their TV machine only).
inline bool added_weapon(unsigned weapon) {
    for(const auto& m:machines)if(added(m,weapon))return true;
    return false;
}

// --- The lists ---------------------------------------------------------------------------

// Rows of (weapon, five forms; FFFF none), 12 bytes, then a row of six FFFF: the ROM's
// shape (800A67C8). They sit in the weapon lists' block at host_lists, which packages' new
// lists stop short of (mod_units.hpp); a unit's u32 at the block's start is the offset of
// its rows from the block.
inline constexpr uint32_t row_size=12;
inline constexpr uint32_t rows_bytes() {
    uint32_t n=0;
    for(const auto& m:machines)n+=(m.count+1u)*row_size;
    return n;
}
static_assert(rows_bytes()<=tw::host_lists_size);
inline uint32_t rows_offset(const Machine& which) {
    uint32_t at=tw::host_lists;
    for(const auto& m:machines){if(&m==&which)break;at+=(m.count+1u)*row_size;}
    return at;
}
inline std::optional<uint8_t> list_byte(uint32_t off) {
    const auto be=[](uint32_t value,uint32_t k){return uint8_t(value>>(8*(3-k)));};
    if(off<tw::list_slots*4) {
        const auto* m=machine(off/4);
        if(!m)return std::nullopt;
        return be(rows_offset(*m),off%4);
    }
    if(off<tw::host_lists || off>=tw::host_lists+rows_bytes())return std::nullopt;
    for(const auto& m:machines) {
        const uint32_t start=rows_offset(m), size=(m.count+1u)*row_size;
        if(off<start || off>=start+size)continue;
        const uint32_t row=(off-start)/row_size, field=(off-start)%row_size/2, half=(off-start)%2;
        uint16_t value=0xFFFF;
        if(row<m.count && field==0)value=m.list[row];
        else if(row<m.count && field==1)value=m.ew;
        return uint8_t(half?value&0xFF:value>>8);
    }
    return std::nullopt;
}
// --- Animations --------------------------------------------------------------------------

// A copy of a TV weapon's animation for an EW machine, with some actors moved (game units: x
// toward the attacker's back, y up, 2.5 recorded pixels each at 960 wide).
struct Shift {uint8_t actor; int16_t dx,dy;};
// An actor added at the record's end: scene row, x, y, z, h4, h5, h6, behaviour (16 bytes).
using Actor=std::array<uint16_t,8>;
// picture: it shows the host's picture (ew_weapons_sprite.hpp), so it plays only when that is shown.
struct Animation {uint16_t unit,weapon,number; std::vector<Shift> shifts; std::vector<Actor> added={}; bool picture=false;};
// Host animation numbers: past the ROM's 1329 and the packages' 1400-2399, short of the
// animation editor's 0x1000 (801C3C9C).
inline constexpr uint16_t first_animation=3840;
inline const std::vector<Animation>& default_animations() {
    static const std::vector<Animation> list={
        // サンドロックカスタム ビームマシンガン: the gun (331) stays where the TV record puts it, and a
        // firing pose of the machine with its front arm straight (the host's picture,
        // ew_weapons_sprite.hpp) holds it: routine 359 as the gun's, h4 1 hiding the stance while it
        // shows, as 48 of the ROM's records do with a unit's firing pose. Without the picture the
        // TV record plays as it is.
        {125,509,first_animation,{},{{uint16_t(tw::host_scenes),0,0,0,1,255,0,359}},true},
        // サンドロックカスタム ホーミングミサイル: the launches from the chest, not the face.
        {125,506,first_animation+1,{{0,0,-8},{1,0,-8},{2,0,-8},{3,0,-8},{4,0,-8},{5,0,-8},{6,0,-8},{7,0,-8},{8,0,-8},{9,0,-8}}},
    };
    return list;
}
inline const std::vector<Animation>& animations(){return default_animations();}
// Whether the host's picture shows now: HD image mode with the art pack's drawing (host.cpp sets
// it; the image mode can change between attacks). Unset, it never does.
inline std::function<bool()>& picture_shown(){static std::function<bool()> shown;return shown;}
inline const Animation* animation_for(unsigned unit,unsigned weapon) {
    for(const auto& a:animations())if(a.unit==unit && a.weapon==weapon)return &a;
    return nullptr;
}
inline const Animation* animation_numbered(unsigned number) {
    for(const auto& a:animations())if(a.number==number)return &a;
    return nullptr;
}

// The battle's two side records (8009C2DC fills them): +0x04 the unit, +0x06 the animation.
inline constexpr uint32_t battle_records=0x800F97E0, battle_record_size=0x1074, record_unit=0x04, record_animation=0x06;
// Every step of the battle loop, before the original: an EW machine's animation number for one
// of these weapons becomes the host's. Its blocks load inside the step (801C70A8 → 801C410C).
inline unsigned retarget(uint8_t* ram) {
    unsigned changed=0;
    for(uint32_t side=0;side<2;++side) {
        const uint32_t record=battle_records+side*battle_record_size;
        const unsigned unit=read(ram,record+record_unit,2), number=read(ram,record+record_animation,2);
        if(const auto* a=animation_for(unit,number);a && (!a->picture || (picture_shown() && picture_shown()()))) {
            write16(ram,record+record_animation,a->number);
            std::fprintf(stderr,"SRW64_EW_WEAPONS {\"action\":\"animation\",\"unit\":%u,\"weapon\":%u,\"number\":%u}\n",unit,number,unsigned(a->number));
            ++changed;
        }
    }
    return changed;
}

// The TV record with the shifts applied: header (4 u16), sounds to 0xFFFF, actors of 16 bytes
// (scene, x, y, z, h4, h5, h6, behaviour) to 0xFFFF; read through `read` at its ROM place.
using Reader=std::function<uint8_t(uint32_t)>;
inline std::vector<uint8_t> shifted_record(const Animation& a,const Reader& read_byte) {
    const auto u32=[&](uint32_t at){uint32_t v=0;for(uint32_t i=0;i<4;++i)v=v<<8|read_byte(at+i);return v;};
    const uint32_t start=tw::animation_bank+u32(tw::base(tw::anim_offsets)+uint32_t(a.weapon)*4);
    std::vector<uint8_t> data;
    for(uint32_t i=0;i<tw::animation_window;++i)data.push_back(read_byte(start+i));
    const auto u16=[&](size_t at){return unsigned(data[at])<<8|data[at+1];};
    size_t at=8;
    while(at+1<data.size() && u16(at)!=0xFFFF)at+=2;
    at+=2;
    unsigned actors=0;
    for(;at+15<data.size() && u16(at)!=0xFFFF;++actors,at+=16)
        for(const auto& s:a.shifts) {
            if(s.actor!=actors)continue;
            for(const auto& [field,delta]:{std::pair{size_t(2),s.dx},std::pair{size_t(4),s.dy}}) {
                const auto value=uint16_t(int16_t(u16(at+field))+delta);
                data[at+field]=uint8_t(value>>8);data[at+field+1]=uint8_t(value&0xFF);
            }
        }
    // The added actors go where the terminator was (the loader takes 24 at most), and it after them.
    for(const auto& actor:a.added) {
        if(actors>=24 || at+16+2>data.size())break;
        for(size_t k=0;k<actor.size();++k){data[at+k*2]=uint8_t(actor[k]>>8);data[at+k*2+1]=uint8_t(actor[k]&0xFF);}
        at+=16;++actors;
    }
    data[at]=0xFF;data[at+1]=0xFF;
    return data;
}
inline uint32_t record_at(const Animation& a){return tw::base(tw::anim_records)+tw::host_animations+uint32_t(a.number-first_animation)*tw::animation_window;}
// The host numbers' rows: the offset of their record, the record, and the TV weapon's battle record.
inline std::optional<uint8_t> animation_byte(uint32_t at,const Reader& read_byte) {
    if(at>=tw::base(tw::anim_offsets) && at<tw::base(tw::anim_offsets)+tw::block) {
        const auto* a=animation_numbered((at-tw::base(tw::anim_offsets))/4);
        if(!a)return std::nullopt;
        const uint32_t offset=record_at(*a)-tw::animation_bank;
        return uint8_t(offset>>(8*(3-(at-tw::base(tw::anim_offsets))%4)));
    }
    // The host picture's row of the battle scene table: its scene, atlas and palette.
    if(const uint32_t row=tw::base(tw::scenes)+tw::host_scenes*tw::layouts[tw::scenes].stride;at>=row && at<row+6) {
        const uint32_t k=at-row, number=tw::host_resources+k/2;
        return uint8_t(k%2?number&0xFF:number>>8);
    }
    if(at>=tw::base(tw::battle_weapons) && at<tw::base(tw::battle_weapons)+tw::block) {
        const uint32_t stride=tw::layouts[tw::battle_weapons].stride, off=at-tw::base(tw::battle_weapons);
        const auto* a=animation_numbered(off/stride);
        if(!a)return std::nullopt;
        return read_byte(tw::base(tw::battle_weapons)+uint32_t(a->weapon)*stride+off%stride);
    }
    const uint32_t host=tw::base(tw::anim_records)+tw::host_animations;
    if(at>=host && at<host+tw::host_animations_size) {
        const auto* a=animation_numbered(first_animation+(at-host)/tw::animation_window);
        if(!a)return std::nullopt;
        // Built once per record: the game reads it a byte at a time.
        static std::map<unsigned,std::vector<uint8_t>> cache;
        auto& record=cache[a->number];
        if(record.empty())record=shifted_record(*a,read_byte);
        return record[(at-host)%tw::animation_window];
    }
    return std::nullopt;
}

// A table window byte as the game reads it (upgrades::game_byte asks first): the longer lists
// with the rule on; the animations always, since a machine keeps the weapons once given.
inline std::optional<uint8_t> byte(uint32_t at,const Reader& read_byte) {
    if(const auto b=animation_byte(at,read_byte))return b;
    const uint32_t lists=tw::base(tw::weapon_lists);
    if(at<lists || at>=lists+tw::block || !rules::enabled(rules::ew_keep_weapons))return std::nullopt;
    return list_byte(at-lists);
}

// --- The swap ----------------------------------------------------------------------------

inline constexpr uint32_t unit_number=0x02, unit_weapons=rules::unit_weapon_count, unit_list=rules::unit_weapon_list;
inline constexpr uint32_t weapon_size=rules::weapon_size, weapon_number=rules::weapon_number;
inline constexpr uint32_t weapon_forms=0x18, form_count=5;
// After 800AA8F4 (a0 the new machine, a1 the predecessor's saved weapons, a2 their count): the
// added weapons take the level the TV machine had for them. The swap built the machine from
// the list as the game read it, so with the rule off they are not on it and nothing is written.
inline void inherit(uint8_t* ram,uint32_t unit,uint32_t saved,int count) {
    if(!rules::enabled(rules::ew_keep_weapons) || count<=0 || !valid(unit,0x54))return;
    if(!valid(saved,uint32_t(count)*rules::saved_size))return;
    const auto* m=machine(read(ram,unit+unit_number,2));
    if(!m)return;
    for(unsigned i=0;i<m->added_count;++i)
        if(const int level=rules::saved_weapon_level(ram,saved,count,m->added[i]);level>=0)
            rules::write_weapon_level(ram,unit,m->added[i],uint8_t(level));
}

// --- Loads -------------------------------------------------------------------------------

// The player's machines (mod_combine.hpp pool): 140 of 0x54, +0 in use.
inline constexpr uint32_t pool=0x8016A210, pool_size=0x54, pool_count=140;
inline uint32_t instance(unsigned slot){return pool+slot*pool_size;}
// The machine's weapon block, or an empty span when it has none or it is out of RAM.
struct Block {uint32_t at; uint32_t count;};
inline Block block(const uint8_t* ram,uint32_t unit) {
    const uint32_t count=read(ram,unit+unit_weapons,1), at=read(ram,unit+unit_list,4);
    if(!count || !valid(at,count*weapon_size))return {0,0};
    return {at,count};
}
inline bool has_form(const uint8_t* ram,uint32_t weapon,uint16_t unit) {
    for(uint32_t k=0;k<form_count;++k)if(read(ram,weapon+weapon_forms+k*2,2)==unit)return true;
    return false;
}
// After a load (800927A4, 800936A0): the added weapons a save holds belong to their machine
// whether or not the rule's list names them now.
inline unsigned restored(uint8_t* ram) {
    unsigned written=0;
    for(unsigned s=0;s<pool_count;++s) {
        const uint32_t unit=instance(s);
        if(!read(ram,unit,1))continue;
        const uint16_t number=uint16_t(read(ram,unit+unit_number,2));
        const auto* m=machine(number);
        if(!m)continue;
        const auto b=block(ram,unit);
        for(uint32_t i=0;i<b.count;++i) {
            const uint32_t w=b.at+i*weapon_size;
            if(!added(*m,read(ram,w+weapon_number,2)) || has_form(ram,w,number))continue;
            write16(ram,w+weapon_forms,number);
            for(uint32_t k=1;k<form_count;++k)write16(ram,w+weapon_forms+k*2,0xFFFF);
            ++written;
        }
    }
    if(written)std::fprintf(stderr,"SRW64_EW_WEAPONS {\"action\":\"forms\",\"weapons\":%u}\n",written);
    return written;
}

// --- The intermission --------------------------------------------------------------------

// Whether an EW machine lacks one of its added weapons.
inline bool lacks(const uint8_t* ram,uint32_t unit,const Machine& m) {
    const auto b=block(ram,unit);
    for(unsigned i=0;i<m.added_count;++i) {
        bool found=false;
        for(uint32_t k=0;k<b.count && !found;++k)found=read(ram,b.at+k*weapon_size+weapon_number,2)==m.added[i];
        if(!found)return true;
    }
    return false;
}
struct Calls {
    void(*allocate)(uint8_t*,recomp_context*);   // 800A68BC(side, unit, &count): the list's block
    void(*release)(uint8_t*,recomp_context*);    // 800A674C(weapon): frees one slot
    void(*recompute)(uint8_t*,recomp_context*);  // 800A5254(unit, 1)
};
inline recomp_context below(const recomp_context* ctx) {
    auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);return c;
}
// One machine: a new block from the list, the weapons it had moved into it, the old one freed.
inline bool rebuild_one(uint8_t* ram,const recomp_context* ctx,uint32_t unit,const Calls& calls) {
    const auto old=block(ram,unit);
    auto c=below(ctx);
    const uint32_t count_at=uint32_t(c.r29)+0x100;   // in the frame between the caller's and ours
    write8(ram,count_at,0);
    c.r4=0;c.r5=int32_t(read(ram,unit+unit_number,2));c.r6=int32_t(count_at);
    calls.allocate(ram,&c);
    const uint32_t made=uint32_t(c.r2), count=read(ram,count_at,1);
    if(!count || !valid(made,count*weapon_size))return false;
    for(uint32_t i=0;i<count;++i) {
        const uint32_t to=made+i*weapon_size;
        const uint16_t number=uint16_t(read(ram,to+weapon_number,2));
        for(uint32_t k=0;k<old.count;++k) {
            const uint32_t from=old.at+k*weapon_size;
            if(read(ram,from+weapon_number,2)!=number)continue;
            for(uint32_t b=0;b<weapon_size;++b)write8(ram,to+b,uint8_t(read(ram,from+b,1)));
            break;
        }
    }
    for(uint32_t k=0;k<old.count;++k){auto f=below(ctx);f.r4=int32_t(old.at+k*weapon_size);calls.release(ram,&f);}
    write32(ram,unit+unit_list,made);write8(ram,unit+unit_weapons,uint8_t(count));
    auto r=below(ctx);r.r4=int32_t(unit);r.r5=1;calls.recompute(ram,&r);
    return true;
}
// The intermission menu, every frame (801CE19C): with the rule on, each EW machine without its
// added weapons is rebuilt. True when one was, so the caller can bring unified levels along.
inline bool rebuild(uint8_t* ram,const recomp_context* ctx,const Calls& calls) {
    if(!rules::enabled(rules::ew_keep_weapons))return false;
    static uint32_t failed=0;
    bool any=false;
    for(unsigned s=0;s<pool_count;++s) {
        const uint32_t unit=instance(s);
        if(!read(ram,unit,1) || unit==failed)continue;
        const uint16_t number=uint16_t(read(ram,unit+unit_number,2));
        const auto* m=machine(number);
        if(!m || !lacks(ram,unit,*m))continue;
        const uint32_t before=read(ram,unit+unit_weapons,1);
        const bool done=rebuild_one(ram,ctx,unit,calls);
        if(!done)failed=unit;
        any|=done;
        std::fprintf(stderr,"SRW64_EW_WEAPONS {\"action\":\"rebuild\",\"unit\":%u,\"weapons\":[%u,%u],\"done\":%s}\n",
            number,before,unsigned(read(ram,unit+unit_weapons,1)),done?"true":"false");
    }
    return any;
}
}
