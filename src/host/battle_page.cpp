#include "battle_page.hpp"
#include "table_window.hpp"
#include "mod_portraits.hpp"
#include "unit_pose_art.hpp"
#include "dialogue_data.hpp"
#include "run_files.hpp"
#include "battle_effects.hpp"
#include "native_dialogue.hpp"
#include "localization/catalog.hpp"
#include "presentation_settings.hpp"
#include "sched_rate.hpp"
#include "native_map.hpp"
#include "game_hooks.hpp"
#include "funcs.h"
#include <atomic>
#include <mutex>

uint32_t srw64_keyboard_state();  // graphics.cpp: keyboard and controller, host bits included

namespace srw64::battle_page {
namespace {
using namespace guest;
using json=nlohmann::json;
std::mutex mutex;
json current={{"visible",false}};
// Bumped with every change of current: the frontend copies and serializes the state only
// when state_key() changes (a copy and a dump of it every frame were most of the UI thread
// on a phone while the page was up, 2026-10-23).
std::atomic<uint64_t> changes{0};
uint64_t serial{};
std::string pending;
std::atomic_bool owning{},window_owning{};
uint16_t held{};
std::ofstream log;
std::vector<uint8_t> scratch;
unsigned generation_rules{};
bool spirit_running{};
bool spirit_menu{};
// Original HUD in use (the setting): the step is called every frame it shows.
// The frontend keeps a small animation-toggle label up while this is recent.
std::atomic<uint64_t> original_vi{};
std::atomic_bool original_animation{};
std::atomic<unsigned> original_mode{};
// Every frame the original confirmation is on screen, whichever page replaces it.
std::atomic<uint64_t> screen_vi{};
bool keep_original_frame(uint16_t layout) {
    if((layout!=1196 && layout!=1197) || settings::battle_ui()!=settings::BattleUi::Original)return false;
    screen_vi=srw64_current_vi();   // the frame may be drawn before the first step
    return true;
}
struct SavedByte {uint32_t address;uint8_t value;};
std::vector<SavedByte> spirit_return_state;
void save_range(const uint8_t* ram,uint32_t address,unsigned length) {
    for(unsigned i=0;i<length;++i)spirit_return_state.push_back({address+i,uint8_t(read(ram,address+i,1))});
}
int invoke(uint8_t* ram,recomp_context* ctx,uint32_t function,uint32_t a0=0,uint32_t a1=0,uint32_t a2=0) {
    auto call=*ctx;call.r29=rule_probe::pointer(uint32_t(ctx->r29)-0x200);
    call.r4=rule_probe::pointer(a0);call.r5=rule_probe::pointer(a1);call.r6=rule_probe::pointer(a2);
    LOOKUP_FUNC(function)(ram,&call);return int32_t(call.r2);
}
// The original cast animation/effect owns HP, morale, spirit flags and SP.
// Only its normal map-return is redirected to the suspended encounter.
bool return_from_spirit(uint8_t* ram,recomp_context* ctx) {
    if(!spirit_running)return false;
    for(const auto& b:spirit_return_state)write8(ram,b.address,b.value);
    spirit_return_state.clear();spirit_running=false;
    invoke(ram,ctx,0x8009DB8C);invoke(ram,ctx,0x801C2FD8);
    // The original settles the whole exchange, rolls included, before this page: as the
    // target is chosen when attacking (801D3140), as the enemy picks its target when
    // defending (801C90F4), again only when the response or counter weapon changes. Settle
    // it again so the cast spirit counts, as those steps do; the same as backing out and
    // choosing the target again, or changing the response and back.
    unsigned mode;{std::lock_guard lock(mutex);mode=current.value("mode",0u);}
    const auto a=combat_preview::participant(ram,0),d=combat_preview::participant(ram,1);
    if(mode==1) {
        invoke(ram,ctx,0x801F7B54);write8(ram,0x8022796C,0);
        invoke(ram,ctx,0x801F7D6C,a.handle,d.handle,0);
    }
    // The response (8018B754) and counter weapon (8018B74C) stay as chosen (801D5294, 801D5404).
    else invoke(ram,ctx,0x801F7D6C,a.handle,d.handle,1);
    invoke(ram,ctx,0x801F3578);
    std::lock_guard lock(mutex);current["visible"]=false;current["spirit_running"]=false;++changes;
    spirit_menu=true;return true;
}

// The game's mode (80080188 writes it): 1 the title and its fade, 7 the title, 0x11 the map
// loaded from the suspend save. 1 or 7 while the map still runs: it is on its way out (not
// 0x11, which stays the map's mode for the rest of a loaded stage).
constexpr uint32_t game_mode=0x8015DA02;
// Game frames since the step last ran (frame() counts, step() clears).
std::atomic<unsigned> frames_without_step{};
bool leaving(const uint8_t* ram){const unsigned m=read(ram,game_mode,1);return m==1 || m==7;}
// Ends the page and a cast spirit's return; the caller holds the mutex.
void end_page(const char* why) {
    if(!current.value("visible",false) && !owning && !spirit_running && !spirit_menu && pending.empty())return;
    if(log){auto row=current;row["kind"]="abandoned";row["why"]=why;row["vi"]=srw64_current_vi();log<<row.dump()<<'\n';log.flush();}
    current={{"visible",false}};++changes;owning=false;pending.clear();
    spirit_running=false;spirit_menu=false;spirit_return_state.clear();
}

json art={{"units",json::object()},{"portraits",json::object()}};
json active_spirits(const uint8_t* ram,uint32_t flags) {
    json result=json::array();
    for(unsigned id=0;id<30;++id)if(flags&(1u<<id))
        result.push_back({{"id",id},{"name",dialogue::ui_text(ram,969+id)}});
    return result;
}

json spirit_options(uint8_t* copy,recomp_context* ctx,const rule_probe::Combatant& c) {
    json result=json::array();
    const unsigned crew_count=std::min(7u,read(copy,c.unit+0x34,1));
    for(unsigned crew=0;crew<crew_count;++crew) {
        const uint32_t pilot=read(copy,c.unit+0x38+crew*4,4);
        if(!valid(pilot,0x4C))continue;
        for(unsigned slot=0;slot<std::min(6u,read(copy,pilot+0xA,1));++slot) {
            const unsigned id=read(copy,pilot+0xB+slot,1);
            if(id>=30)continue;
            const unsigned cost=read(copy,0x80217F70+id,1),sp=read(copy,pilot+0x16,2);
            // Targeted/map-only commands keep their normal tactical-map entry.
            const bool battle_usable=id!=0 && id!=29 && read(copy,0x80217D20+id,1)==15;
            const bool usable=battle_usable && invoke(copy,ctx,0x801F18A0,c.handle,id)!=0;
            result.push_back({{"crew",crew},{"slot",slot},{"id",id},{"name",dialogue::ui_text(copy,969+id)},
                {"pilot_name",dialogue::ui_text(copy,table_window::pilot_name(read(copy,pilot+2,2)))},{"sp",sp},{"max_sp",read(copy,pilot+0x18,2)},
                // The spirit list shows one pilot at a time: the face and level for its card, and
                // the command's own description (text 5150 + id, the map menu's).
                {"level",read(copy,pilot+5,1)},{"portrait",mod_portraits::art(art["portraits"],read(copy,pilot+2,2))},
                {"description",dialogue::ui_text(copy,5150+id)},
                {"cost",cost},{"enabled",battle_usable && usable && sp>=cost},
                {"reason",!battle_usable?"map":sp<cost?"sp":!usable?"unavailable":"ready"}});
        }
    }
    return result;
}
// The original screen's own words (layouts 0x45/0x46), for the HD original page.
json screen_words(const uint8_t* ram) {
    json words;
    for(const auto& [key,id]:std::initializer_list<std::pair<const char*,uint16_t>>{{"level",898},{"morale",908},{"hit",1014},
        {"start",1015},{"weapon",1016},{"evade",927},{"defend",1017},{"defending",890},{"no_counter",1109}})
        words[key]=dialogue::ui_text(ram,id);
    return words;
}

void record(const char* kind) {
    if(log){auto row=current;row["kind"]=kind;row["vi"]=srw64_current_vi();log<<row.dump()<<'\n';log.flush();}
}
json combatant(uint8_t* copy,recomp_context* ctx,const rule_probe::Combatant& a,const rule_probe::Combatant& d,unsigned slot) {
    const auto estimate=combat_preview::estimate(copy,ctx,a,d);
    const auto flags=read(copy,a.pilot+0x1C,4);
    return {{"unit_name",dialogue::ui_text(copy,table_window::unit_name(read(copy,a.unit+2,2)))},{"pilot_name",dialogue::ui_text(copy,table_window::pilot_name(read(copy,a.pilot+2,2)))},{"weapon_name",a.weapon?dialogue::ui_text(copy,table_window::weapon_name(read(copy,a.weapon+2,2))):std::string{}},{"side",a.side},{"handle",a.handle},{"unit",read(copy,a.unit+2,2)},{"pilot",read(copy,a.pilot+2,2)},
        {"weapon",a.weapon?int(read(copy,a.weapon+2,2)):-1},{"level",read(copy,a.pilot+5,1)},
        {"sp",read(copy,a.pilot+0x16,2)},{"max_sp",read(copy,a.pilot+0x18,2)},{"hp",read(copy,a.unit+4,2)},{"max_hp",read(copy,a.unit+6,2)},{"en",read(copy,a.unit+8,2)},{"max_en",read(copy,a.unit+10,2)},
        {"unit_art",unit_pose_art::of(art,read(copy,a.unit+2,2))},
        {"size",[&]{const unsigned f=read(copy,a.unit+0x0C,1);return f&1?0:f&2?1:f&4?2:f&8?3:4;}()},  // SS..LL, as ability_page
        // What the original screen tells (801E7A28): an enemy's HP/EN and level only once known.
        {"known",[&]{const uint32_t lead=read(copy,a.unit+0x38,4);return a.side==0 || (valid(lead,0x4C) && (read(copy,lead,1)&0x40)!=0);}()},
        {"level_known",a.side==0 || (read(copy,a.pilot,1)&0x40)!=0},
        {"portrait",mod_portraits::art(art["portraits"],read(copy,a.pilot+2,2))},
        {"active_spirits",active_spirits(copy,flags)},{"pilot_effects",combat_preview::pilot_effects(copy,a)},
        {"morale",read(copy,a.pilot+0x20,2)},{"spirits",flags},{"abilities",read(copy,a.unit+0x28,4)},
        {"hit",std::clamp(int(int16_t(read(copy,rules::participants+slot*rules::participant_size+0x12,2))),0,100)},
        {"estimated_hit",estimate.hit},{"damage",estimate.damage},{"critical",estimate.critical},
        {"hit_modifier",estimate.hit_modifier},{"critical_modifier",estimate.critical_modifier},
        {"ammo",a.weapon?int(int8_t(read(copy,a.weapon+0xB,1))):-1},{"en_cost",read(copy,a.weapon+0xD,1)},
        {"morale_required",read(copy,a.weapon+0xE,1)}};
}
// Whether a native page takes this exchange: not the original style, and not a forced or
// scripted battle or an AI-vs-AI exchange, which keep the original flow.
bool page_takes(const uint8_t* ram,const rule_probe::Combatant& a,const rule_probe::Combatant& d) {
    return settings::battle_ui()!=settings::BattleUi::Original && !(a.side!=0 && d.side!=0) && read(ram,0x802279E8,1)==0 && valid(a.unit,0x54) && valid(d.unit,0x54);
}
// 801D4CCC has just built the original confirmation: its cards, and on an enemy's attack the
// response menu. Its first step, where the page opens, comes a frame later, and that frame
// was drawn with the original cards: they showed through the page's first frame every time
// an enemy attacked (issue #36, 0.5.4.1 on Windows). They are cleared here, before any frame
// is drawn with them. Also after its redraws (801D5294 on evade/defend, 801D5404 on a new
// counter weapon).
void built(uint8_t* ram,recomp_context* ctx) {
    if(leaving(ram) || !page_takes(ram,combat_preview::participant(ram,0),combat_preview::participant(ram,1)))return;
    auto cleanup=*ctx;resident_func_8009DB8C(ram,&cleanup);
    if(std::unique_lock lock(mutex,std::try_to_lock);lock && log){log<<json{{"kind","built"},{"vi",srw64_current_vi()}}.dump()<<'\n';log.flush();}
}
bool step(uint8_t* ram,recomp_context* ctx,unsigned mode) {
    screen_vi=srw64_current_vi();frames_without_step=0;
    // The original's Z+START (the quick load presses it) fades the map out while this screen
    // still runs: no page is opened again for those frames, and the original screen stays
    // still under the fade, as it was under the page. The original style's screen runs as ever.
    if(leaving(ram) && settings::battle_ui()!=settings::BattleUi::Original) {
        std::lock_guard lock(mutex);end_page("leaving");
        auto cleanup=*ctx;resident_func_8009DB8C(ram,&cleanup);
        return true;
    }
    const auto a=combat_preview::participant(ram,0),d=combat_preview::participant(ram,1);
    const auto style=settings::battle_ui();
    // Forced/scripted battles and AI-vs-AI exchanges retain their original flow.
    if((a.side!=0 && d.side!=0) || read(ram,0x802279E8,1)!=0 || !valid(a.unit,0x54) || !valid(d.unit,0x54))return false;
    const auto language=localization::snapshot();localization::Scope language_scope(language);
    std::unique_lock lock(mutex);
    if(!current.value("visible",false) && style==settings::BattleUi::Original) {
        // Original confirmation, plus one addition: C-down, or the animation button
        // (input_bindings.hpp, Y on the Deck), toggles the battle animation (8015DDA8 & 4
        // set = off). Its A/B/menu handling is untouched.
        static bool animation_before=false;
        // Not while the settings window is over it: there the button closes the stage info page.
        const bool animation_now=srw64_keyboard_state()&input::pad_animation,animation_pressed=animation_now && !animation_before && !settings::owns_input();
        animation_before=animation_now;
        if((read(ram,0x80178A08,2)&0x0004) || animation_pressed)write8(ram,0x8015DDA8,read(ram,0x8015DDA8,1)^4);
        original_animation=(read(ram,0x8015DDA8,1)&4)==0;original_mode=mode;original_vi=srw64_current_vi();
        return false;
    }
    // An enemy attacking a unit with a Counter Plan order (pilot +9 not 0, Manual) stays on
    // the main confirmation (801D4CCC opens the response screen, 801D51A8, only without one),
    // whose page has no counter/evade/defend row and no weapon list (issue #16). These pages
    // let the player change the response every time: open the response screen as the
    // original does for Manual, with the order's response as the current one. The next
    // step is the response screen's (801D5294).
    if(mode==1 && a.side!=0 && d.side==0 && !current.value("visible",false)) {
        const uint32_t entry=0x8015E100+(d.handle-0x42)*0x14,unit=read(ram,entry+0x0C,4);
        const uint32_t pilot=valid(unit,0x54)?read(ram,unit+0x38,4):0;
        if(d.handle>=0x42 && d.handle<0x60 && !(read(ram,entry+1,1)&0x80) && valid(pilot,0x4C) && read(ram,pilot+9,1)!=0) {
            invoke(ram,ctx,0x801D51A8);record("plan-response");
            // The menu it built is the original's too.
            auto cleanup=*ctx;resident_func_8009DB8C(ram,&cleanup);
            return true;
        }
    }
    // The page's snapshot of the exchange, settled as the original has it now.
    const auto build=[&](const rule_probe::Combatant& a,const rule_probe::Combatant& d) {
        scratch.assign(ram,ram+0x800000);auto call=*ctx;
        generation_rules=rules::active_fixes();
        auto left=combatant(scratch.data(),&call,a,d,0),right=combatant(scratch.data(),&call,d,a,1);
        left.update(combat_preview::damage_preview(scratch.data(),&call,a,d,0));
        right.update(combat_preview::damage_preview(scratch.data(),&call,d,a,1));
        left["defense"]=combat_preview::defense_preview(scratch.data(),a,d,right);
        right["defense"]=combat_preview::defense_preview(scratch.data(),d,a,left);
        left["defensive_effects"]=combat_preview::defensive_effects(scratch.data(),a,left["defense"],right);
        right["defensive_effects"]=combat_preview::defensive_effects(scratch.data(),d,right["defense"],left);
        left["target_shield"]=right["defense"]["shield"];
        right["target_shield"]=left["defense"]["shield"];
        current={{"visible",true},{"locale",language->locale},{"serial",++serial},{"mode",mode},{"style",settings::battle_ui_name(style)},{"attacker",left},{"defender",right},
            {"response",int8_t(read(ram,0x8018B754,1))},{"animation",(read(ram,0x8015DDA8,1)&4)==0},
            {"can_cancel",mode==1 && read(ram,0x8010F5E8,1)==1},{"turn",read(ram,0x8010F5EA,2)},
            {"can_counter",mode==2},{"rules",generation_rules},{"spirit_menu",spirit_menu},
            {"spirit_options",spirit_options(scratch.data(),&call,a.side==0?a:d)},{"words",screen_words(scratch.data())}};
        ++changes;
        // The native cards replace the original HUD sprites/text. This original
        // cleanup removes slots 0x27..0x34, preserving battlefield unit sprites.
        auto cleanup=*ctx;resident_func_8009DB8C(ram,&cleanup);
        owning=true;pending.clear();record("open");
    };
    if(!current.value("visible",false) || current.value("mode",0u)!=mode)build(a,d);
    else if(owning && current.value("visible",false)) {
        // The original screen rebuilds its HUD sprites on some frames (seen as the
        // original cards showing through the native page); clear them every frame.
        auto cleanup=*ctx;resident_func_8009DB8C(ram,&cleanup);
    }
    // A language change only relabels the existing combat snapshot. Opening
    // settings must not mix newly selected rules into an already prepared battle.
    if(current.value("locale",std::string{})!=language->locale) {
        for(const auto& pair:{std::pair{"attacker",a},std::pair{"defender",d}}) {
            auto& card=current[pair.first];const auto& c=pair.second;
            card["active_spirits"]=active_spirits(ram,card.at("spirits").get<uint32_t>());
            card["unit_name"]=dialogue::ui_text(ram,table_window::unit_name(read(ram,c.unit+2,2)));
            card["pilot_name"]=dialogue::ui_text(ram,table_window::pilot_name(read(ram,c.pilot+2,2)));
            card["weapon_name"]=c.weapon?dialogue::ui_text(ram,table_window::weapon_name(read(ram,c.weapon+2,2))):std::string{};
        }
        scratch.assign(ram,ram+0x800000);auto call=*ctx;
        current["spirit_options"]=spirit_options(scratch.data(),&call,a.side==0?a:d);
        current["words"]=screen_words(ram);
        current["locale"]=language->locale;++changes;
    }
    if(pending.empty())return true;
    auto action=std::exchange(pending,{});
    // Evade/defend return to countering through the original weapon list, which
    // keeps its range, EN and ammo validation.
    if(action=="counter") {
        if(mode!=2 || current.value("response",0)==0)return true;
        action="weapon";
    }
    if(action=="spirits" || action=="spirit-back" || (action=="back" && spirit_menu)) {
        spirit_menu=action=="spirits";current["spirit_menu"]=spirit_menu;++changes;return true;
    }
    if(action.starts_with("cast:")) {
        if(!spirit_menu)return true;
        const auto player=a.side==0?a:d;
        scratch.assign(ram,ram+0x800000);auto call=*ctx;
        for(const auto& option:spirit_options(scratch.data(),&call,player)) {
            const auto key="cast:"+std::to_string(option.at("crew").get<unsigned>())+":"+std::to_string(option.at("slot").get<unsigned>());
            if(action!=key || !option.at("enabled").get<bool>())continue;
            const unsigned id=option.at("id"),crew=option.at("crew");
            spirit_return_state.clear();
            // UI state, cursor/selection, cast-menu context and participant cache;
            // never roll back pilot/unit state, phase counters, inventory or RNG.
            save_range(ram,0x80172EB0,4);save_range(ram,0x80172ECC,0x1C);
            save_range(ram,0x80227A81,0x27);save_range(ram,0x80227BCC,1);
            save_range(ram,0x80227210,4);save_range(ram,0x80102308,8);
            save_range(ram,rules::participants,2*rules::participant_size);
            write16(ram,0x80172EE2,player.handle);
            write8(ram,0x80227A83,crew);write8(ram,0x80227B60,id);write8(ram,0x80227BCC,0);
            for(unsigned n=0;n<std::min(7u,read(ram,player.unit+0x34,1));++n)
                write32(ram,0x80227A88+4*n,read(ram,player.unit+0x38+4*n,4));
            // The map's spirit menu checks the command on the real state as it casts it (801F1B10):
            // that check also lists the units it acts on (80227B61 count, 80227B62 handles), which
            // 友情, 愛, かく乱 and the like then walk one by one (801D7778). The check above ran on a
            // copy, so they walked whatever list was left: on the enemy's turn the cursor went to
            // an enemy, and an empty one is walked past its end (a player, 0.4.8 on Windows).
            if(!invoke(ram,ctx,0x801F18A0,player.handle,id)) {
                for(const auto& b:spirit_return_state)write8(ram,b.address,b.value);
                spirit_return_state.clear();record("spirit-refused");return true;
            }
            spirit_running=true;spirit_menu=false;current["spirit_running"]=true;
            current["action"]=action;record("spirit-cast");current["visible"]=false;++changes;owning=false;
            lock.unlock();invoke(ram,ctx,0x801D6A68,id,0);return true;
        }
        return true;
    }
    if(spirit_menu)return true;
    if(action=="animation") {
        write8(ram,0x8015DDA8,read(ram,0x8015DDA8,1)^4);
        current["animation"]=(read(ram,0x8015DDA8,1)&4)==0;++changes;record("animation");return true;
    }
    if(action=="back" && !current.value("can_cancel",false))return true;
    if((action=="evade" || action=="defend") && mode!=2)return true;
    if(action=="weapon" && mode==1 && !current.value("can_cancel",false))return true;
    if(action!="confirm" && action!="back" && action!="weapon" && action!="evade" && action!="defend")return true;
    if(mode==2 && (action=="evade" || action=="defend")) {
        // 801D5294 takes the new response, settles the exchange again (801F7D6C) and redraws
        // its own cards (801D4CCC) within this one call, and stays on this screen. The page
        // stays up and shows the new numbers; closed until the next frame reopened it, the
        // original screen showed through for a few frames (a player, 0.4.8).
        current["action"]=action;++changes;record("action");
        const auto old=read(ram,0x80178A08,2);
        write16(ram,0x80178A08,0x8000);write8(ram,0x80227A81,action=="evade"?2:3);
        lock.unlock();srw64_original_battle_response_step(ram,ctx);lock.lock();
        write16(ram,0x80178A08,old);
        // It also clears the counter weapon (8018B74C): the participants are read again.
        build(combat_preview::participant(ram,0),combat_preview::participant(ram,1));
        return true;
    }
    current["action"]=action;record("action");current["visible"]=false;++changes;owning=false;
    lock.unlock();
    // Feed the original menu's A/B edge and selected entry exactly once. Its
    // validation, weapon chooser, battle events and state transitions stay intact.
    const auto old=read(ram,0x80178A08,2);
    write16(ram,0x80178A08,(action=="back" || (action=="weapon" && mode==1))?0x4000:0x8000);
    if(mode==2) {
        write8(ram,0x80227A81,action=="weapon"?1:action=="evade"?2:action=="defend"?3:0);
        srw64_original_battle_response_step(ram,ctx);
    } else {
        srw64_original_battle_confirm_step(ram,ctx);
        // B returns only to target selection. Open the original attack weapon
        // menu as well; it retains moved-unit eligibility and range validation.
        if(action=="weapon")invoke(ram,ctx,0x801D3010);
    }
    write16(ram,0x80178A08,old);
    return true;
}
}
// The page closes itself only from its own step, which runs while the original confirmation
// is up. A load of the suspend save from the page (quick_load.cpp: the original's Z+START)
// left the map with the page still open: it stayed over the reloaded map, held every button
// and took the next 戦闘開始 for a step that no longer came (a player, 0.4.9 on Android). Two
// nets here, whatever takes the game away next (the rewind branch, a script):
// - the game going to the title (1, 7) or into a load (0x11) ends the page;
// - a page whose step has not run for 30 game frames ends too. The step runs every game frame
//   while the confirmation is up; counted in the game's own frames (this hook), not VIs, so a
//   paused game (the settings window), a hitch or an app in the background ends nothing. A page
//   ended by mistake comes back at the next step, which builds it again.
constexpr unsigned stale_frames=30;
// The art of every unit on the map, for the page's pictures to be decoded ahead (frontend.cpp
// prefetch_map_art): roster 8015E100, three sides of 30 slots of 0x14 (+0 status, 1 on the
// map; +0xC unit), the pilot at unit +0x38. Read every 30 frames.
std::mutex map_art_mutex;
json map_art_now=json::array();
std::atomic<uint64_t> map_art_changes{0};  // bumped when the list changes
void read_map_art(const uint8_t* ram) {
    constexpr uint32_t roster=0x8015E100,side_stride=0x258,slot_stride=0x14;
    json list=json::array();
    for(unsigned side=0;side<3;++side)for(unsigned slot=0;slot<30;++slot) {
        const uint32_t entry=roster+side*side_stride+slot*slot_stride,unit=read(ram,entry+0xC,4);
        if(read(ram,entry,1)!=1 || !valid(unit,0x54))continue;
        json row={{"unit_art",unit_pose_art::of(art,read(ram,unit+2,2))}};
        if(const uint32_t pilot=read(ram,unit+0x38,4);valid(pilot,0x40))row["portrait"]=mod_portraits::art(art["portraits"],read(ram,pilot+2,2));
        list.push_back(std::move(row));
    }
    std::lock_guard lock(map_art_mutex);
    if(list!=map_art_now){map_art_now=std::move(list);++map_art_changes;}
}
json map_art(){std::lock_guard lock(map_art_mutex);return map_art_now;}
uint64_t map_art_revision(){return map_art_changes.load();}
void frame(const uint8_t* ram) {
    static unsigned before{},tick{};
    if(++tick%30==0)read_map_art(ram);
    // On the scheduler thread, as the pages' frame hooks (game_hooks.cpp, 80085F30): a step
    // holding the lock means the page is live, so the frame is skipped, mode and all.
    std::unique_lock lock(mutex,std::try_to_lock);if(!lock)return;
    const unsigned now=read(ram,game_mode,1);
    const bool left=now!=before && (now==1 || now==7 || now==0x11);
    before=now;
    if(left){end_page("mode");return;}
    const unsigned missed=++frames_without_step;
    // Frame boundaries: at 120 Hz (sched_rate.hpp) two to each 60 Hz one.
    if(owning && current.value("visible",false) && missed>stale_frames*sched_rate::factor())end_page("stale");
}
void abandon(const char* why){std::lock_guard lock(mutex);end_page(why);}
void configure(const std::filesystem::path& directory) {
    hdmap::set_original_frames(keep_original_frame);
    if(const char* v=std::getenv("SRW64_NATIVE_BATTLE_UI");v && std::string_view(v)=="0")return;
    if(!dialogue_data::document())return; // Legacy unprofiled runs keep the original UI.
    if(!dialogue_data::battle_assets().empty())art=dialogue_data::battle_assets();
    srw64::open_run_log(log,directory/"battle-page-events.jsonl");srw64_game_hooks.battle_step=step;srw64_game_hooks.battle_built=built;srw64_game_hooks.battle_spirit_return=return_from_spirit;
}
json state() {
    std::lock_guard lock(mutex);
    auto result=current;
    const auto vi=srw64_current_vi(),seen=original_vi.load();
    result["original"]=seen && vi>=seen && vi-seen<=3;
    if(result["original"].get<bool>()){result["animation"]=original_animation.load();result["mode"]=original_mode.load();}
    result["original_images"]=original_screen();
    return result;
}
std::string state_key() {
    const auto vi=srw64_current_vi(),seen=original_vi.load();
    const bool original=seen && vi>=seen && vi-seen<=3;
    return std::to_string(changes.load())+(original?"o"+std::to_string(original_animation.load())+std::to_string(original_mode.load()):"")+(original_screen()?"i":"");
}
bool original_screen() {
    if(settings::battle_ui()!=settings::BattleUi::Original)return false;
    const auto vi=srw64_current_vi(),seen=screen_vi.load();
    return seen && vi>=seen && vi-seen<=3;
}
void answer(uint64_t id,const std::string& action){std::lock_guard lock(mutex);if(current.value("visible",false) && current.value("serial",uint64_t{})==id && pending.empty())pending=action;}
bool owns_input(){return owning || window_owning;}
void window_claim_input(bool value){window_owning=value;}
uint16_t input(uint16_t buttons){held&=buttons;if(owns_input())held|=buttons;return buttons&~held;}
}
