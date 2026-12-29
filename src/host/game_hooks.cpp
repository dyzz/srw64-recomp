#include <array>
#include <cstdio>
#include "game_hooks.hpp"
#include "autosave.hpp"
#include "battle_viewer.hpp"
#include "map_movie.hpp"
#include "battle_speaker.hpp"
#include "music.hpp"
#include "save_page.hpp"
#include "mod_combine.hpp"
#include "mod_forms.hpp"
#include "mod_combos.hpp"
#include "mod_pilots.hpp"
#include "battle_hud.hpp"
#include "battle_preload.hpp"
#include "battle_spread.hpp"
#include "page_pose_fit.hpp"
#include "battle_impact.hpp"
#include "guest_memory.hpp"
#include "funcs.h"
#include "script_trace.hpp"
#include "script_inject.hpp"
#include "forced_game_over.hpp"
#include "map_mod.hpp"
#include "mini_stage.hpp"
#include "native_map.hpp"
#include "mod_saves.hpp"
#include "story_mod.hpp"
#include "script_move_probe.hpp"
#include "state_probe.hpp"
#include "rule_probe.hpp"
#include "battle_ui_probe.hpp"
#include "battle_animation_probe.hpp"
#include "base_fixes.hpp"
#include "upgrade_rules.hpp"
#include "ew_weapons.hpp"
#include "mod_data.hpp"
#include "native_intro.hpp"
#include "upgrade_refund.hpp"
#include "upgrade_page.hpp"
#include "parts_carry.hpp"
#include "cheats.hpp"
#include "achievement_kills.hpp"
#include "overkill.hpp"
#include "link_battler.hpp"
#include "script_skip.hpp"
#include "wide_map.hpp"
#include "menu_widen.hpp"
#include "unit_icon_facing.hpp"
#include "unit_shadow.hpp"
#include "map_miss.hpp"
#include "ui_text.hpp"
#include "game_speed.hpp"
#include "voice_wait.hpp"
#include "native_dialogue.hpp"
#include "presentation_settings.hpp"
#include "sched_rate.hpp"
#include "enemy_pilot_page.hpp"
#include "map_combo.hpp"
#include "map_menu.hpp"
#include "intermission_row.hpp"
#include "pilot_kills.hpp"
#include "quote_force.hpp"

SRW64GameHooks srw64_game_hooks;
bool srw64_sound_effects_muted{};
namespace rules=srw64::rules;
namespace upgrades=srw64::upgrades;
namespace refund=srw64::refund;
namespace parts_carry=srw64::parts_carry;
namespace cheats=srw64::cheats;

// Always-on BUG06 repair. All record allocation and initialization goes through
// the same original registration as the correct CP-route script, with normal
// upgrade/parts wrappers. No records are manufactured by the host.
static void repair_daitarn(uint8_t* ram,recomp_context* ctx,srw64::base_fixes::DaitarnRepair repair) {
    if(!repair.eligible || srw64::campaign::active() || srw64::mini_stage::active())return;
    const bool repaired=srw64::base_fixes::repair_daitarn(ram,repair,[&] {
        auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);
        c.r4=165;c.r5=216;c.r6=0;c.r7=500;
        resident_func_800AAD28(ram,&c);
    },[&] {
        auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);
        c.r4=165;c.r5=216;c.r6=1;
        resident_func_800AC6C4(ram,&c);
    });
    if(repaired)std::fprintf(stderr,"SRW64_BASE_FIX BUG06 scene=%u hidden=%u\n",
        srw64::guest::read(ram,0x8010F5F0,1),unsigned(repair.hidden));
}
// A save of Final Dancouga 0.1.0 in the intermission: its family registered again and the
// unit built over it (mod_combine.hpp rebuild_legacy). Tried once for an instance it failed on.
static void repair_legacy_combine(uint8_t* ram,recomp_context* ctx) {
    static uint32_t failed=0;
    const auto old=srw64::mod_combine::legacy(ram);
    if(!old || old->at==failed)return;
    const srw64::mod_combine::LegacyCalls calls{resident_func_800A6E68,resident_func_800A74D4,resident_func_800A8880,
        resident_func_800A87FC,resident_func_800A7330,resident_func_800AA3C4,resident_func_800A5254,resident_func_800A5924,
        resident_func_800AB5C0};
    if(srw64::mod_combine::rebuild_legacy(ram,ctx,*old,calls))return;
    failed=old->at;
    std::fprintf(stderr,"SRW64_MOD_COMBINE {\"action\":\"legacy_rebuild\",\"unit\":%u,\"done\":false}\n",old->unit);
}
// An EW machine without the TV weapons the rule ew-keep-weapons gives it (a save from before,
// or the rule turned on later): a new weapon block from its longer list (ew_weapons.hpp), then
// the unified weapon levels, which only run on entering the intermission, for the added ones.
static void repair_ew_weapons(uint8_t* ram,recomp_context* ctx) {
    const srw64::ew_weapons::Calls calls{resident_func_800A68BC,resident_func_800A674C,resident_func_800A5254};
    if(srw64::ew_weapons::rebuild(ram,ctx,calls))srw64::upgrade_page::entered(ram,ctx);
}
// Story MODs (story_mod.hpp): what their triggers read, and the original routines they call
// (on a stack frame below the caller's, as repair_daitarn does).
namespace story=srw64::story_mod;
static recomp_context story_call(const recomp_context* ctx) {
    auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);return c;
}
static story::View story_view(uint8_t* ram,const recomp_context* ctx) {
    using srw64::guest::read;
    story::View v;
    const uint32_t e=story::engine;
    v.phase=read(ram,e+story::f_phase,2);v.turn=read(ram,e+story::f_turn,2);
    v.side=read(ram,e+story::f_side,2);v.enemies=read(ram,e+story::f_enemies,1);v.third=read(ram,e+story::f_third,1);
    if(const auto a=read(ram,e+story::f_battle_a,4))v.battle_a=read(ram,a+2,2);
    if(const auto b=read(ram,e+story::f_battle_b,4))v.battle_b=read(ram,b+2,2);
    v.we_struck=int8_t(read(ram,e+story::f_struck,1))==1;
    v.variable=[ram](unsigned n){return story::variable(ram,n);};
    v.kills=[ram](unsigned pilot){return story::kills(ram,pilot);};
    v.has_pilot=[ram](unsigned pilot){return story::pilot_record(ram,pilot).has_value();};
    v.has_unit=[ram](unsigned unit){return story::has_unit(ram,unit);};
    v.hp=[ram,ctx](unsigned who) {   // 800A293C
        auto c=story_call(ctx);c.r4=int32_t(who);resident_func_800A293C(ram,&c);return double(c.f0.fl);
    };
    // The map's roster: 30 slots a side at 8015E100 + side*0x258 + slot*0x14; +0 1 on the
    // map, +4/+5 its tile, +0xC the unit (+4 HP, +0x38 the pilot record, whose +2 is the pilot).
    for(uint32_t side=0;side<3;++side)for(uint32_t slot=0;slot<30;++slot) {
        const uint32_t entry=0x8015E100+side*0x258+slot*0x14,unit=read(ram,entry+0xC,4);
        if(read(ram,entry,1)!=1 || !srw64::guest::valid(unit,0x54) || !read(ram,unit+4,2))continue;
        const uint32_t pilot=read(ram,unit+0x38,4);
        if(!srw64::guest::valid(pilot,0x4C))continue;
        v.units.push_back({side,slot,read(ram,pilot+2,2),read(ram,unit+2,2),read(ram,entry+4,1),read(ram,entry+5,1)});
    }
    // The scene's deployment records (28 bytes from engine+0, to group 999): +0 group, +2/+4
    // the tile, +6 the pilot, +10 the unit, +20 the side. Where it stands decides a tie.
    v.group_of=[ram](const story::MapUnit& u) {
        const uint32_t base=read(ram,story::engine,4);
        int found=-1;
        if(!srw64::guest::valid(base,28))return found;
        for(uint32_t r=base;r<base+28*512 && srw64::guest::valid(r,28);r+=28) {
            const unsigned group=read(ram,r,2);
            if(group==999)break;
            if(read(ram,r+6,2)!=u.pilot || read(ram,r+10,2)!=u.unit || read(ram,r+20,2)!=u.side)continue;
            if(read(ram,r+2,2)==u.x && read(ram,r+4,2)==u.y)return int(group);
            if(found<0)found=int(group);
        }
        return found;
    };
    // A pilot's level: on the map (the unit's pilot record +5), else on our roster.
    v.level=[ram](unsigned pilot)->std::optional<unsigned> {
        for(uint32_t side=0;side<3;++side)for(uint32_t slot=0;slot<30;++slot) {
            const uint32_t entry=0x8015E100+side*0x258+slot*0x14,unit=read(ram,entry+0xC,4);
            if(read(ram,entry,1)!=1 || !srw64::guest::valid(unit,0x54))continue;
            const uint32_t p=read(ram,unit+0x38,4);
            if(srw64::guest::valid(p,0x4C) && read(ram,p+2,2)==pilot)return read(ram,p+5,1);
        }
        if(const auto r=story::pilot_record(ram,pilot))return read(ram,*r+5,1);
        return std::nullopt;
    };
    v.funds=read(ram,0x8010F5F4,4);
    v.route=int((read(ram,0x801602EE,2)-0x3DD1+2)&3);
    if(const unsigned last=read(ram,0x801602E4,2);last>=0x3DD9 && last<0x3DD9+8)v.choice=int(last-0x3DD9+1);
    return v;
}
static void story_start(uint8_t* ram,const recomp_context* ctx,uint32_t owner) {   // 8009EE98
    auto c=story_call(ctx);c.r4=int32_t(owner);c.r5=int32_t(story::region);resident_func_8009EE98(ram,&c);
}

extern "C" {
void resident_func_800A158C(uint8_t* ram,recomp_context* ctx) {
    repair_daitarn(ram,ctx,{srw64::base_fixes::daitarn_join_event(ram,uint32_t(ctx->r4)),false});
    srw64_original_party_pair_flag(ram,ctx);
}
// A battle quote's box stays open while its MOD voice is still speaking (voice_wait.hpp):
// each segment until the line reaches that segment's end (§12.4).
static bool hold_quote_for_voice(uint8_t* ram) {
    namespace vw=srw64::voice_wait;
    auto& wait=vw::wait;
    if(!srw64::settings::mod_voice() || !srw64::settings::mod_voice_wait())return false;
    bool held=false;
    const bool hurried=srw64::game_speed::running.load();
    const bool a=srw64::guest::read(ram,vw::pressed,2)&vw::a_button;
    for(unsigned slot=0;slot<2;++slot) {
        const auto box=vw::read_box(ram,slot);
        if(!vw::timed(box))continue;
        const auto seconds=srw64::music::speech_remaining(box.record);
        double later=0;
        if(seconds && !vw::timed_last(box))
            if(const auto length=srw64::music::speech_length(box.record))
                later=vw::after(box,*length,vw::weights(vw::codes(ram,slot),srw64::dialogue::glyph_string));
        if(vw::hold(wait,box,seconds,hurried,a,later)) {
            // A defender can finish speaking while the hit effects play. Keep
            // its box open without freezing the impact flash or the recoil.
            if(!srw64::battle_impact::defender_slot(ram,slot))held=true;
            srw64::guest::write16(ram,vw::slots+slot*vw::stride+0x210,uint16_t(std::max(0,int(box.timer))+1));
        }
    }
    return held;
}
// A quote that opened while the previous line is still being spoken waits for it
// (voice_wait.hpp Pending): true while the animation is to stay where it is this frame.
// Letting it go starts its voice.
static bool wait_for_previous_line(uint8_t* ram) {
    namespace vw=srw64::voice_wait;
    auto& p=vw::pending;
    if(p.record<0)return false;
    if(int8_t(srw64::guest::read(ram,vw::state,1))<=1){p={};return false;}   // a new battle
    const bool enabled=srw64::settings::mod_voice() && srw64::settings::mod_voice_wait();
    const bool a=srw64::guest::read(ram,vw::pressed,2)&vw::a_button;
    if(vw::keep(p,srw64::music::speaking_line(),enabled,srw64::game_speed::running.load(),a)) {
        for(unsigned slot=0;slot<2;++slot) {   // its box stays full until it is spoken
            const auto box=vw::read_box(ram,slot);
            const uint32_t at=vw::slots+slot*vw::stride;
            if(box.status==1 && int(box.record)==p.record)srw64::guest::write16(ram,at+0x210,srw64::guest::read(ram,at+0x212,2));
        }
        return true;
    }
    const unsigned record=unsigned(p.record);
    p={};
    srw64::music::battle_quote(record);
    return false;
}
// 801C7960 requests the defender's quote on contact. Some attacks still have
// a finishing sequence to show. Schedule the original quote call, so the box,
// portrait, MOD speech and its normal wait all start together.
static void show_battle_quote(uint8_t* rdram, recomp_context* ctx);   // the speaker swap (below)
struct ImpactQuote { uint32_t block{}, speaker{}, round{}; };
static ImpactQuote impact_quote;

void load_00121560_func_801C6F14(uint8_t* ram,recomp_context* ctx) {
    const auto block=uint32_t(ctx->r4);
    if(srw64::settings::mod_voice() && srw64::battle_impact::waiting(ram,block)) {
        const auto index=srw64::guest::read(ram,block+0x22,1);
        if(index<0x22/2 && srw64::music::has_battle_voice(srw64::guest::read(ram,block+2*index,2))) {
            impact_quote={block,uint32_t(ctx->r5),srw64::guest::read(ram,srw64::voice_wait::state,1)};
            ctx->r2=0; // quote in progress: keep running the attack's actors
            return;
        }
    }
    if(impact_quote.block==block)impact_quote={};
    show_battle_quote(ram,ctx);
}

static void advance_impact_quote(uint8_t* ram,const recomp_context* ctx) {
    if(!impact_quote.block)return;
    if(srw64::guest::read(ram,srw64::voice_wait::state,1)!=impact_quote.round) {
        impact_quote={};
        return;
    }
    if(srw64::battle_impact::waiting(ram,impact_quote.block))return;
    auto call=*ctx;
    call.r4=int32_t(impact_quote.block);
    call.r5=int32_t(impact_quote.speaker);
    impact_quote={};
    show_battle_quote(ram,&call);
}

// Camera travel that the scenery would have seen during added voice time.
static float voice_scenery_travel=0;
// A frame added for the voice (§12.4) runs what has no progress: every slot's looping
// animations (the scenery, a weapon's full-screen backdrop, flames, energy balls) and a
// full-screen flash going out. The scenery slots also keep their velocity.
static void step_voice_scenery(uint8_t* ram,const recomp_context* ctx) {
    namespace bs=srw64::battle_spread;
    namespace vw=srw64::voice_wait;
    auto c=*ctx;
    // 80098880 steps the 300 slots in order (80098738, all three sub-records of a slot).
    // A sub-record played once is marked stopped for the call, so only the loops step.
    for(unsigned slot=0;slot<vw::sprite_count;++slot) {
        if(!srw64::guest::read(ram,bs::kSlots+slot*bs::kSlotSize+1,1))continue;
        bool loops=false;
        std::array<bool,3> once{};
        for(unsigned sub=0;sub<3;++sub) {
            const auto part=vw::sub_record(slot,sub);
            loops|=vw::looping(ram,part);
            if((once[sub]=vw::once(ram,part)))srw64::guest::write16(ram,part+0x1A,uint16_t(srw64::guest::read(ram,part+0x1A,2)|2));
        }
        if(loops){c.r4=slot;resident_func_80098738(ram,&c);}
        for(unsigned sub=0;sub<3;++sub)if(once[sub]) {
            const auto part=vw::sub_record(slot,sub);
            srw64::guest::write16(ram,part+0x1A,uint16_t(srw64::guest::read(ram,part+0x1A,2)&~2u));
        }
    }
    // 8008422C owns scenery slots 0..22. 801C3610 owns the tiled effect in 25.
    // Their velocity, as 80081BFC integrates it.
    for(unsigned slot=0;slot<=25;++slot) {
        if(slot==23 || slot==24)continue;
        if(!srw64::guest::read(ram,bs::kSlots+slot*bs::kSlotSize+1,1))continue;
        c.r4=slot;
        resident_func_80081B6C(ram,&c);
    }
    // 8009AFCC: a flash goes out; a fade, which behaviour routines wait for, stays.
    for(unsigned layer=0;layer<vw::fade_layers;++layer)
        if(vw::flash(ram,layer)){c.r4=int32_t(layer);resident_func_8009AE9C(ram,&c);}
    // 801C9AE0: scroll the skies at their own parallax and wrap moving terrain.
    const float pan=bs::real(ram,0x80250240);
    c.f12.fl=(pan-bs::real(ram,0x80178D44)*0.5f)*bs::real(ram,0x80178D48);
    c.f14.fl=bs::real(ram,0x8015DE08);
    resident_func_80085740(ram,&c);
    voice_scenery_travel+=pan;
}

// 8008422C lays repeating terrain in three columns, 1000 model units apart.
// Continue its pan relative to the held camera. Keep the phase when speech ends
// so the first normal frame joins the last waiting frame.
static void pan_voice_terrain(uint8_t* ram) {
    namespace bs=srw64::battle_spread;
    if(voice_scenery_travel==0)return;
    const float camera=bs::real(ram,bs::kAt);
    for(unsigned bank : {5u,14u}) {
        for(unsigned layer=0;layer<3;++layer) {
            const auto first=bs::kSlots+(bank+layer)*bs::kSlotSize;
            constexpr unsigned column=3*bs::kSlotSize;
            if(!srw64::guest::read(ram,first+1,1) || !srw64::guest::read(ram,first+column+1,1)
               || !srw64::guest::read(ram,first+2*column+1,1))continue;
            const float period=3000.f*bs::real(ram,first+0x10);
            if(!(period>0))continue;
            for(unsigned i=0;i<3;++i) {
                const auto record=first+i*column;
                if(srw64::guest::read(ram,record,1)!=0xF)continue;
                for(unsigned sub=0;sub<3;++sub) {
                    const auto part=record+bs::kSubs+sub*bs::kSubSize;
                    const auto node=srw64::guest::read(ram,part+4,4);
                    if(srw64::guest::read(ram,part,1)!=1 || !srw64::guest::valid(node,0x6C))continue;
                    const auto matrix_x=node+0x14+12*sizeof(float);
                    const float relative=bs::real(ram,matrix_x)-voice_scenery_travel-camera;
                    bs::put(ram,matrix_x,camera+std::remainder(relative,period));
                }
            }
        }
    }
}
void load_00121560_func_801C9710(uint8_t* ram,recomp_context* ctx) {
    srw64::ew_weapons::retarget(ram);   // an EW machine's TV weapon: its moved copy (ew_weapons.hpp)
    // X ends the presentation early; the settled result lives in the map
    // overlay's participant table and is applied when the map is back.
    srw64::battle_animation_probe::step(ram,ctx);
    if(srw64::guest::read(ram,srw64::voice_wait::state,1)<=1)impact_quote={};
    if(int8_t(srw64::guest::read(ram,srw64::voice_wait::state,1))<=1)voice_scenery_travel=0;
    const bool extended=hold_quote_for_voice(ram);
    const bool stop=wait_for_previous_line(ram);
    srw64::wide_map::mark_battle();   // the sky is drawn to each side (background_sides)
    srw64::battle_viewer::animation_frame();   // a viewer recording starts with the animation's first frame
    if(stop || extended) {
        // 801C96F4 draws separately. Keep the last pose and camera during added
        // voice time. Even without its state handler, 801C9710 would integrate
        // sprite velocity (80081BFC) and advance the actors on every extra tick.
        resident_func_8008D748(ram,ctx);
        if(int8_t(srw64::guest::read(ram,srw64::voice_wait::state,1))>1) {
            step_voice_scenery(ram,ctx);
            srw64::battle_spread::in_step=true;
            resident_func_8008261C(ram,ctx);
            srw64::battle_spread::in_step=false;
        }
        return;
    }
    srw64::battle_spread::in_step = true;
    srw64_original_battle_animation_step(ram,ctx);
    advance_impact_quote(ram,ctx);
    srw64::battle_spread::in_step = false;
}
// 8008261C: every sprite's matrix from its slot. In the battle's step the slots are spread
// across a picture wider than 4:3 while it runs (battle_spread.hpp).
void resident_func_8008261C(uint8_t* ram,recomp_context* ctx) {
    static std::vector<srw64::battle_spread::Saved> saved;
    static std::vector<srw64::page_pose_fit::Saved> fitted;
    saved.clear();fitted.clear();
    if(srw64::wide_map::battle_shown())srw64::battle_spread::apply(ram,saved);
    // Outside the battle, a package's pose larger than the pages' picture box is drawn smaller.
    if(!srw64::battle_spread::in_step)srw64::page_pose_fit::apply(ram,fitted);
    srw64_original_sprite_matrices(ram,ctx);
    srw64::page_pose_fit::restore(ram,fitted);
    srw64::battle_spread::restore(ram,saved);
    if(srw64::battle_spread::in_step)pan_voice_terrain(ram);
}
void load_000AB160_func_801DFBD0(uint8_t* ram,recomp_context* ctx) {
    // After an aborted battle, takes over the resume frame (state 24 sub-state
    // 4) and runs the animation-off branch of the fork instead, so the map
    // presents the result as it does with the animation switched off.
    srw64::battle_animation_probe::map_step(ram,ctx);
    // With the animation off: a MISS for a missed attack, and a faster presentation.
    srw64::map_miss::map_step(ram,ctx);
    if(srw64_game_hooks.map_dispatch_before)srw64_game_hooks.map_dispatch_before(ram,ctx);
    srw64_original_map_dispatch(ram,ctx);
}
void load_000AB160_func_801C8AB4(uint8_t* ram,recomp_context* ctx) {
    if(!srw64_game_hooks.battle_spirit_return || !srw64_game_hooks.battle_spirit_return(ram,ctx))srw64_original_return_to_map(ram,ctx);
}
void load_000AB160_func_801FCA78(uint8_t* ram,recomp_context* ctx) {
    srw64::map_miss::queue_begin(ram,srw64::ui_text::native_numbers());
    srw64_original_map_rounds(ram,ctx);
    srw64::map_miss::queue_end();
}
void load_000AB160_func_801FB8B4(uint8_t* ram,recomp_context* ctx) {
    const uint32_t handle=uint32_t(ctx->r4),damage=uint32_t(ctx->r5),reaction=uint32_t(ctx->r7);
    const unsigned before=srw64::guest::read(ram,srw64::map_miss::round_count,1);
    srw64_original_map_round_push(ram,ctx);
    if(cheats::active()&cheats::real_damage)srw64::overkill::queued(ram,handle,damage,before);
    srw64::map_miss::round_pushed(ram,handle,damage,reaction,before);
}
// Kills the achievements count (src/host/achievement_kills.hpp).
void load_000AB160_func_801D8110(uint8_t* ram,recomp_context* ctx) {
    srw64::achievement_kills::begin(ram,srw64::achievement_kills::Caller::self_destruct);
    srw64_original_self_destruct(ram,ctx);
    srw64::achievement_kills::end();
}
void load_000AB160_func_801FE068(uint8_t* ram,recomp_context* ctx) {
    srw64::achievement_kills::begin(ram,srw64::achievement_kills::Caller::map_weapon);
    srw64_original_map_weapon_settle(ram,ctx);
    srw64::achievement_kills::end();
}
void load_000AB160_func_801FF63C(uint8_t* ram,recomp_context* ctx) {
    srw64::achievement_kills::shot_down(ram,uint32_t(ctx->r4));
    srw64_original_unit_shot_down(ram,ctx);
}
// 801D8CB0 and the battle animation's 801C8F20/801C9184, generated: the figure to draw.
// Up to 65535 the game draws it; past that it draws 65535 and ui_text the real number.
uint32_t srw64_map_figure(uint8_t* ram,uint32_t shown) {
    const uint32_t real=cheats::active()&cheats::real_damage?srw64::overkill::map_figure(ram,shown):shown;
    srw64::ui_text::real_figure(false,real>0xFFFF?real:0);
    return std::min<uint32_t>(real,0xFFFF);
}
uint32_t srw64_battle_figure(uint8_t* ram,uint32_t shown) {
    const uint32_t real=cheats::active()&cheats::real_damage?srw64::overkill::battle_figure(ram,shown):shown;
    srw64::ui_text::real_figure(true,real>0xFFFF?real:0);
    return std::min<uint32_t>(real,0xFFFF);
}
void load_000AB160_func_801D4CCC(uint8_t* ram,recomp_context* ctx) {
    srw64_original_battle_screen_build(ram,ctx);
    if(!(srw64::guest::read(ram,0x8015DDA8,1)&4))srw64::battle_preload::sides_filled(ram);   // 4: the animation is off
    if(srw64_game_hooks.battle_built)srw64_game_hooks.battle_built(ram,ctx);
}
void load_000AB160_func_801D5064(uint8_t* ram,recomp_context* ctx) {
    srw64::game_speed::menu_step();
    if(!srw64_game_hooks.battle_step || !srw64_game_hooks.battle_step(ram,ctx,1))srw64_original_battle_confirm_step(ram,ctx);
}
void load_000AB160_func_801D5294(uint8_t* ram,recomp_context* ctx) {
    srw64::game_speed::menu_step();
    if(!srw64_game_hooks.battle_step || !srw64_game_hooks.battle_step(ram,ctx,2))srw64_original_battle_response_step(ram,ctx);
}

void resident_func_80082334(uint8_t* ram,recomp_context* ctx) {
    if(srw64::combat_preview::test_roll>=0)ctx->r2=srw64::combat_preview::test_roll;
    else srw64_original_random_bound(ram,ctx);
}

// The frame display list builder 8008AE90 calls every render node's function at 8008B3FC
// (sprites: cursor, slot, sub) or 8008B3E0 (callbacks: cursor only); generate_cpu.py routes
// both calls here so the host can place map-space draws in the widened view (wide_map.hpp).
void srw64_render_node(uint8_t* rdram,recomp_context* ctx,int32_t function,int32_t sprite) {
    const int32_t cursor=ctx->r4;
    // The shared screen wipe (phase changes, scene changes) across the whole picture.
    if(uint32_t(function)==0x80099508 && srw64_game_hooks.map_space_begin) {
        const bool widened=srw64::wide_map::wipe_begin(rdram,cursor);
        const uint32_t begin=MEM_W(0,cursor);
        LOOKUP_FUNC(function)(rdram,ctx);
        if(widened)srw64::wide_map::wipe_end(rdram,cursor,begin);
        return;
    }
    const bool wide=srw64_game_hooks.map_space_begin &&
        srw64_game_hooks.map_space_begin(rdram,cursor,uint32_t(function),sprite?uint32_t(ctx->r5):~0u,sprite?uint32_t(ctx->r6):0);
    // The battle's windows to the picture's edges (battle_hud.hpp).
    const int32_t slot=sprite?int32_t(ctx->r5):-1,sub=sprite?int32_t(ctx->r6):-1;
    const uint32_t begin=MEM_W(0,cursor);
    LOOKUP_FUNC(function)(rdram,ctx);
    srw64::unit_icon_facing::after_draw(rdram,uint32_t(function),slot,sub,begin,MEM_W(0,cursor));   // icons face their side
    srw64::unit_shadow::after_draw(rdram,uint32_t(function),slot,sub,begin,uint32_t(cursor));   // the units' shadows (unit_shadow.hpp)
    if(uint32_t(function)==srw64::unit_icon_facing::kIconDrawer && sub==0 && slot>=0 && srw64_game_hooks.unit_icon_drawn)
        srw64_game_hooks.unit_icon_drawn(rdram,uint32_t(slot),begin,MEM_W(0,cursor));   // MOD icons (native_icon.hpp)
    if(uint32_t(function)==srw64::unit_shadow::kIconDrawer && sub==int32_t(srw64::unit_shadow::kShadowSub) &&
       slot>=int32_t(srw64::unit_shadow::kFirstUnitSlot) && slot<=int32_t(srw64::unit_shadow::kLastUnitSlot) && srw64_game_hooks.unit_shadow_drawn)
        srw64_game_hooks.unit_shadow_drawn(rdram,begin,MEM_W(0,cursor));   // a flier's soft shadow with the HD images (native_icon.hpp)
    srw64::menu_widen::callback_drawn(rdram,uint32_t(function),begin,MEM_W(0,cursor));   // the widened menus' fills
    if(wide)srw64_game_hooks.map_space_end(rdram,cursor);
    else srw64::battle_hud::after_draw(rdram,cursor,uint32_t(function),slot,sub,begin);
}

void resident_func_80080A14(uint8_t* ram,recomp_context* ctx) {
    srw64::sched_rate::retrace(ram,uint32_t(ctx->r4),[&]{srw64_original_retrace(ram,ctx);});
}

// The frame boundary runs on its own game thread, also while another is parked in an
// original wait: a page step holding its page's lock across 80092678's SRAM transfer
// (osRecvMesg). A frame hook that then waited for that lock held the boundary's thread,
// the transfer's message was never handed over, and the window thread and the present
// waited behind them: the save hung on an iQOO 12 and a Seeker (0.5.0); a unit upgrade
// hang showed the same locks. So the page frame hooks below take theirs only when free.
// 8020178C(handle, unit, 0): which combination attacks a unit may use now. A package's new
// character that counts as an original one (mod_pilots.hpp combo_aliases) carries that
// number while it runs.
extern "C" void srw64_original_combo_locks(uint8_t* rdram, recomp_context* ctx);
extern "C" void load_000AB160_func_8020178C(uint8_t* rdram, recomp_context* ctx) {
    const int handle = int16_t(ctx->r4);
    const uint32_t unit = uint32_t(ctx->r5);
    const auto swaps = srw64::mod_pilots::combo_aliases(rdram);
    srw64_original_combo_locks(rdram, ctx);
    // The packages' combination attacks, which the original's table does not know (mod_combos.hpp).
    const auto keep = *ctx;
    srw64::mod_combos::locks(rdram, ctx, handle, unit);
    *ctx = keep;
    srw64::mod_pilots::restore(rdram, swaps);
}
// 801FC83C(k): EN and ammo after participant k's attack; a package's combination attack gets
// its participants listed first, as the settlement does the original's (mod_combos.hpp).
extern "C" void load_000AB160_func_801FC83C(uint8_t* rdram, recomp_context* ctx) {
    const unsigned k = uint32_t(ctx->r4) & 0xFF;
    if (k < 16) {
        const auto keep = *ctx;
        srw64::mod_combos::spend(rdram, ctx, k);
        *ctx = keep;
    }
    srw64_original_battle_spend(rdram, ctx);
}
// 801C6F14(slot): the battle overlay shows the slot's current quote (8008FFAC with its text
// id). Its speaker digits name the voice part's character; a package's new character that
// borrows that voice is shown in its place for this call (battle_speaker.hpp): the name
// through srw64_name_record, the face through 8008F970.
// The voice wrapper below (load_00121560_func_801C6F14) calls this for every quote it opens.
static void show_battle_quote(uint8_t* rdram, recomp_context* ctx) {
    namespace speaker = srw64::battle_speaker;
    const uint32_t slot = uint32_t(ctx->r4);
    std::optional<std::pair<unsigned, unsigned>> swap;
    if (const unsigned character = speaker::character_of_slot(rdram, slot)) {
        const unsigned index = srw64::guest::read(rdram, slot + 0x22, 1);
        const uint16_t text = uint16_t(srw64::guest::read(rdram, slot + 2 * index, 2));
        if (text != 0xFFFF) {
            auto c = *ctx; c.r29 = int32_t(uint32_t(ctx->r29) - 0x100); c.r4 = text;
            resident_func_8008CE54(rdram, &c);   // the record's speaker digits
            swap = speaker::swap(rdram, unsigned(int16_t(c.r2)), character);
        }
    }
    if (swap) speaker::active() = {int(swap->first), int(swap->second)};
    srw64_original_battle_quote_show(rdram, ctx);
    speaker::active() = {};
}
extern "C" void resident_func_8008F970(uint8_t* rdram, recomp_context* ctx) {
    ctx->r5 = int32_t(int16_t(srw64::battle_speaker::shown(unsigned(int16_t(ctx->r5)))));
    srw64_original_dialogue_portrait(rdram, ctx);
}
void resident_func_80085F30(uint8_t* ram,recomp_context* ctx) {
    srw64_original_frame_boundary(ram,ctx);
    srw64::mod_combine::fill(ram);   // the combined-unit table's copies (mod_combine.hpp)
    srw64::mod_combine::fill_recipes(ram);   // and the combine recipes
    srw64::mod_combine::deploy_sync(ram);    // a package's combined unit deploys combined
    srw64::mod_forms::fill(ram);     // the form families' copies (mod_forms.hpp)
    srw64::mod_pilots::fill(ram);    // the character maps' copies (mod_pilots.hpp)
    if(srw64_game_hooks.frame_start)srw64_game_hooks.frame_start(ram);
    if(srw64_game_hooks.presentation_step)srw64_game_hooks.presentation_step(ram);
    if(srw64_game_hooks.intermission_frame)srw64_game_hooks.intermission_frame(ram);
    if(srw64_game_hooks.upgrade_frame)srw64_game_hooks.upgrade_frame(ram);
    if(srw64_game_hooks.parts_frame)srw64_game_hooks.parts_frame(ram);
    if(srw64_game_hooks.ability_frame)srw64_game_hooks.ability_frame(ram);
    if(srw64_game_hooks.swap_frame)srw64_game_hooks.swap_frame(ram);
    if(srw64_game_hooks.save_frame)srw64_game_hooks.save_frame(ram);
    if(srw64_game_hooks.cheats_frame)srw64_game_hooks.cheats_frame(ram);
    // A campaign or stage has no page to choose on, and its saves no seed.
    const auto clear_randomizer=[&] {
        srw64::randomizer::set_game({});
        srw64::randomizer::choose({});
        srw64::randomizer::forget([&](uint32_t at){return srw64::guest::read(ram,at,2);},[&](uint32_t at,uint16_t v){srw64::guest::write16(ram,at,v);});
    };
    // The map's own return to the title (801DFDBC: 800836CC(0) and the dispatcher) runs the
    // same hand-over, so a stage loaded off the title (mini_stage::take_restart) enters the
    // way the armed title does; not while an overlay is still being copied in.
    if(srw64::mini_stage::take_direct_entry() || (!srw64_overlay_loading() && srw64::mini_stage::take_restart(ram))) {
        // The title overlay's own exit (801CAA34..801CAA80) with the mode the
        // intermission's next-stage exit selects (801D8D94).
        const auto call=[&](void(*function)(uint8_t*,recomp_context*),uint32_t a0=0,uint32_t a1=0,uint32_t a2=0) {
            auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);c.r4=int32_t(a0);c.r5=int32_t(a1);c.r6=int32_t(a2);function(ram,&c);
        };
        call(resident_func_800836CC,0);call(resident_func_800A5138);
        // A campaign started from its first stage: nothing has fired, no flag is set (the
        // main story's new game clears them in 800A4790, which this entry does not pass).
        if(srw64::campaign::active())story::new_game();
        clear_randomizer();   // off a running game's map (take_restart) the title is not passed
        srw64::mini_stage::direct_scene(ram);
        call(resident_func_80080188,0xC);call(resident_func_8007F510,0x800801A4,0,1);
    }
    // title.reset: the map's own return to the title (801DFDBC) without its fade, from any
    // overlay but the battle's; the title's exit then resets the game state as usual.
    if(!srw64_overlay_loading() && srw64::mini_stage::take_title_reset(ram)) {
        const auto call=[&](void(*function)(uint8_t*,recomp_context*),uint32_t a0=0,uint32_t a1=0,uint32_t a2=0) {
            auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);c.r4=int32_t(a0);c.r5=int32_t(a1);c.r6=int32_t(a2);function(ram,&c);
        };
        srw64::mini_stage::park_script_engine(ram);
        call(resident_func_800836CC,0);
        call(resident_func_80080188,1);call(resident_func_8007F510,0x800801A4,0,1);
    }
    // On the title the game loads nothing, and the packages are read again on loads (mod_data
    // refresh): a package the web maker link just put in (web_link.cpp) is read here, before
    // the viewer starts with it.
    if(const int major=srw64::intro::title_major();major==2 || major==3) {
        clear_randomizer();   // the title's Library and viewer show the unchanged numbers
        srw64::mod_data::refresh(ram);
    }
    // Going to the background (Android): the background save's note, and on the title the
    // offer to go back to a game the system closed there (autosave.hpp).
    if(!srw64_overlay_loading())srw64::autosave::frame(ram,ctx);
    if(srw64_game_hooks.viewer_start) {
        // The battle viewer: a song to listen to (or the title's back), or a battle with
        // its song through the title overlay's own demo start (801CA230..801CA250): mode
        // 0x1C and the fade; its exit (801CA9CC) then hands the game to the dispatcher.
        const auto call=[&](void(*function)(uint8_t*,recomp_context*),uint32_t a0=0,uint32_t a1=0,uint32_t a2=0) {
            auto c=*ctx;c.r29=int32_t(uint32_t(ctx->r29)-0x200);c.r4=int32_t(a0);c.r5=int32_t(a1);c.r6=int32_t(a2);function(ram,&c);
        };
        int song=-2;   // battle_viewer::no_music
        const bool battle=srw64_game_hooks.viewer_start(ram,&song);
        if(song!=-2)call(resident_func_8007E810,uint32_t(song));
        if(battle) {
            // The viewer skips the title's Start Game exit, which clears framebuffer feedback.
            call(resident_func_800836CC,0);
            call(resident_func_80080188,0x1C);
            call(resident_func_80099814,5,1,2);
        }
    }
    // The Library's map movies: their ticks, music and sound effects (map_movie.hpp).
    srw64::map_movie::game_frame(ram,ctx);
    srw64::mini_stage::service(ram);
    srw64::script_inject::service(ram);
    // State captures bracket each injected script when the state probe is on.
    static uint64_t captured_sequence=0;
    {
        auto& inject=srw64::script_inject::state();
        std::lock_guard lock(inject.mutex);
        if(inject.active && inject.active->sequence!=captured_sequence) {
            captured_sequence=inject.active->sequence;
            srw64::state_probe::capture(ram,"script-inject-applied",uint32_t(captured_sequence));
        }
    }
}
void resident_func_800821B0(uint8_t* ram,recomp_context* ctx) {
    const uint32_t seed=ctx->r4;srw64_original_rng_seed(ram,ctx);
    srw64::state_probe::rng("seed",seed,ram);
    if(srw64_game_hooks.rng_seeded)srw64_game_hooks.rng_seeded(ram);
}
void resident_func_800822D8(uint8_t* ram,recomp_context* ctx) {
    srw64_original_rng_next(ram,ctx);srw64::state_probe::rng("next",ctx->r2,ram);
}
void resident_func_800924D8(uint8_t* ram,recomp_context* ctx) {
    srw64_original_intermission_serialize(ram,ctx);srw64::state_probe::save_payload(ram,false,0);
    story::serialized(ram,true,story::Record::slot);
    srw64::mod_saves::serialized(ram,true,story::Record::slot);
}
void resident_func_80093278(uint8_t* ram,recomp_context* ctx) {
    const unsigned write_sram=uint8_t(ctx->r4);
    srw64_original_tactical_serialize(ram,ctx);srw64::state_probe::save_payload(ram,true,write_sram);
    story::serialized(ram,write_sram!=0);
    srw64::mod_saves::serialized(ram,write_sram!=0,story::Record::suspend);
}
void load_000AB160_func_801E6C5C(uint8_t* ram,recomp_context* ctx) {
    // The pilot page (crew, side, roster slot): an enemy's spirits and SP instead of ?????.
    const unsigned crew=uint8_t(ctx->r4),side=uint32_t(ctx->r5),slot=uint32_t(ctx->r6);
    srw64_original_pilot_page(ram,ctx);
    srw64::enemy_pilot_page::reveal(ram,ctx,crew,side,slot);
    srw64::map_combo::reset();
}
void load_000AB160_func_801E6410(uint8_t* ram,recomp_context* ctx) {
    // The weapon page: the unit's combination attacks listed whatever their partners are
    // up to, the unusable ones grey with a line on why (map_combo.hpp).
    const auto page=srw64::map_combo::prepare(ram,ctx);
    srw64_original_weapon_page(ram,ctx);
    srw64::map_combo::finish(ram,ctx,page);
}
void load_000AB160_func_801E61BC(uint8_t* ram,recomp_context* ctx) {
    srw64_original_page_reset(ram,ctx);
    srw64::map_combo::reset();
}
void load_000AB160_func_801E7430(uint8_t* ram,recomp_context* ctx) {
    // The status pages' dispatcher (unit, pilot, weapons): a page change drops the lines;
    // the weapon page sets them again inside (801E6410).
    srw64::map_combo::reset();
    srw64_original_status_pages(ram,ctx);
}
// The 返回标题画面 row (title_row.hpp) at (x, y), made as a menu's own rows are: a handle,
// 8008D0E8 with a record of the menu's (`borrow`), the place and flag 0; then given its
// record number and glyphs.
static void make_title_row(uint8_t* ram,recomp_context* ctx,uint16_t borrow,int x,int y) {
    namespace t=srw64::title_row;
    uint32_t handle=0;srw64::pilot_kills::call(ram,ctx,resident_func_80083F70,0,0,0,0,0,&handle);
    if(int8_t(handle)<0)return;
    srw64::pilot_kills::call(ram,ctx,resident_func_8008D0E8,uint32_t(int32_t(int8_t(handle))),borrow,uint32_t(x),uint32_t(y),0);
    const uint32_t slot=t::labels+uint32_t(int8_t(handle))*t::label_size;
    srw64::guest::write16(ram,slot,t::record);
    uint32_t p=slot+0xC;
    for(const uint16_t g:t::glyphs){srw64::guest::write16(ram,p,g);p+=2;}
    srw64::guest::write16(ram,p,0xFFFF);
}
void resident_func_8009D684(uint8_t* ram,recomp_context* ctx) {
    // A window table entry's labels (a0 the entry, a1/a2 the window's place): the map's
    // blank-tile menu (entry 0) gets the row of ours before 中断 (map_menu.hpp).
    const int16_t entry=int16_t(ctx->r4);const int x=int16_t(ctx->r5),y=int16_t(ctx->r6);
    srw64_original_window_labels(ram,ctx);
    if(entry!=0)return;
    namespace m=srw64::map_menu;
    const int lx=x+m::label_x,ly=y+m::label_y+int(m::row_pitch*m::our_row);
    srw64::title_row::move_labels(ram,m::record_suspend,lx,ly,int(m::row_pitch));
    make_title_row(ram,ctx,m::record_suspend,lx,ly);
}
void load_000AB160_func_801D13C0(uint8_t* ram,recomp_context* ctx) {
    // The map's blank-tile menu opens: one row more for the cursor (map_menu.hpp).
    srw64_original_map_menu_open(ram,ctx);
    srw64::map_menu::opened(ram);
}
void load_000AB160_func_801D17AC(uint8_t* ram,recomp_context* ctx) {
    // A on a row of that menu (a0 the index): the seventh is ours, the title question; the
    // eighth is the original's seventh.
    uint64_t index=uint8_t(ctx->r4);
    if(srw64::map_menu::choose(index))return;
    ctx->r4=int32_t(index);
    srw64_original_map_menu_choose(ram,ctx);
}
void load_000AB160_func_801C29DC(uint8_t* ram,recomp_context* ctx) {
    // A unit's action ends (a0 the handle): with unlimited moves a player unit keeps it.
    if(cheats::keeps_action(int16_t(ctx->r4)))return;
    srw64_original_action_spend(ram,ctx);
}
void resident_func_800A4BE0(uint8_t* ram,recomp_context* ctx) {
    // The base level, on entering a map; the cheats' party or chapter base replaces it
    // before the map's first deployment reads it (every frame after that too).
    srw64_original_base_level(ram,ctx);
    cheats::hold_base_level(ram);
}
void resident_func_800A74D4(uint8_t* ram,recomp_context* ctx) {
    // A combined unit's part instances (a0 its index, a1 its instance, a2 the side). A
    // package's combined unit takes the parts already on the roster (mod_combine.hpp).
    const uint32_t made=uint32_t(ctx->r5);
    if(srw64::guest::valid(made,0x54) && srw64::mod_combine::combined_unit(srw64::guest::read(ram,made+2,2)))return;
    srw64_original_combine_parts(ram,ctx);
}
void resident_func_800A5924(uint8_t* ram,recomp_context* ctx) {
    // A unit's upgrades or 強化パーツ spread to its forms and combine parts (a0, a1 1 parts):
    // the parts of a package's combined unit with no `over` keep their own (mod_combine.hpp).
    const auto kept=srw64::mod_combine::keep_parts(ram,uint32_t(ctx->r4));
    srw64_original_upgrade_spread(ram,ctx);
    if(kept.empty())return;
    srw64::mod_combine::restore_parts(ram,kept);
    for(const auto& one:kept){auto c=*ctx;c.r4=int32_t(one.at);c.r5=1;resident_func_800A5254(ram,&c);}
}
void resident_func_800A79EC(uint8_t* ram,recomp_context* ctx) {
    // Registering a unit (a0, side a1): a part of a recipe whose other part is already on the
    // roster shares that part's weapons. A package's recipe is for the map's 合体 only: its
    // parts keep their own weapons (mod_combine.hpp recipe_parts).
    if(srw64::mod_combine::recipe_part(ram,unsigned(int16_t(ctx->r4)))){ctx->r2=0;return;}
    srw64_original_recipe_partner(ram,ctx);
}
void resident_func_800A794C(uint8_t* ram,recomp_context* ctx) {
    // A unit registered (a0 its instance, a1 the side): with all the parts of its recipe on the
    // roster, the original builds the combined unit sharing the leader's weapons. A package's
    // combined unit is built by its story (story_mod.hpp build), with weapons of its own.
    const uint32_t made=uint32_t(ctx->r4);
    if(srw64::guest::valid(made,0x54) && srw64::mod_combine::recipe_part(ram,srw64::guest::read(ram,made+2,2)))return;
    srw64_original_recipe_build(ram,ctx);
}
void resident_func_800AB5C0(uint8_t* ram,recomp_context* ctx) {
    // 3D5D: Dancouga or the beast fighters deploy (a0 combined, a1 the family). A package's
    // unit taking Dancouga over follows it (mod_combine.hpp deploy_sync).
    srw64_original_deploy_form(ram,ctx);
    srw64::mod_combine::deploy_sync(ram);
}
// 801E8344(handle, kind): whether the unit at a map handle can separate. A package's combined
// unit made without its crew (a deployment record, not the story's build) does not
// (mod_combine.hpp separable); the original would read through its missing crew pointers.
void load_000AB160_func_801E8344(uint8_t* ram,recomp_context* ctx) {
    if(!(ctx->r5&0xFF) && !srw64::mod_combine::separable(ram,int32_t(ctx->r4))){ctx->r2=0;return;}
    srw64_original_separate_check(ram,ctx);
}
void load_000AB160_func_801E977C(uint8_t* ram,recomp_context* ctx) {
    // Whether the unit (a0) can combine, a1 1 for the map menu: a package's combined unit
    // may take the combine over, its other parts joining (mod_combine.hpp).
    const unsigned check=uint8_t(ctx->r5);
    if(!srw64::mod_combine::combine_available(ram,int32_t(ctx->r4))){ctx->r2=0;return;}
    srw64_original_combine_check(ram,ctx);
    srw64::mod_combine::checked(ram,ctx,check,(ctx->r2&0xFF)!=0,LOOKUP_FUNC(srw64::mod_combine::find_on_map));
}
void resident_func_80085CD4(uint8_t* ram,recomp_context* ctx) {
    // The two slot headers (a0 medium, a1 table): a mini stage's save, with no protagonist
    // in its roster, is listed too (save_page.cpp headers_read).
    const unsigned medium=uint8_t(ctx->r4);const uint32_t table=uint32_t(ctx->r5);
    srw64_original_slot_headers(ram,ctx);
    srw64::save_page::headers_read(ram,ctx,medium,table);
}
// Before the game rebuilds its pilots from a save record: the record's own choices (randomizer.hpp).
static void random_restore(const uint8_t* ram,uint32_t record_variables) {
    srw64::randomizer::set_game(srw64::randomizer::load(record_variables,[&](uint32_t at){return srw64::guest::read(ram,at,2);}));
}
void resident_func_800927A4(uint8_t* ram,recomp_context* ctx) {
    // A package's unit or weapon whose number moved is read under its number now (mod_saves.hpp).
    const auto moved=srw64::mod_saves::remap(ram,story::Record::slot);
    random_restore(ram,0x801C2602);   // 80091ED0(0) keeps the story variables there
    srw64_original_intermission_restore(ram,ctx);
    srw64::mod_saves::undo(ram,moved);
    srw64::ew_weapons::restored(ram);
    srw64::state_probe::capture(ram,"intermission-restored");
    story::restored(ram,true,story::Record::slot);
    srw64::mod_saves::restored(ram,story::Record::slot);
    if(srw64_game_hooks.cheats_restored)srw64_game_hooks.cheats_restored(ram,ctx);
}
void resident_func_800936A0(uint8_t* ram,recomp_context* ctx) {
    const bool from_sram=uint8_t(ctx->r4)!=0;
    // The record read from SRAM here (8009365C, the original's first step: 0 when there is
    // none) so its numbers can move before the original reads the buffer (mod_saves.hpp).
    bool read=true;
    if(from_sram){resident_func_8009365C(ram,ctx);read=uint8_t(ctx->r2)!=0;}
    if(read) {
        const auto moved=srw64::mod_saves::remap(ram,story::Record::suspend);
        random_restore(ram,0x800FC0FE);   // 80091ED0(1)'s copy
        ctx->r4=0;
        srw64_original_tactical_restore(ram,ctx);
        srw64::mod_saves::undo(ram,moved);
        srw64::ew_weapons::restored(ram);
    } else ctx->r2=0;
    srw64::state_probe::capture(ram,"tactical-restored");
    story::restored(ram,from_sram);
    srw64::mod_saves::restored(ram,story::Record::suspend);
    if(srw64_game_hooks.cheats_restored)srw64_game_hooks.cheats_restored(ram,ctx);
    if(srw64_game_hooks.tactical_restored)srw64_game_hooks.tactical_restored(ram,from_sram);
}
void load_000A7EC0_func_801C517C(uint8_t* rdram,recomp_context* ctx) {
    // 3D5E: switch to mode 6, the 部隊名 page. The caller (800A1050) completes the
    // command either way, so skipping this leaves the script running on the world map.
    if(srw64_game_hooks.unit_name_page && srw64_game_hooks.unit_name_page(rdram))return;
    srw64_original_unit_name_command(rdram,ctx);
}
void load_001090A0_func_801C5004(uint8_t* rdram,recomp_context* ctx) {
    srw64_original_name_selection_init(rdram,ctx);
    if(srw64_game_hooks.name_begin)srw64_game_hooks.name_begin(rdram,3);
}
void load_001090A0_func_801C50B8(uint8_t* rdram,recomp_context* ctx) {
    // Protagonist selection: the native page replaces browsing and the はい prompt.
    if(!srw64_game_hooks.name_step || !srw64_game_hooks.name_step(rdram,ctx,3))
        srw64_original_name_selection_step(rdram,ctx);
}
void load_001090A0_func_801C5DAC(uint8_t* rdram,recomp_context* ctx) {
    srw64_original_name_review_init(rdram,ctx);
    if(srw64_game_hooks.name_begin)srw64_game_hooks.name_begin(rdram,2);
}
void load_001090A0_func_801C5E88(uint8_t* rdram,recomp_context* ctx) {
    if(!srw64_game_hooks.name_step || !srw64_game_hooks.name_step(rdram,ctx,2))
        srw64_original_name_review_step(rdram,ctx);
}
void load_001090A0_func_801C5494(uint8_t* rdram,recomp_context* ctx) {
    srw64_original_name_player_init(rdram,ctx);
    if(srw64_game_hooks.name_begin)srw64_game_hooks.name_begin(rdram,0);
}
void load_001090A0_func_801C5920(uint8_t* rdram,recomp_context* ctx) {
    srw64_original_name_partner_init(rdram,ctx);
    if(srw64_game_hooks.name_begin)srw64_game_hooks.name_begin(rdram,1);
}
void load_001090A0_func_801C5644(uint8_t* rdram,recomp_context* ctx) {
    if(!srw64_game_hooks.name_step || !srw64_game_hooks.name_step(rdram,ctx,0))
        srw64_original_name_player_step(rdram,ctx);
}
void load_001090A0_func_801C5AD0(uint8_t* rdram,recomp_context* ctx) {
    if(!srw64_game_hooks.name_step || !srw64_game_hooks.name_step(rdram,ctx,1))
        srw64_original_name_partner_step(rdram,ctx);
}
void load_0010DA50_func_801CA9CC(uint8_t* rdram, recomp_context* ctx) {
    if(srw64_game_hooks.intro_step)srw64_game_hooks.intro_step(rdram,ctx);
    srw64_original_intro_main(rdram,ctx);
    if(srw64_game_hooks.title_frame)srw64_game_hooks.title_frame(rdram);
}
// Title screens behind the ring menu: the native pages take the build and step functions.
#define SRW64_TITLE_BUILD(address, original, screen) \
    void load_0010DA50_func_##address(uint8_t* rdram, recomp_context* ctx) { \
        if (srw64_game_hooks.title_build && srw64_game_hooks.title_build(rdram, ctx, screen)) return; \
        original(rdram, ctx); \
    }
#define SRW64_TITLE_STEP(address, original, screen) \
    void load_0010DA50_func_##address(uint8_t* rdram, recomp_context* ctx) { \
        if (srw64_game_hooks.title_step && srw64_game_hooks.title_step(rdram, ctx, screen, original)) return; \
        original(rdram, ctx); \
    }
SRW64_TITLE_BUILD(801C6F3C, srw64_original_title_medium_build, srw64_title_medium)
SRW64_TITLE_STEP(801C709C, srw64_original_title_medium_step, srw64_title_medium)
SRW64_TITLE_BUILD(801C7328, srw64_original_title_slots_build, srw64_title_slots)
SRW64_TITLE_STEP(801C783C, srw64_original_title_slots_step, srw64_title_slots)
SRW64_TITLE_STEP(801C7A48, srw64_original_title_confirm_step, srw64_title_confirm)
SRW64_TITLE_BUILD(801C7C90, srw64_original_title_message_build, srw64_title_message)
SRW64_TITLE_STEP(801C8074, srw64_original_title_message_step, srw64_title_message)
SRW64_TITLE_BUILD(801C697C, srw64_original_title_options_build, srw64_title_options)
SRW64_TITLE_STEP(801C6B14, srw64_original_title_options_step, srw64_title_options)
SRW64_TITLE_BUILD(801C86A8, srw64_original_title_sound_build, srw64_title_sound)
SRW64_TITLE_BUILD(801C9888, srw64_original_title_karaoke_build, srw64_title_karaoke)
SRW64_TITLE_BUILD(801C83D0, srw64_original_title_list_draw, srw64_title_list_draw)
SRW64_TITLE_STEP(801C8724, srw64_original_title_sound_step, srw64_title_sound)
SRW64_TITLE_STEP(801C89E4, srw64_original_title_sound_exit_step, srw64_title_sound_exit)
SRW64_TITLE_STEP(801C9904, srw64_original_title_karaoke_step, srw64_title_karaoke)
SRW64_TITLE_STEP(801C9ADC, srw64_original_title_karaoke_exit_step, srw64_title_karaoke_exit)
void resident_func_8008D748(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.dialogue_step || !srw64_game_hooks.dialogue_step(rdram, ctx))
        srw64_original_dialogue_step(rdram, ctx);
}
void resident_func_8008C9C0(uint8_t* rdram, recomp_context* ctx) {
    const unsigned slot = uint8_t(ctx->r4);
    // A campaign stage's own 作戦目的 (story_mod.hpp objective_text): a2 is the text's id.
    ctx->r6 = int32_t(story::objective_text(rdram, uint16_t(ctx->r6)));
    srw64_original_dialogue_load(rdram, ctx);
    if (srw64_game_hooks.text_loaded) srw64_game_hooks.text_loaded(rdram, slot);
}
void resident_func_8008DC40(uint8_t* rdram, recomp_context* ctx) {
    const int32_t pointer = ctx->r4;
    const uint32_t begin = MEM_W(0, pointer) & 0x1FFFFFFF;
    srw64_original_dialogue_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, pointer) & 0x1FFFFFFF;
    if (srw64_game_hooks.text_drawn) srw64_game_hooks.text_drawn(rdram, begin, end);
    if (srw64_game_hooks.ui_text_drawn) srw64_game_hooks.ui_text_drawn(rdram, begin, end, false);
}
void resident_func_8008EB5C(uint8_t* rdram, recomp_context* ctx) {
    const int32_t pointer = ctx->r4;
    const uint32_t begin = MEM_W(0, pointer) & 0x1FFFFFFF;
    srw64_original_text_front_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, pointer) & 0x1FFFFFFF;
    if (srw64_game_hooks.ui_text_drawn) srw64_game_hooks.ui_text_drawn(rdram, begin, end, true);
}
void load_000AB160_func_801CBB04(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.move_select || !srw64_game_hooks.move_select(rdram, ctx)) srw64_original_move_select(rdram, ctx);
}
void load_000AB160_func_801C8B04(uint8_t* rdram, recomp_context* ctx) {
    if (srw64::forced_game_over::due(rdram)) {
        auto c = *ctx; c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
        load_000AB160_func_801DF280(rdram, &c);
        return;
    }
    if (srw64_game_hooks.turn_idle) srw64_game_hooks.turn_idle(rdram, ctx);
    if (!srw64_game_hooks.map_idle || !srw64_game_hooks.map_idle(rdram, ctx)) srw64_original_map_idle(rdram, ctx);
}
void load_000AB160_func_801E4760(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t list = uint32_t(ctx->r4);
    const bool wide = srw64_game_hooks.move_draw_begin && srw64_game_hooks.move_draw_begin(rdram);
    srw64_original_move_range_draw(rdram, ctx);
    if (wide) srw64_game_hooks.move_draw_end(rdram);
    if (srw64_game_hooks.move_range_drawn) srw64_game_hooks.move_range_drawn(rdram, list);
}
void load_000AB160_func_801E49A4(uint8_t* rdram, recomp_context* ctx) {
    // a3 0 is the weapon's range in the table 801C4560 fills; 1 and 2 a map weapon's.
    const bool wide = (uint32_t(ctx->r7) & 0xFF) == 0 && srw64_game_hooks.move_draw_begin && srw64_game_hooks.move_draw_begin(rdram);
    // A MAP weapon aimed at a square (0x17 / 5, 7, 9) shows what it hits while aiming
    // (mouse.cpp aim_preview) by 801E4CCC's mode 2, 0x40 strong: there as bright as the
    // four-way weapons' 801E4C88 (0x60), the original's confirmation left as it was.
    const uint32_t state=srw64::guest::read(rdram,0x80172EB0,1),sub=srw64::guest::read(rdram,0x80172EB2,1);
    if ((uint32_t(ctx->r7) & 0xFF) == 2 && state == 0x17 && (sub == 5 || sub == 7 || sub == 9))
        srw64::guest::write32(rdram, uint32_t(ctx->r29) + 0x10, 0x60);
    srw64_original_range_draw(rdram, ctx);
    if (wide) srw64_game_hooks.move_draw_end(rdram);
}
void load_000AB160_func_801C4560(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.range_paint || !srw64_game_hooks.range_paint(rdram, ctx)) srw64_original_range_paint(rdram, ctx);
}
void load_000AB160_func_801C3D34(uint8_t* rdram, recomp_context* ctx) {
    if (srw64_game_hooks.move_cleared) srw64_game_hooks.move_cleared();
    srw64_original_move_clear(rdram, ctx);
}
void load_000AB160_func_801C3E50(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.move_fill || !srw64_game_hooks.move_fill(rdram, ctx)) srw64_original_move_fill(rdram, ctx);
}
void load_000AB160_func_801E0B94(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.move_query || !srw64_game_hooks.move_query(rdram, ctx)) srw64_original_move_query(rdram, ctx);
}
void load_000AB160_func_801E0C68(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.move_path || !srw64_game_hooks.move_path(rdram, ctx)) srw64_original_move_path(rdram, ctx);
}
void load_000AB160_func_801C5810(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.move_step || !srw64_game_hooks.move_step(rdram, ctx)) srw64_original_move_step(rdram, ctx);
}
void load_000AB160_func_80202848(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.ai_near_unit || !srw64_game_hooks.ai_near_unit(rdram, ctx)) srw64_original_ai_near_unit(rdram, ctx);
}
void load_000AB160_func_80202A84(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.ai_near_target || !srw64_game_hooks.ai_near_target(rdram, ctx)) srw64_original_ai_near_target(rdram, ctx);
}
void load_000AB160_func_801F3268(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64_game_hooks.unit_on_range || !srw64_game_hooks.unit_on_range(rdram, ctx)) srw64_original_unit_on_range(rdram, ctx);
}
void load_000AB160_func_80209900(uint8_t* rdram, recomp_context* ctx) {
    const int32_t pointer = ctx->r4;
    const uint32_t begin = MEM_W(0, pointer) & 0x1FFFFFFF;
    srw64_original_map_damage_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, pointer) & 0x1FFFFFFF;
    if (srw64_game_hooks.damage_drawn) srw64_game_hooks.damage_drawn(rdram, begin, end);
}
void load_000AB160_func_801E2D54(uint8_t* rdram, recomp_context* ctx) {
    const int32_t pointer = ctx->r4;
    const uint32_t begin = MEM_W(0, pointer) & 0x1FFFFFFF;
    srw64_original_terrain_panel_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, pointer) & 0x1FFFFFFF;
    if (srw64_game_hooks.terrain_panel_drawn) srw64_game_hooks.terrain_panel_drawn(rdram, begin, end);
}
void resident_func_800945D4(uint8_t* rdram, recomp_context* ctx) {
    const int32_t cursor = ctx->r4;
    const uint32_t slot = ctx->r5, sub = ctx->r6;
    if (srw64_game_hooks.map_underlay) srw64_game_hooks.map_underlay(rdram, cursor, slot, sub);
    const bool stretch = srw64_game_hooks.map_stretch && srw64_game_hooks.map_stretch(rdram, slot, sub);
    if (stretch) srw64::wide_map::stretch_rects(rdram, cursor, true);
    const uint32_t begin = MEM_W(0, cursor) & 0x1FFFFFFF;
    srw64_original_map_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, cursor) & 0x1FFFFFFF;
    if (stretch) srw64::wide_map::stretch_rects(rdram, cursor, false);
    if (srw64_game_hooks.map_drawn) srw64_game_hooks.map_drawn(rdram, begin, end, slot, sub);
}
void resident_func_8009504C(uint8_t* rdram, recomp_context* ctx) {
    const int32_t cursor = ctx->r4;
    const uint32_t begin = MEM_W(0, cursor) & 0x1FFFFFFF;
    srw64_original_banner_number_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, cursor) & 0x1FFFFFFF;
    if (srw64_game_hooks.banner_number_drawn) srw64_game_hooks.banner_number_drawn(rdram, begin, end);
}
void resident_func_800964E4(uint8_t* rdram, recomp_context* ctx) {
    const int32_t cursor = ctx->r4;
    const uint32_t slot = ctx->r5, sub = ctx->r6;
    const uint32_t begin = MEM_W(0, cursor) & 0x1FFFFFFF;
    srw64_original_portrait_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, cursor) & 0x1FFFFFFF;
    if (srw64_game_hooks.portrait_drawn) srw64_game_hooks.portrait_drawn(rdram, begin, end, slot, sub);
}
void resident_func_80095974(uint8_t* rdram, recomp_context* ctx) {
    const int32_t cursor = ctx->r4;
    const uint32_t slot = ctx->r5, sub = ctx->r6;
    // The battle's sky wraps every 320 pixels: the periods either side fill a wider
    // picture (docs/design/deck-16x10.md). Each copy runs the drawer on a copy of the call.
    const bool whole = srw64_game_hooks.background_whole && srw64_game_hooks.background_whole(rdram, slot, sub);
    const bool stretch = srw64::wide_map::scrolling_effect_scale(slot) > 1.f;
    const bool sides = !whole && !stretch && srw64_game_hooks.background_sides && srw64_game_hooks.background_sides(rdram, slot, sub);
    // It wraps every 240 rows too: placed a few rows down, its last rows (the ruins' black
    // and broken floors) show above it, where the original's top band hid them. Without
    // the bands those rows take a copy moved to the edge (its first rows, sky), and the
    // picture itself keeps to the rest.
    const float wrap = !whole && srw64_game_hooks.background_wrap ? srw64_game_hooks.background_wrap(rdram, slot, sub) : 0.f;
    const auto copies = [&](float down) {
        for (const float offset : {-320.f, 0.f, 320.f}) {
            if (offset != 0 && !sides) continue;
            if (offset == 0 && down == 0) continue;
            srw64::wide_map::offset_rects(rdram, cursor, offset, down);
            recomp_context copy = *ctx;
            srw64_original_background_draw(rdram, &copy);
        }
    };
    if (wrap != 0) {
        srw64::wide_map::open_rows(rdram, cursor, wrap > 0 ? 0 : 240 + wrap, wrap > 0 ? wrap : 240);
        copies(-wrap);
        srw64::wide_map::close_sides(rdram, cursor);
    }
    if (sides || wrap != 0) {
        srw64::wide_map::open_rows(rdram, cursor, wrap > 0 ? wrap : 0, wrap < 0 ? 240 + wrap : 240);
        copies(0);
        srw64::wide_map::offset_rects(rdram, cursor, 0);
    }
    if (stretch) srw64::wide_map::stretch_rects(rdram, cursor, true);
    const uint32_t begin = MEM_W(0, cursor) & 0x1FFFFFFF;
    srw64_original_background_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, cursor) & 0x1FFFFFFF;
    if (stretch) srw64::wide_map::stretch_rects(rdram, cursor, false);
    if (sides || wrap != 0) srw64::wide_map::close_sides(rdram, cursor);
    if (srw64_game_hooks.background_drawn) srw64_game_hooks.background_drawn(rdram, begin, end, slot, sub, sides || stretch);
}
void resident_func_80096CD8(uint8_t* rdram, recomp_context* ctx) {
    const int32_t cursor = ctx->r4;
    const uint32_t slot = ctx->r5, sub = ctx->r6;
    namespace bs = srw64::battle_spread;
    const uint32_t part = bs::kSlots + slot * bs::kSlotSize + bs::kSubs + sub * bs::kSubSize;
    const uint32_t scene = slot < bs::kSlotCount && sub < 3 ? srw64::guest::read(rdram, part + 0xC, 2) : 0;
    const bool stretch = scene && bs::screen_backdrop_scale(scene, srw64::guest::read(rdram, part + 0x10, 2)) > 1.f;
    if (stretch) srw64::wide_map::stretch_rects(rdram, cursor, true);
    const uint32_t begin = MEM_W(0, cursor) & 0x1FFFFFFF;
    const recomp_context call = *ctx;
    // Go Flasher's 352-column frame has 16 transparent columns on the right.
    // Center its 336 painted columns before clipping the tiles to the viewport.
    if (stretch && scene == 3973) ctx->r7 += 8;
    srw64_original_scene_rect_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, cursor) & 0x1FFFFFFF;
    if (stretch) srw64::wide_map::stretch_rects(rdram, cursor, false);
    if (srw64_game_hooks.scene_drawn) srw64_game_hooks.scene_drawn(rdram, begin, end, slot, sub, false);
    // The tentacles' strips (battle_spread.hpp): copies whole tiles to each side.
    if (const float extra = scene ? bs::screen_strip_extra(scene) : 0.f; extra > 0.5f) {
        srw64::wide_map::open_sides(rdram, cursor);
        for (float offset = bs::kStripPeriod; offset - bs::kStripPeriod < extra; offset += bs::kStripPeriod)
            for (const float side : {-offset, offset}) {
                srw64::wide_map::offset_rects(rdram, cursor, side);
                recomp_context copy = call;
                srw64_original_scene_rect_draw(rdram, &copy);
            }
        srw64::wide_map::offset_rects(rdram, cursor, 0);
        srw64::wide_map::close_sides(rdram, cursor);
    }
    // The title's flames in the original's tiles repeat every 256 pixels (half their
    // 512-wide atlas): a copy a period to each side fills a wider picture.
    if (srw64_game_hooks.scene_sides && srw64_game_hooks.scene_sides(rdram, begin, end, slot, sub)) {
        srw64::wide_map::open_sides(rdram, cursor);
        for (const float offset : {-256.f, 256.f}) {
            srw64::wide_map::offset_rects(rdram, cursor, offset);
            recomp_context copy = call;
            srw64_original_scene_rect_draw(rdram, &copy);
        }
        srw64::wide_map::offset_rects(rdram, cursor, 0);
        srw64::wide_map::close_sides(rdram, cursor);
    }
}
void resident_func_8009761C(uint8_t* rdram, recomp_context* ctx) {
    const int32_t cursor = ctx->r4;
    const uint32_t slot = ctx->r5, sub = ctx->r6;
    const uint32_t begin = MEM_W(0, cursor) & 0x1FFFFFFF;
    // Development: the battle's ground and sky without units and effects, for the viewer's
    // scene pictures (with SRW64_DEV_HIDE_BATTLE_HUD, battle_hud.cpp).
    static const bool hidden = std::getenv("SRW64_DEV_HIDE_BATTLE_SPRITES") != nullptr;
    if (hidden && srw64::wide_map::battle_shown()) return;
    srw64_original_scene_quad_draw(rdram, ctx);
    const uint32_t end = MEM_W(0, cursor) & 0x1FFFFFFF;
    if (srw64_game_hooks.scene_drawn) srw64_game_hooks.scene_drawn(rdram, begin, end, slot, sub, true);
}
void resident_func_8009C2DC(uint8_t* rdram, recomp_context* ctx) {
    srw64_original_demo_battle_fill(rdram, ctx);
    if (srw64_game_hooks.demo_battle_filled) srw64_game_hooks.demo_battle_filled(rdram);
    srw64::battle_preload::sides_filled(rdram);
}
// The battle viewer's demo battle (battle_viewer.hpp): the quote pick's rewritten checks.
int srw64_quote_demo(uint8_t* rdram) {
    return srw64_game_hooks.quote_demo && srw64_game_hooks.quote_demo(rdram);
}
// The 33 places that add 527, 1370 or 2699 to a unit's or weapon's number for its name's
// text record (generate_cpu.py NAME_RECORDS): a new number's is a private record
// (table_window.hpp), the ROM's numbers keep theirs.
// 80089E9C's cap on resource numbers (generate_cpu.py): the packages' resources, no more.
uint32_t srw64_resource_limit(void) {
    return srw64::mod_tables::resource_limit_now();
}
uint32_t srw64_name_record(uint32_t kind, uint32_t number) {
    static constexpr uint32_t bases[] = {527, 1370, 2699, 4382, 4743};
    if (kind > 4) return number;
    if (kind == 3 && number < 0x10000) number = srw64::battle_speaker::shown(number);   // a borrowed voice's quote
    if (number >= 0x10000) return bases[kind] + number;
    return srw64::table_window::name_record(srw64::table_window::NameKind(kind), number);
}
// 8022245C(record, slot, base): the special (conditional) quote of this slot, written into
// the slot (several halfwords for a multi-line exchange), the priority group 0..2 answered,
// -1 when none matched, 1000 for a group-1 line after the k = 1000 / 1300 conditions (evaded
// with result 21, shield). The caller 80222050 draws a generic line over the slot: for the
// attack after group 2 or none, for being hit after anything but 1000, and a filled slot
// keeps its line only when the draw over count * 3 / 2 lands past the count (never with one
// generic line; docs/data/battle-quotes.md). A package's voice part (mod_quotes.hpp) says
// its conditional lines whenever they match: group 0 or 1 answers 1000. quote.force
// (quote_force.hpp): when the original did pick a special line, a waiting forced record
// that is one of this speaker's special lines replaces it, answered 1000 so the generic
// draw stays away (the forced line is taken to fit the situation like the one it replaces:
// the video's lines were drawn by the original in an earlier take).
void load_00121560_func_8022245C(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t record = uint32_t(ctx->r4), slot = uint32_t(ctx->r5);
    if (srw64_game_hooks.quote_pick) srw64_game_hooks.quote_pick(rdram, record);
    srw64_original_battle_quote_pick(rdram, ctx);
    if (srw64_game_hooks.quote_pick) srw64_game_hooks.quote_pick(rdram, 0);
    using namespace srw64::quote_force;
    const int group = int16_t(ctx->r2);
    if (group < 0 || group > 2 || !srw64::guest::valid(slot, 4)) return;
    const int voice = int(srw64::guest::read(rdram, record + 2, 2));
    for (auto& p : pending) {
        const int forced = p.load();
        if (forced < 0 || !in_special(voice, forced)) continue;
        srw64::guest::write16(rdram, slot, uint16_t(forced));
        srw64::guest::write16(rdram, slot + 2, 0xFFFF);
        ctx->r2 = 1000;
        p = -1;
        ++served;
        note_served(forced);
        return;
    }
    if (group <= 1 && srw64::table_window::new_voice(unsigned(voice))) ctx->r2 = 1000;
}
// 80222B14(record, slot, context): the generic quote of a context (0 attack ... 8) drawn at
// random from the speaker's segment (ROM 0x1161C0; docs/data/battle-quotes.md) into the slot
// (record + 0x2C the attack, + 0x848 being hit): slot[0] the record, slot[2] -1. A slot that
// already holds a conditional quote keeps it when a draw over count * 3 / 2 lands past the
// count: one time in three, never with a single line. quote.force
// (quote_force.hpp) writes the first waiting forced record there instead, once, when it is
// one of this speaker's lines for this context; the speaker is the record's voice part (record + 2; the
// sub pilot's for contexts 7 and 8 of a two-seater is not handled).
void load_00121560_func_80222B14(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t record = uint32_t(ctx->r4), slot = uint32_t(ctx->r5);
    const int context = int(uint32_t(ctx->r6) & 0xFFFF);
    srw64_original_generic_quote_draw(rdram, ctx);
    using namespace srw64::quote_force;
    const int voice = int(srw64::guest::read(rdram, record + 2, 2));
    ++seen;
    last_voice = voice; last_context = context;
    last_drawn = int16_t(srw64::guest::read(rdram, slot, 2));
    if (!srw64::guest::valid(slot, 4)) return;
    // A story MOD's battle line (story_mod.hpp battle_quote), unless a debug quote is forced.
    bool forcing = false;
    for (auto& p : pending) forcing = forcing || p.load() >= 0;
    if (!forcing)
        if (const auto line = story::battle_quote(rdram, unsigned(voice), unsigned(context), story_view(rdram, ctx))) {
            srw64::guest::write16(rdram, slot, *line);
            srw64::guest::write16(rdram, slot + 2, 0xFFFF);
            return;
        }
    for (auto& p : pending) {
        const int forced = p.load();
        if (forced < 0 || !in_segment(voice, context, forced)) continue;
        srw64::guest::write16(rdram, slot, uint16_t(forced));
        srw64::guest::write16(rdram, slot + 2, 0xFFFF);
        p = -1;
        ++served;
        note_served(forced);
        return;
    }
}
// The roster entry a unit handle names (801E510C: 0x42 + slot the player's side, 0x60 the
// enemy's, 0x7E the third's; 30 slots a side, 0x14 bytes an entry at 8015E100), and whether
// it still has a unit record (+0xC). A unit an event withdrew during the player's phase
// (Erlich leaves S56 when persuaded, 2026-11-02) keeps its roster flag and its map object
// for the rest of the phase while the record pointer is already 0: the original then reads
// address 0x30 of nothing (a TLB miss on the console, a fault here) as soon as the cursor
// finds the tile.
static bool srw64_roster_unit_gone(const uint8_t* rdram, int handle) {
    if (handle < 0x42 || handle >= 0x7E + 30) return true;   // no handle at all (-1 from 801C2BFC) names no unit either
    const int side = handle >= 0x7E ? 2 : handle >= 0x60 ? 1 : 0, slot = handle - (side == 2 ? 0x7E : side == 1 ? 0x60 : 0x42);
    if (slot >= 30) return true;
    return srw64::guest::read(rdram, 0x8015E100 + uint32_t(side) * 0x258 + uint32_t(slot) * 0x14 + 0xC, 4) == 0;
}
// 801C2BFC(): the handle of the unit under the map cursor, -1 none. One without a record is none.
void load_000AB160_func_801C2BFC(uint8_t* rdram, recomp_context* ctx) {
    srw64_original_unit_under_cursor(rdram, ctx);
    const int handle = int16_t(ctx->r2);
    if (handle != -1 && srw64_roster_unit_gone(rdram, handle)) {
        static unsigned told = 0;
        if (told++ < 3) std::fprintf(stderr, "SRW64_MAP: the cursor is on unit handle %d whose record has gone; treated as empty\n", handle);
        ctx->r2 = -1;
    }
}
// 801F9238(handle, mode, flag): the two-dimensional list input over that unit's record
// (docs/gameplay/original-controls.md). Nothing to list for a unit without one, nor for
// no handle: 801D2FB8 hands it 801C2BFC's answer unchecked, -1 included (801E510C then
// decodes -1 as the third side's slot -127 and the record pointer is read off the roster).
// The list closes on a weapon taken (1) or on B, which answers 2 or, with no flag, closes
// it itself (801CDC9C frees the menu's handles and answers 0); B counts only when neither
// up/down (801612E0 & 0xC00) nor a page turn (80178A08 & 0x300) came first. The weapon
// page's combination line goes with it: the page draws it (801E6410) but only a redraw
// on another weapon or a page reset took it away, so it stayed over the unit menu.
void load_000AB160_func_801F9238(uint8_t* rdram, recomp_context* ctx) {
    if (srw64_roster_unit_gone(rdram, int16_t(ctx->r4))) { ctx->r2 = 0; return; }
    const unsigned held = srw64::guest::read(rdram, 0x801612E0, 2), pressed = srw64::guest::read(rdram, 0x80178A08, 2);
    const bool cancel = !(held & 0xC00) && !(pressed & 0x300) && (pressed & 0x4000);
    srw64_original_list_2d_input(rdram, ctx);
    if (ctx->r2 != 0 || cancel) srw64::map_combo::reset();
}
// 801D2A10(mode): B on a map menu, answered 1 when it backed out. The 攻撃 weapon list
// (state 0x17, 801D2FB8) asks it before its list input, so B there never reaches
// 801F9238: the combination line goes here too.
void load_000AB160_func_801D2A10(uint8_t* rdram, recomp_context* ctx) {
    srw64_original_map_back_out(rdram, ctx);
    if (ctx->r2 != 0) srw64::map_combo::reset();
}
// 80221ACC(table, code, base): code when a combination attack's pair says it, else -1
// (docs/data/battle-quotes.md). The original gathers the pair from the map's participant
// slot (8018B6E8 + D_8025020A x 0x5C, +0x48: unit instances, +0x38 the pilot, +2 the
// character, 0 ends); in the viewer's demo battle the characters come from its choice and
// the rest goes as the original: each one's index (80221A3C; one without ends the list),
// 7 and 9 left out for bases 8300, 8400 and 8500, the table's entry
// [first x stride + second] (stride 10, 8 for 8700, whose sub pilot is not staged) added to
// base, and 0x10 none.
void load_00121560_func_80221ACC(uint8_t* rdram, recomp_context* ctx) {
    unsigned actors[5];
    const int count = srw64_game_hooks.quote_participants ? srw64_game_hooks.quote_participants(rdram, actors, 5) : -1;
    if (count < 0) { srw64_original_combo_quote_pair(rdram, ctx); return; }
    const uint32_t table = uint32_t(ctx->r4);
    const int16_t code = int16_t(ctx->r5), base = int16_t(ctx->r6);
    const bool keep_7_9 = base != 0x206C && base != 0x20D0 && base != 0x2134;
    const int stride = base == 0x21FC ? 8 : 10;
    int list[6], listed = 0;
    for (int n = 0; n < count && listed < 6; ++n) {
        recomp_context c = *ctx;
        c.r4 = int32_t(actors[n]);
        load_00121560_func_80221A3C(rdram, &c);
        const int index = int16_t(c.r2);
        if (index == -1) break;
        if ((index == 7 || index == 9) && !keep_7_9) continue;
        list[listed++] = index;
    }
    int32_t result = -1;
    if (listed >= 2 && listed < 6) {
        const int16_t offset = int16_t(srw64::guest::read(rdram, table + 2 * uint32_t(int16_t(list[0] * stride + list[1])), 2));
        if (offset != 0x10 && code == base + offset) result = code;
    }
    ctx->r2 = result;
}
void resident_func_8008F5C8(uint8_t* rdram, recomp_context* ctx) {
    srw64_original_dialogue_reset(rdram, ctx);
    if (srw64_game_hooks.reset) srw64_game_hooks.reset(rdram);
}
// The short skip (script_skip.hpp). Before the frame's first poll of a skipped script: its dialogue is not shown from here
// on (8008FED4 below), and the page being read when the skip began closes as 3D48 closes
// it (800A34D8: windows 0x22 and 0x1F, both dialogue panels).
static void skip_begin(uint8_t* rdram, recomp_context* ctx, uint32_t owner) {
    auto& s = srw64::script_skip::state();
    if (!srw64::script_skip::skipping(owner)) return;
    if (s.fresh.exchange(false)) {
        auto c = *ctx; c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
        resident_func_800A34D8(rdram, &c);
    }
    s.polling = true;
}
// After it: while the script `owner` is skipped, polls it again in this frame each time a
// command completes or can be completed at once, the way its caller 8009E180 would next
// frame (the returned status goes to engine+0x97C). The loop ends at a command that runs
// its own time, at the script's end, after a stop point, or when the reader ends the skip.
static void skip_polls(uint8_t* rdram, recomp_context* ctx, uint32_t engine, uint32_t owner) {
    namespace skip = srw64::script_skip;
    using srw64::guest::read;
    auto& s = skip::state();
    if (!skip::skipping(owner)) { s.polling = false; return; }
    srw64::guest::write16(rdram, engine + 0x97C, uint16_t(ctx->r2));
    unsigned steps = 0;  // polls of the current command that advance it one call at a time
    for (unsigned i = 0; i < 4000 && skip::skipping(owner); ++i) {
        const uint32_t status = read(rdram, engine + 0x97C, 2), command = read(rdram, owner + 0x24, 2);
        if (status == 0x80 || command == 0x80 || !read(rdram, owner + 0x1C, 4)) break;
        // A handler stays at +0x30 until the next fetch, so this is the command just run.
        if (const char* stop = skip::stop_point(read(rdram, owner + 0x30, 4))) { s.stop = stop; break; }
        const auto how = command ? skip::finish(rdram, owner) : skip::Finish::once;
        if (how == skip::Finish::no) {
            // A command that runs its own time: logged once where it starts, so the
            // commands worth finishing at once can be counted.
            static uint32_t logged = 0;
            const uint32_t at = read(rdram, owner + 0x1C, 4);
            if (at != logged) {
                logged = at;
                fprintf(stderr, "SRW64_SCRIPT_SKIP wait handler=%08X pc=%08X vi=%llu\n", read(rdram, owner + 0x30, 4), at,
                        (unsigned long long)srw64_current_vi());
            }
            break;
        }
        if ((how == skip::Finish::steps || how == skip::Finish::motion) && ++steps > 600) {
            static uint32_t spun = 0;
            const uint32_t at = read(rdram, owner + 0x1C, 4);
            if (at != spun) {
                spun = at;
                fprintf(stderr, "SRW64_SCRIPT_SKIP steps handler=%08X pc=%08X vi=%llu\n", read(rdram, owner + 0x30, 4), at,
                        (unsigned long long)srw64_current_vi());
            }
            break;
        }
        const uint32_t pc = read(rdram, owner + 0x1C, 4), h = read(rdram, owner + 0x30, 4);
        if (how == skip::Finish::motion) {
            auto c = *ctx; c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
            resident_func_80081BFC(rdram, &c);
        }
        ctx->r4 = int32_t(engine); ctx->r5 = int32_t(owner);
        srw64_original_script_step(rdram, ctx);
        srw64::guest::write16(rdram, engine + 0x97C, uint16_t(ctx->r2));
        const bool moved = read(rdram, owner + 0x1C, 4) != pc || read(rdram, owner + 0x24, 2) != command || read(rdram, owner + 0x30, 4) != h;
        if (moved) {
            steps = 0;
            if (std::getenv("SRW64_SCRIPT_SKIP_TRACE"))
                fprintf(stderr, "SRW64_SCRIPT_SKIP run handler=%08X pc=%08X state=%u vi=%llu\n", read(rdram, owner + 0x30, 4),
                        read(rdram, owner + 0x1C, 4), read(rdram, owner + 0x24, 2), (unsigned long long)srw64_current_vi());
        }
        else if (how == skip::Finish::once) break;
    }
    s.polling = false;
    ctx->r2 = int32_t(int16_t(read(rdram, engine + 0x97C, 2)));
}
void resident_func_8009EFDC(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t owner = ctx->r5;
    const uint32_t engine = ctx->r4;
    if (srw64_game_hooks.script_before && srw64_game_hooks.script_before(rdram, owner)) {
        // This is a polling routine: while a reading UI owns the wait, report
        // the unchanged script-engine status using its original return field.
        ctx->r2 = MEM_H(0x97C, ctx->r4);
        return;
    }
    const bool tracing=srw64::script_trace::enabled();
    auto& move_probe=srw64::script_move_probe::instance();
    move_probe.before(rdram,engine,owner);
    srw64::script_trace::Snapshot before;
    if(tracing)before=srw64::script_trace::snapshot(rdram,engine,owner);
    skip_begin(rdram, ctx, owner);
    srw64_original_script_step(rdram, ctx);
    if(tracing)srw64::script_trace::record(engine,owner,before,srw64::script_trace::snapshot(rdram,engine,owner));
    {
        static uint64_t completed=0;
        srw64::script_inject::observe(rdram);
        auto& inject=srw64::script_inject::state();
        uint64_t now,sequence=0;
        {std::lock_guard lock(inject.mutex);now=inject.completed;sequence=inject.completed_sequence;}
        if(now!=completed){completed=now;srw64::state_probe::capture(rdram,"script-inject-complete",uint32_t(sequence));}
    }
    srw64::mini_stage::poll_hook(rdram,owner);
    {const auto view=story_view(rdram,ctx);story::stepped(uint16_t(ctx->r2),rdram,&view);}
    srw64::rule_probe::poll(rdram,ctx,owner);
    srw64::battle_ui_probe::poll(rdram,ctx,owner);
    move_probe.after(rdram,owner);
    skip_polls(rdram,ctx,engine,owner);
    if (srw64_game_hooks.script_after) srw64_game_hooks.script_after(rdram, owner, uint16_t(ctx->r2));
}
void resident_func_8008FED4(uint8_t* rdram, recomp_context* ctx) {
    // A dialogue command's page (panel a0, text a1; 3D3E-3D43 via 8009F4B4). While the
    // short skip runs its script it is read at once and never shown: 3 is the answer the
    // original gives a finished page.
    if (auto& skip = srw64::script_skip::state(); skip.polling) {
        const uint16_t text = uint16_t(ctx->r5);
        if (skip.skipped) {
            // The speaker as the record's header gives it (8008CE54 reads the ROM record).
            auto c = *ctx; c.r29 = int32_t(uint32_t(ctx->r29) - 0x200); c.r4 = text;
            resident_func_8008CE54(rdram, &c);
            skip.skipped(rdram, text, uint16_t(c.r2));
        }
        ctx->r2 = 3;
        return;
    }
    srw64_original_dialogue_show(rdram, ctx);
}
void resident_func_8007E8A8(uint8_t* rdram, recomp_context* ctx) {
    // A sound effect (a0; -1 stops them). The short skip is silent, as the commands it
    // runs in one frame would otherwise sound together; the music still changes.
    if ((srw64::script_skip::active() || srw64_sound_effects_muted) && int32_t(ctx->r4) != -1) return;
    srw64_original_play_sound(rdram, ctx);
}
void resident_func_8009DE7C(uint8_t* rdram, recomp_context* ctx) {
    // Scene registration: a mini stage image replaces the pointer table and buffers first.
    srw64::mini_stage::register_hook(rdram, ctx);
    const unsigned mode = uint16_t(ctx->r4);
    {
        // The stage's own map, if it has one, stands in for the original map it names: its
        // resources (map_mod.hpp) and, in the HD mode, its picture (native_map.cpp).
        const auto name = srw64::mini_stage::custom_map();
        const auto beside = srw64::campaign::story();
        std::shared_ptr<const srw64::map_mod::Map> map;
        try {
            map = srw64::map_mod::activate(name.empty() || beside.empty() ? std::filesystem::path() : beside.parent_path() / "maps" / name);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "SRW64_MAP_MOD_PROBLEM %s\n", error.what());
        }
        if (map) {
            srw64::hdmap::set_override(map->numbers[0], map->hd ? map->folder : std::filesystem::path());
            std::fprintf(stderr, "SRW64_MAP_MOD %s in place of resources %u/%u/%u%s\n", name.c_str(), map->numbers[0], map->numbers[1], map->numbers[2], map->hd ? ", HD" : "");
        } else srw64::hdmap::clear_override();
    }
    srw64_original_script_register(rdram, ctx);
    // A campaign's stages have their own events (campaign/story.json); the main story's
    // packages' events stay out of the scenes it borrows.
    story::set_campaign(srw64::campaign::id(), srw64::campaign::story());
    const auto view = story_view(rdram, ctx);
    story::registered(rdram, mode, &view);
}
void resident_func_800A4790(uint8_t* rdram, recomp_context* ctx) {
    // Every story variable set to 3: a new game (the protagonist select, 801C69E4).
    srw64_original_variables_reset(rdram, ctx);
    story::new_game();
    srw64::randomizer::start([&](uint32_t at, uint16_t v) {srw64::guest::write16(rdram, at, v);});
}
// A story event just started: the combined units it builds, before its first step.
static void story_builds(uint8_t* rdram, const recomp_context* ctx) {
    for (const unsigned unit : story::take_builds()) {
        auto c = *ctx;
        srw64::mod_combine::build(rdram, &c, unit, resident_func_800A6E68, resident_func_800A5254);
    }
}
void resident_func_8009E3B0(uint8_t* rdram, recomp_context* ctx) {
    // The poll scans event types [a1, a2) of its phase; story MODs' come after the original's.
    const unsigned from = uint16_t(ctx->r5), to = uint16_t(ctx->r6);
    const auto saved = *ctx;
    auto start = [&](uint32_t owner) { story_start(rdram, &saved, owner); };
    const auto view = story_view(rdram, &saved);
    if (srw64::guest::read(rdram, story::engine + story::f_status, 2) < 0x2000) story::observe(view, false);
    if (story::persuaded(rdram, start, &view)) { story_builds(rdram, &saved); ctx->r2 = -1; return; }
    srw64_original_event_scan(rdram, ctx);
    story::scan(rdram, from, to, story_view(rdram, &saved), start);
    story_builds(rdram, &saved);
}
void resident_func_800A4634(uint8_t* rdram, recomp_context* ctx) {
    // Whether the unit in +0x9A8 may persuade (its menu, then the command): a story MOD's
    // persuasion when the original has none.
    const auto saved = *ctx;
    srw64_original_persuade_check(rdram, ctx);
    if (int16_t(ctx->r2) != -1) return;
    const int pilot = story::persuasion(rdram, story_view(rdram, &saved), [&](unsigned who) {   // 800A2BF4
        auto c = story_call(&saved); c.r4 = int32_t(who); resident_func_800A2BF4(rdram, &c); return uint32_t(c.r2);
    });
    if (pilot >= 0) ctx->r2 = pilot;
}
void resident_func_8009EDB8(uint8_t* rdram, recomp_context* ctx) {
    // The opening, set-up and end events: story MODs' follow the original's.
    story::special(rdram, story_view(rdram, ctx));
    story_builds(rdram, ctx);
    srw64_original_special_event(rdram, ctx);
}
void load_000AB160_func_80209D6C(uint8_t* rdram, recomp_context* ctx) {
    srw64_original_stage_map_select(rdram, ctx);
    srw64::mini_stage::map_hook(rdram);
}
// Optional rule fixes (rule_fixes.hpp). Unless the run enables a fix, each
// wrapper only calls the original routine.
void load_000AB160_func_801E1F08(uint8_t* rdram, recomp_context* ctx) {
    // 聖戦士 evade bonus. The original body is empty, so callers read the flag bit
    // still in v0 (0x20) as a fixed 32 at every level.
    if (rules::enabled(rules::seisenshi_level)) ctx->r2 = rules::level_bonus(rdram, uint32_t(ctx->r5));
    else srw64_original_seisenshi_bonus(rdram, ctx);
}
void load_000AB160_func_801E1F10(uint8_t* rdram, recomp_context* ctx) {
    // 超能力 hit and evade bonus; same empty body, so a fixed 64 (flag 0x40).
    if (rules::enabled(rules::esp_level)) ctx->r2 = rules::level_bonus(rdram, uint32_t(ctx->r5));
    else srw64_original_esp_bonus(rdram, ctx);
}
void load_000AB160_func_801E1D64(uint8_t* rdram, recomp_context* ctx) {
    // 底力 bonus. a0 is 2 for attacker hit, 1 for defender evade and 0 for the
    // critical rate; the original ignores it, so all three get the same value.
    const uint32_t kind = uint32_t(ctx->r4);
    if (rules::enabled(rules::potential_bands))
        ctx->r2 = rules::potential_bonus(rdram, uint32_t(ctx->r5), uint32_t(ctx->r6), true);
    else srw64_original_potential_bonus(rdram, ctx);
    if (rules::enabled(rules::potential_half) && kind != 0) ctx->r2 = uint32_t(ctx->r2) / 2;
}
void load_000AB160_func_801F4384(uint8_t* rdram, recomp_context* ctx) {
    // Battle hit rate from participant slot a0 against slot a1.
    const auto attacker = rules::participant(rdram, uint32_t(ctx->r4));
    const auto defender = rules::participant(rdram, uint32_t(ctx->r5));
    const bool cap = rules::enabled(rules::limit_cap);
    {
        rules::StatCap hit(rdram, attacker.pilot, attacker.unit, rules::pilot_hit, cap);
        rules::StatCap evade(rdram, defender.pilot, defender.unit, rules::pilot_evade, cap);
        srw64_original_battle_hit_rate(rdram, ctx);
    }
    srw64::rule_probe::observe(rdram, "battle", attacker, defender, int16_t(ctx->r2));
}
void load_000AB160_func_801F5628(uint8_t* rdram, recomp_context* ctx) {
    // Battle damage from participant slot a0 against slot a1: +0x08 weapon,
    // +0x0C pilot. 聖戦士 adds nothing here in the original.
    const uint32_t base = rules::participants + (uint32_t(ctx->r4) & 0xFF) * rules::participant_size;
    const uint32_t weapon = rules::read(rdram, base + 0x08, 4), pilot = rules::read(rdram, base + 0x0C, 4);
    const uint32_t bonus = rules::enabled(rules::aura_slash_power) ? rules::aura_slash_bonus(rdram, pilot, weapon) : 0;
    rules::WeaponPower power(rdram, weapon, bonus);
    const unsigned slot = uint32_t(ctx->r4) & 0xFF;
    srw64::overkill::begin();
    srw64_original_battle_damage(rdram, ctx);
    srw64::overkill::end(slot, cheats::active() & cheats::real_damage);
}
// 801F5ACC, generated (generate_cpu.py): the damage before the 65535 cap.
int32_t srw64_damage_real(float damage, int32_t cap_bits) {
    srw64::overkill::seen(damage);
    return cap_bits;
}
void load_000AB160_func_801F7204(uint8_t* rdram, recomp_context* ctx) {
    // The special defenses (a0 the defender, a1 the attacker) on the attacker's damage.
    const unsigned slot = uint32_t(ctx->r5) & 0xFF;
    const uint32_t field = srw64::overkill::field(slot);
    const uint32_t before = srw64::guest::read(rdram, field, 2);
    srw64_original_battle_defense(rdram, ctx);
    const uint32_t after = srw64::guest::read(rdram, field, 2), held = srw64::overkill::defended(slot, before, after);
    if (held != after) srw64::guest::write16(rdram, field, uint16_t(held));
}
void load_000AB160_func_801F5B78(uint8_t* rdram, recomp_context* ctx) {
    // てかげん and the scripted survivals (a0 the attacker, a2 the damage, returned).
    const unsigned slot = uint32_t(ctx->r4) & 0xFF, before = uint32_t(ctx->r6) & 0xFFFF;
    srw64_original_battle_spare(rdram, ctx);
    srw64::overkill::spared(slot, before, uint32_t(ctx->r2) & 0xFFFF);
}
void load_000AB160_func_801F60D4(uint8_t* rdram, recomp_context* ctx) {
    // One crew member's EXP from a battle (cheats.hpp reward modes).
    srw64_original_battle_exp(rdram, ctx);
    ctx->r2 = int32_t(cheats::multiplied(cheats::exp_halves(cheats::active()), uint32_t(ctx->r2)));
}
void load_000AB160_func_801F6588(uint8_t* rdram, recomp_context* ctx) {
    // A kill's money.
    srw64_original_battle_funds(rdram, ctx);
    ctx->r2 = int32_t(cheats::multiplied(cheats::money_halves(cheats::active()), uint32_t(ctx->r2)));
}
void load_000AB160_func_80203418(uint8_t* rdram, recomp_context* ctx) {
    // Damage estimate for AI target and weapon choice: a1 weapon, a2 attacker pilot.
    const uint32_t weapon = uint32_t(ctx->r5), pilot = uint32_t(ctx->r6);
    const uint32_t bonus = rules::enabled(rules::aura_slash_power) ? rules::aura_slash_bonus(rdram, pilot, weapon) : 0;
    rules::WeaponPower power(rdram, weapon, bonus);
    srw64_original_damage_estimate(rdram, ctx);
}
void load_000AB160_func_80204254(uint8_t* rdram, recomp_context* ctx) {
    // Hit estimate for target and weapon choice: a2/a3 attacker pilot/unit,
    // stack +0x14/+0x18 defender pilot/unit.
    const uint32_t sp = uint32_t(ctx->r29);
    const rules::Combatant attacker{uint32_t(ctx->r6), uint32_t(ctx->r7)};
    const rules::Combatant defender{rules::read(rdram, sp + 0x14, 4), rules::read(rdram, sp + 0x18, 4)};
    const bool cap = rules::enabled(rules::limit_cap);
    {
        rules::StatCap hit(rdram, attacker.pilot, attacker.unit, rules::pilot_hit, cap);
        rules::StatCap evade(rdram, defender.pilot, defender.unit, rules::pilot_evade, cap);
        srw64_original_hit_estimate(rdram, ctx);
    }
    srw64::rule_probe::observe(rdram, "estimate", attacker, defender, int16_t(ctx->r2));
}
void load_000AB160_func_8020ABB4(uint8_t* rdram, recomp_context* ctx) {
    // One deployment record (a0) becomes a unit on the map. With a boss dummy rule
    // on, the record's dummy count is scaled for this call only.
    rules::DummyScale dummies(rdram, uint32_t(ctx->r4));
    srw64_original_deploy_record(rdram, ctx);
}
void resident_func_800A5054(uint8_t* rdram, recomp_context* ctx) {
    // Wing pilot kill restore into the new pilot record in a0. Always on (BUG05):
    // on a non-player record the original writes the pilot's kills into the field
    // the game reads as the dummy count.
    if (!srw64::base_fixes::player_pilot(uint32_t(ctx->r4))) return;
    srw64_original_wing_kill_restore(rdram, ctx);
}
void resident_func_800AA8F4(uint8_t* rdram, recomp_context* ctx) {
    // Upgrade inheritance on a machine swap: a0 the new machine, a1 the saved
    // weapons of the predecessor, a2 their count. The original moves a weapon's
    // level only when the ROM map lists it; with the rule on, three missing pairs
    // are written afterwards, before the caller's 800AAB5C recomputes power.
    const uint32_t unit = uint32_t(ctx->r4), saved = uint32_t(ctx->r5);
    const int count = int16_t(ctx->r6);
    srw64_original_weapon_inherit(rdram, ctx);
    rules::inherit_missing_weapons(rdram, unit, saved, count);
    // A package's new unit: its weapons' (new, old) pairs (mod_units.hpp), whatever the ROM's
    // map lists; the levels only, as the map's rows move them.
    if (count > 0 && srw64::guest::valid(unit, 0x54))
        for (const auto& [to, from] : srw64::mod_data::carries(uint16_t(srw64::guest::read(rdram, unit + 2, 2))))
            if (const int level = rules::saved_weapon_level(rdram, saved, count, uint16_t(from)); level >= 0)
                rules::write_weapon_level(rdram, unit, uint16_t(to), uint8_t(level));
    srw64::ew_weapons::inherit(rdram, unit, saved, count);   // an EW machine's TV weapons (ew_weapons.hpp)
    srw64::upgrade_page::inherited(rdram, unit, saved, count);   // unified weapon levels (upgrade_page.hpp)
}
// 800AA814(new unit): its row in the predecessor table D_800CA3A0, -1 when none; the swap
// (800AAD28, 800A9A70) reads the old unit from that row. A package's new unit is in no row:
// the host writes its pair into a row no script reaches (127 -> 128) and answers with that.
void resident_func_800AA814(uint8_t* rdram, recomp_context* ctx) {
    const unsigned unit = uint16_t(ctx->r4);
    if (const auto from = srw64::mod_data::predecessor(unit)) {
        const uint32_t row = srw64::mod_units::predecessor_table + srw64::mod_units::borrowed_predecessor_row * 4;
        srw64::guest::write16(rdram, row, uint16_t(unit));
        srw64::guest::write16(rdram, row + 2, uint16_t(*from));
        ctx->r2 = srw64::mod_units::borrowed_predecessor_row;
        return;
    }
    srw64_original_predecessor_row(rdram, ctx);
}
// Upgrade limits (upgrade_rules.hpp, docs/gameplay/upgrade-limits.md). With the cap-break
// rule off and no unit above its cap, every scope below leaves memory unchanged.
void resident_func_800A5254(uint8_t* rdram, recomp_context* ctx) {
    // Stat and weapon power recompute for the unit in a0. The original rewrites the
    // cap (+0x51) from the ROM record, so an upgrade-screen scope's cap is put back.
    const uint32_t unit = uint32_t(ctx->r4);
    upgrades::before_recompute(rdram, unit);
    srw64_original_unit_stats(rdram, ctx);
    upgrades::after_recompute(rdram, unit);
}
void resident_func_800A5F84(uint8_t* rdram, recomp_context* ctx) {
    // Twin-weapon sync (a0 unit, a1 weapon), called by 801D1100 between the level
    // increment and its "level == cap" test for full-upgrade weapons.
    const uint32_t unit = uint32_t(ctx->r4), weapon = uint32_t(ctx->r5);
    srw64_original_weapon_twin_sync(rdram, ctx);
    upgrades::steer_unlock(rdram, unit, weapon);
}
// The intermission overlay's input latch: 801C45BC fills D_801DD62C (four ports) every
// frame with the pressed edges and held repeats. The original steps read it to move their
// cursors and to free and redraw the texts they drew (801CD0CC, 801CD268, 801C6680...).
// On a screen a native page built those texts were never drawn: the counts and handles
// there are whatever another overlay left. On the frame the dispatcher (801D8D20) changes
// screens it latches the input, builds the new screen and runs its step: the page opens
// after the input was read, so a press on that frame reached 801CD268, which freed up to a
// stale negative count, out of RDRAM (the 武器改造 crash in 0.4.2/0.4.3). Such a screen's
// steps see no latch; the pages move the cursors themselves.
namespace {
bool native_screen = false;
bool native_built(bool native) { native_screen = native; return native; }
void quiet_latch(uint8_t* rdram) {
    if (native_screen) for (uint32_t port = 0; port < 4; ++port) srw64::guest::write16(rdram, 0x801DD62C + 2 * port, 0);
}
}
// The machine lists of ユニット改造 / 武器改造 and the five-stat screen: the native
// page (upgrade_page.cpp) may build them without drawing and answer their steps.
void load_0008F4B0_func_801CF388(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.upgrade_list_build && srw64_game_hooks.upgrade_list_build(rdram, ctx, false))) return;
    srw64_original_upgrade_list_open(rdram, ctx);
}
void load_0008F4B0_func_801CF564(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.upgrade_list_step && srw64_game_hooks.upgrade_list_step(rdram, ctx, srw64_original_upgrade_list_step)) return;
    srw64_original_upgrade_list_step(rdram, ctx);
}
void load_0008F4B0_func_801D03D0(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.upgrade_list_build && srw64_game_hooks.upgrade_list_build(rdram, ctx, true))) return;
    srw64_original_weapon_list_open(rdram, ctx);
}
void load_0008F4B0_func_801D04A4(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.upgrade_list_step && srw64_game_hooks.upgrade_list_step(rdram, ctx, srw64_original_weapon_list_step)) return;
    srw64_original_weapon_list_step(rdram, ctx);
}
void load_0008F4B0_func_801CF680(uint8_t* rdram, recomp_context* ctx) {
    // Upgrade screen set-up; prints the unit's cap.
    upgrades::Scope scope(rdram, upgrades::Policy::decide);
    if (native_built(srw64_game_hooks.upgrade_stats_build && srw64_game_hooks.upgrade_stats_build(rdram, ctx))) return;
    srw64_original_upgrade_open(rdram, ctx);
}
void load_0008F4B0_func_801C80E0(uint8_t* rdram, recomp_context* ctx) {
    // Five stats: values, next-level preview and gauges.
    if (srw64_game_hooks.upgrade_stats_view && srw64_game_hooks.upgrade_stats_view(rdram)) return;
    upgrades::Scope scope(rdram, upgrades::Policy::stats_view);
    srw64_original_upgrade_stats_view(rdram, ctx);
}
void load_0008F4B0_func_801CF988(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    // Five stats: cursor, price, "can upgrade" and the confirmed upgrade.
    upgrades::Scope scope(rdram, upgrades::Policy::decide);
    if (srw64_game_hooks.upgrade_stats_step && srw64_game_hooks.upgrade_stats_step(rdram, ctx)) return;
    srw64_original_upgrade_stats_step(rdram, ctx);
}
void load_0008F4B0_func_801CF85C(uint8_t* rdram, recomp_context* ctx) {
    // EW swap once all five stats reach the cap: always the original cap.
    upgrades::Scope scope(rdram, upgrades::Policy::original);
    srw64_original_upgrade_ew_check(rdram, ctx);
}
void load_0008F4B0_func_801D0600(uint8_t* rdram, recomp_context* ctx) {
    // 武器改造 weapon list build, with the full-upgrade bonus message.
    if (native_built(srw64_game_hooks.weapon_list_build && srw64_game_hooks.weapon_list_build(rdram, ctx))) return;
    srw64_original_weapon_screen_open(rdram, ctx);
}
void load_0008F4B0_func_801D087C(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.weapon_list_step && srw64_game_hooks.weapon_list_step(rdram, ctx)) return;
    srw64_original_weapon_screen_step(rdram, ctx);
}
void load_0008F4B0_func_801D0C7C(uint8_t* rdram, recomp_context* ctx) {
    // Selected weapon: price, power preview, gauge, "cannot upgrade further".
    upgrades::Scope scope(rdram, upgrades::Policy::weapon);
    if (native_built(srw64_game_hooks.weapon_confirm_build && srw64_game_hooks.weapon_confirm_build(rdram, ctx))) return;
    srw64_original_upgrade_weapon_view(rdram, ctx);
}
void load_0008F4B0_func_801D1100(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    // Selected weapon: the confirmed upgrade and full-upgrade weapons.
    upgrades::Scope scope(rdram, upgrades::Policy::weapon);
    if (srw64_game_hooks.weapon_confirm_step && srw64_game_hooks.weapon_confirm_step(rdram, ctx)) return;
    srw64_original_upgrade_weapon_step(rdram, ctx);
}
// 強化パーツ: the machine list, the slots/inventory screen and the owned-copies
// screen; the native page (parts_page.cpp) builds them without drawing and
// answers their steps.
void load_0008F4B0_func_801D4A00(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.parts_build && srw64_game_hooks.parts_build(rdram, ctx, 7))) return;
    srw64_original_parts_list_open(rdram, ctx);
}
void load_0008F4B0_func_801D4A98(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.parts_step && srw64_game_hooks.parts_step(rdram, ctx, 7, srw64_original_parts_list_step)) return;
    srw64_original_parts_list_step(rdram, ctx);
}
void load_0008F4B0_func_801D4BEC(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.parts_build && srw64_game_hooks.parts_build(rdram, ctx, 18))) return;
    srw64_original_parts_slots_open(rdram, ctx);
}
void load_0008F4B0_func_801D4C94(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.parts_step && srw64_game_hooks.parts_step(rdram, ctx, 18, srw64_original_parts_slots_step)) return;
    srw64_original_parts_slots_step(rdram, ctx);
}
void load_0008F4B0_func_801D5168(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.parts_build && srw64_game_hooks.parts_build(rdram, ctx, 19))) return;
    srw64_original_parts_holders_open(rdram, ctx);
}
void load_0008F4B0_func_801D51EC(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.parts_step && srw64_game_hooks.parts_step(rdram, ctx, 19, srw64_original_parts_holders_step)) return;
    srw64_original_parts_holders_step(rdram, ctx);
}
// ユニット能力／パイロット能力 (ability_page.cpp): the two lists, the unit page, its
// weapon list and the pilot page, built without drawing and stepped by the page.
void load_0008F4B0_func_801D14BC(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.ability_build && srw64_game_hooks.ability_build(rdram, ctx, 4))) return;
    srw64_original_ability_unit_list_open(rdram, ctx);
}
void load_0008F4B0_func_801D1554(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.ability_step && srw64_game_hooks.ability_step(rdram, ctx, 4, srw64_original_ability_unit_list_step)) return;
    srw64_original_ability_unit_list_step(rdram, ctx);
}
void load_0008F4B0_func_801D16D8(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.ability_build && srw64_game_hooks.ability_build(rdram, ctx, 13))) return;
    srw64_original_ability_unit_open(rdram, ctx);
}
void load_0008F4B0_func_801D2030(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.ability_step && srw64_game_hooks.ability_step(rdram, ctx, 13, srw64_original_ability_unit_step)) return;
    srw64_original_ability_unit_step(rdram, ctx);
}
void load_0008F4B0_func_801D2144(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.ability_build && srw64_game_hooks.ability_build(rdram, ctx, 14))) return;
    srw64_original_ability_weapons_open(rdram, ctx);
}
void load_0008F4B0_func_801D21F8(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.ability_step && srw64_game_hooks.ability_step(rdram, ctx, 14, srw64_original_ability_weapons_step)) return;
    srw64_original_ability_weapons_step(rdram, ctx);
}
void load_0008F4B0_func_801D22E0(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.ability_build && srw64_game_hooks.ability_build(rdram, ctx, 5))) return;
    srw64_original_ability_pilot_list_open(rdram, ctx);
}
void load_0008F4B0_func_801D2378(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.ability_step && srw64_game_hooks.ability_step(rdram, ctx, 5, srw64_original_ability_pilot_list_step)) return;
    srw64_original_ability_pilot_list_step(rdram, ctx);
}
void load_0008F4B0_func_801D2480(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.ability_build && srw64_game_hooks.ability_build(rdram, ctx, 15))) return;
    srw64_original_ability_pilot_open(rdram, ctx);
    // The original page (801C936C) is drawn: the pilot's kills left of the LRZ hint.
    srw64::ui_text::clear_small();
    const uint32_t pilot = 0x80172F40 + srw64::guest::read(rdram, 0x801DEC5C, 4) * 0x4C;
    srw64::pilot_kills::draw(rdram, ctx, pilot, 0x78, 0x10, 70, [&] { return srw64::pilot_kills::intermission_handle(rdram, ctx); });
    // The 二回行動 crown (text 0x44B, as the map's unit window draws it in palette 3) for a
    // pilot with two actions a phase (+0x34): the level row has no room (レベル 192, its value
    // 216, NEXT 240), so it stands at the right end of the name row, x 280 of the 299 box.
    if (srw64::guest::valid(pilot, 0x4C) && srw64::guest::read(rdram, pilot + 0x34, 1) >= 2)
        if (const int8_t handle = srw64::pilot_kills::intermission_handle(rdram, ctx); handle >= 0)
            srw64::pilot_kills::call(rdram, ctx, resident_func_8008D0E8, uint32_t(int32_t(handle)), srw64::enemy_pilot_page::text_crown, 280, 40, srw64::enemy_pilot_page::palette_crown);
}
void load_0008F4B0_func_801D24C8(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.ability_step && srw64_game_hooks.ability_step(rdram, ctx, 15, srw64_original_ability_pilot_step)) return;
    srw64_original_ability_pilot_step(rdram, ctx);
}
// Every SRAM transfer (docs/design/save-slots-autosave.md §1.1): extended slots are
// answered by the save store, cartridge writes are followed by it.
void resident_func_80090E5C(uint8_t* rdram, recomp_context* ctx) {
    if (srw64_game_hooks.sram_transfer &&
        srw64_game_hooks.sram_transfer(rdram, uint8_t(ctx->r4), uint32_t(ctx->r5), uint32_t(ctx->r6), uint32_t(ctx->r7))) return;
    srw64_original_sram_transfer(rdram, ctx);
}
// データセーブ (save_page.cpp): the medium choice and the slot page, built without
// drawing; the page runs the state machine and calls the original write routines.
void load_0008F4B0_func_801CEA30(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.save_build && srw64_game_hooks.save_build(rdram, ctx, 1))) return;
    srw64_original_save_choice_open(rdram, ctx);
}
void load_0008F4B0_func_801CEABC(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.save_step && srw64_game_hooks.save_step(rdram, ctx, 1, srw64_original_save_choice_step)) return;
    srw64_original_save_choice_step(rdram, ctx);
}
void load_0008F4B0_func_801CECE8(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.save_build && srw64_game_hooks.save_build(rdram, ctx, 9))) return;
    srw64_original_save_slots_open(rdram, ctx);
}
void load_0008F4B0_func_801CEEF8(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.save_step && srw64_game_hooks.save_step(rdram, ctx, 9, srw64_original_save_slots_step)) return;
    srw64_original_save_slots_step(rdram, ctx);
}
// のりかえ (swap_page.cpp): the pilot / fairy lists, the target lists and the confirm
// page, built without drawing and stepped by the page; the swap is the original's.
void load_0008F4B0_func_801D25A4(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.swap_build && srw64_game_hooks.swap_build(rdram, ctx, 6))) return;
    srw64_original_swap_pilots_open(rdram, ctx);
}
void load_0008F4B0_func_801D263C(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.swap_step && srw64_game_hooks.swap_step(rdram, ctx, 6, srw64_original_swap_pilots_step)) return;
    srw64_original_swap_pilots_step(rdram, ctx);
}
void load_0008F4B0_func_801D2758(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.swap_build && srw64_game_hooks.swap_build(rdram, ctx, 16))) return;
    srw64_original_swap_targets_open(rdram, ctx);
}
void load_0008F4B0_func_801D2A24(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.swap_step && srw64_game_hooks.swap_step(rdram, ctx, 16, srw64_original_swap_targets_step)) return;
    srw64_original_swap_targets_step(rdram, ctx);
}
void load_0008F4B0_func_801D2B64(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.swap_build && srw64_game_hooks.swap_build(rdram, ctx, 17))) return;
    srw64_original_swap_confirm_open(rdram, ctx);
}
void load_0008F4B0_func_801D3A90(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.swap_step && srw64_game_hooks.swap_step(rdram, ctx, 17, srw64_original_swap_confirm_step)) return;
    srw64_original_swap_confirm_step(rdram, ctx);
}
void load_0008F4B0_func_801D4164(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.swap_build && srw64_game_hooks.swap_build(rdram, ctx, 20))) return;
    srw64_original_swap_fairies_open(rdram, ctx);
}
void load_0008F4B0_func_801D41FC(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.swap_step && srw64_game_hooks.swap_step(rdram, ctx, 20, srw64_original_swap_fairies_step)) return;
    srw64_original_swap_fairies_step(rdram, ctx);
}
void load_0008F4B0_func_801D42FC(uint8_t* rdram, recomp_context* ctx) {
    if (native_built(srw64_game_hooks.swap_build && srw64_game_hooks.swap_build(rdram, ctx, 21))) return;
    srw64_original_swap_fairy_targets_open(rdram, ctx);
}
void load_0008F4B0_func_801D4578(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    if (srw64_game_hooks.swap_step && srw64_game_hooks.swap_step(rdram, ctx, 21, srw64_original_swap_fairy_targets_step)) return;
    srw64_original_swap_fairy_targets_step(rdram, ctx);
}
// 80090778(status): osPfsIsPlug into a port bit mask, then per port +0x74 plugged and
// +0x78 absent (stride 0x7C); an error marks every port both. The recomp runtime's
// osPfsIsPlug aborts (the データセーブ slot screen dies in it), so answer the success
// case with no Controller Pak anywhere: the game then keeps to its SRAM path.
void resident_func_80090778(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t status = uint32_t(ctx->r4);
    for (unsigned port = 0; port < 4; ++port) {
        srw64::guest::write32(rdram, status + 0x74 + port * 0x7C, 0);
        srw64::guest::write32(rdram, status + 0x78 + port * 0x7C, 1);
    }
    ctx->r2 = 0;
}
// Upgrade refund (upgrade_refund.hpp): the story routines that delete a player's
// machine open a scope, and the deletion inside it pays the upgrades back.
// MOD music (music.hpp, docs/design/audio-mods.md): a replaced song stops the original
// and plays from the package; fades and the "still playing" question follow it.
void resident_func_8007E810(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64::music::play(rdram, ctx)) srw64_original_play_song(rdram, ctx);
}
void resident_func_8007E87C(uint8_t* rdram, recomp_context* ctx) {
    srw64::music::fade(rdram, ctx);
    srw64_original_fade_song(rdram, ctx);
}
void resident_func_80077AD0(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64::music::playing(rdram, ctx)) srw64_original_song_playing(rdram, ctx);
}
void load_000AB160_func_801E07C4(uint8_t* rdram, recomp_context* ctx) {
    if (!srw64::music::battle(rdram, ctx)) srw64_original_battle_song(rdram, ctx);
}
void resident_func_800AAD28(uint8_t* rdram, recomp_context* ctx) {
    // Registration (a1 the new machine): its predecessor's levels move to it, so
    // deleting that instance here is not a loss.
    refund::Registration registration(rdram, int16_t(ctx->r5));
    // Freeing the old machine unequips its parts (parts_carry.hpp); with the carry
    // rule on they go back on the successor once it exists.
    const auto carry = parts_carry::capture(rdram, int16_t(ctx->r4), int16_t(ctx->r5));
    const uint16_t registered_pilot = uint16_t(ctx->r4), registered_unit = uint16_t(ctx->r5);
    srw64_original_unit_register(rdram, ctx);
    // A package's new unit with a crew (mod_units.hpp "crew"): the original takes a crew from
    // its table D_800CA418, which has no room; registered with the crew's first pilot, the
    // others join it as the story MOD's crew step does (story_mod.hpp set_crew).
    if (const auto crew = srw64::mod_data::crew(registered_unit); crew.size() > 1 && crew.front() == registered_pilot)
        srw64::story_mod::set_crew(rdram, registered_unit, crew);
    // The new machine has its ROM slot count until the next frame's cheat write.
    cheats::hold_slots(rdram);
    if (const auto carried = parts_carry::apply(rdram, carry)) {
        // The same propagation the parts screen runs after a slot changes.
        auto c = *ctx;
        c.r29 = int32_t(uint32_t(ctx->r29) - 0x200);
        c.r4 = int32_t(parts_carry::instance_of(rdram, carried->unit));
        c.r5 = 1;
        resident_func_800A5924(rdram, &c);
        parts_carry::record(carry, *carried);
    }
}
void resident_func_800AA464(uint8_t* rdram, recomp_context* ctx) {
    // Pilot a0 leaves machine a1; the instance numbered a2 is deleted (3D5A modes
    // 3000/4000, or a registration's old machine).
    refund::Removal removal(refund::Source::removal);
    srw64_original_unit_remove(rdram, ctx);
}
void resident_func_800AB808(uint8_t* rdram, recomp_context* ctx) {
    // 3D6A mode 3, the ゴッドマーズ merge: ガイヤー is deleted without passing anything on.
    refund::Removal removal(refund::Source::merge);
    srw64_original_unit_merge(rdram, ctx);
}
void resident_func_800AA3C4(uint8_t* rdram, recomp_context* ctx) {
    // Frees the machine instance in a0, its weapons and pilot links. Sales and map
    // removals call this outside the scopes above and are never refunded.
    const auto paid = refund::before_delete(rdram, uint32_t(ctx->r4));
    srw64_original_unit_delete(rdram, ctx);
    if (paid && srw64_game_hooks.refund) srw64_game_hooks.refund(rdram, paid->unit, paid->cost.total());
}
void load_00107BF0_func_801C2600(uint8_t* rdram, recomp_context* ctx) {
    // Sale price of the unit in a0, a1 its row in the sale table.
    const uint32_t row = uint32_t(int8_t(ctx->r5));
    srw64_original_sale_price(rdram, ctx);
    ctx->r2 = int32_t(upgrades::clamp_sale_price(rdram, row, uint32_t(ctx->r2)));
}
// Link Battler (link_battler.hpp, docs/gameplay/link-battler.md). The host has no
// Transfer Pak, so the resident Game Boy pak driver answers as a Link Battler cartridge
// that is always inserted, and its SRAM is the block link::prepare made. Every routine
// reports success (0) in v0.
void resident_func_80090F44(uint8_t* rdram, recomp_context* ctx) {ctx->r2 = 0;}   // init + read header
void resident_func_80090FA0(uint8_t* rdram, recomp_context* ctx) {ctx->r2 = 0;}   // status
void resident_func_80090FC4(uint8_t* rdram, recomp_context* ctx) {ctx->r2 = 0;}   // power a0
void resident_func_800910C4(uint8_t* rdram, recomp_context* ctx) {ctx->r2 = 0;}   // title is S ROBOT LB
void resident_func_80091120(uint8_t* rdram, recomp_context* ctx) {ctx->r2 = 0;}   // enable cartridge RAM
void resident_func_80091284(uint8_t* rdram, recomp_context* ctx) {
    // a0 write, a1 linear SRAM address, a2 buffer, a3 length.
    srw64::link::transfer(rdram, uint32_t(ctx->r4) != 0, uint16_t(ctx->r5), uint32_t(ctx->r6), uint16_t(ctx->r7));
    ctx->r2 = 0;
}
void load_0008F4B0_func_801D6FF4(uint8_t* rdram, recomp_context* ctx) {
    // リンク screen set-up; it reads the cartridge. With the native series page up, the
    // set-up waits until the player has chosen what to link (link_page.cpp).
    if (srw64_game_hooks.link_begin && srw64_game_hooks.link_begin(rdram)) return;
    srw64::link::prepare(rdram, 0);
    srw64_original_link_open(rdram, ctx);
}
void load_0008F4B0_func_801CDFB0(uint8_t* rdram, recomp_context* ctx) {
    // インターミッション menu build: panels, numbers, cursor. The native page shows them.
    if (native_built(srw64_game_hooks.intermission_build && srw64_game_hooks.intermission_build(rdram, ctx))) return;
    srw64_original_intermission_menu_build(rdram, ctx);
    // The row of ours before 次のマップへ (intermission_row.hpp).
    namespace im = srw64::intermission_row;
    make_title_row(rdram, ctx, im::text_next, im::label_x, im::make_room(rdram));
}
// A W Gundam whose EW swap no payment can reach any more (upgrades::stuck_ew, issue #34):
// the original check, as the confirmed five-stat upgrade calls it. An instance the swap
// left in place (800AAD28 found nothing to do) is not tried again.
static void repair_stuck_ew(uint8_t* ram,recomp_context* ctx) {
    using srw64::guest::read;
    static std::set<uint32_t> failed;
    for (const uint32_t unit : upgrades::stuck_ew(ram)) {
        if (failed.count(unit)) continue;
        const uint16_t from = uint16_t(read(ram, unit + upgrades::unit_number, 2));
        auto c = *ctx; c.r29 = int32_t(uint32_t(ctx->r29) - 0x200); c.r4 = int32_t(unit);
        load_0008F4B0_func_801CF85C(ram, &c);
        const int16_t to = int16_t(uint16_t(c.r2));
        const bool done = to != 999 && !(read(ram, unit, 1) && read(ram, unit + upgrades::unit_number, 2) == from);
        if (!done) failed.insert(unit);
        std::fprintf(stderr, "SRW64_UPGRADE_EW {\"action\":\"stuck\",\"from\":%u,\"to\":%d,\"done\":%s}\n", from, int(to), done ? "true" : "false");
        if (done && srw64_game_hooks.refitted) srw64_game_hooks.refitted(ram, from, uint16_t(to));
    }
}
void load_0008F4B0_func_801CE19C(uint8_t* rdram, recomp_context* ctx) {
    quiet_latch(rdram);
    repair_daitarn(rdram,ctx,srw64::base_fixes::daitarn_old_save(rdram));
    repair_legacy_combine(rdram,ctx);
    repair_stuck_ew(rdram,ctx);
    repair_ew_weapons(rdram,ctx);
    if (srw64_game_hooks.cheats_intermission) srw64_game_hooks.cheats_intermission(rdram, ctx);
    if (srw64_game_hooks.legacy_intermission) srw64_game_hooks.legacy_intermission(rdram, ctx);
    // A on the row of ours asks for the title instead (intermission_row.hpp).
    const uint16_t buttons = uint16_t(srw64::guest::read(rdram, srw64::intermission_row::pressed, 2));
    const bool title = srw64::intermission_row::take_a(rdram);
    if (title) srw64::pilot_kills::call(rdram, ctx, resident_func_8007E8A8, 0xB7);   // the menu's confirm sound
    if (!srw64_game_hooks.intermission_step || !srw64_game_hooks.intermission_step(rdram, ctx))
        srw64_original_intermission_menu_step(rdram, ctx);
    if (title) srw64::guest::write16(rdram, srw64::intermission_row::pressed, buttons);
    if (srw64_game_hooks.intermission_after_step) srw64_game_hooks.intermission_after_step(rdram, ctx);
}
// Entering the intermission: 0 after a map or a story scene, 1-2 loading slot 1-2.
void load_0008F4B0_func_801D8F74(uint8_t* rdram, recomp_context* ctx) {
    if (srw64_game_hooks.intermission_enter) srw64_game_hooks.intermission_enter(rdram, uint8_t(ctx->r4));
    srw64_original_intermission_enter(rdram, ctx);
    srw64::upgrade_page::entered(rdram, ctx);   // unified weapon levels (upgrade_page.hpp)
}
void load_0008F4B0_func_801D70FC(uint8_t* rdram, recomp_context* ctx) {
    if (srw64_game_hooks.link_step && srw64_game_hooks.link_step(rdram, ctx)) return;
    srw64_original_link_step(rdram, ctx);
}
void resident_func_8009FA94(uint8_t* rdram, recomp_context* ctx) {
    if (srw64_game_hooks.choice_step && srw64_game_hooks.choice_step(rdram, uint32_t(ctx->r4))) return;
    if (srw64_game_hooks.choice) srw64_game_hooks.choice(rdram);
    srw64::state_probe::capture(rdram,"choice");
    srw64_original_dialogue_choice(rdram, ctx);
}
}
