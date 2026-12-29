#include "battle_viewer.hpp"
#include "battle_preload.hpp"
#include "battle_speaker.hpp"
#include "table_window.hpp"
#include "mod_data.hpp"
#include "upgrade_rules.hpp"
#include "combo_attacks.hpp"
#include "run_files.hpp"
#include "game_hooks.hpp"
#include "guest_memory.hpp"
#include "native_dialogue.hpp"
#include "mini_stage.hpp"
#include "music.hpp"
#include "debug_protocol.hpp"
#include "librecomp/game.hpp"
#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <span>
#include <stdexcept>
#include <vector>

uint64_t srw64_current_vi();
namespace srw64::battle_viewer {
namespace {
using namespace guest;
using json=nlohmann::json;
// Participant records (docs/design/battle-viewer.md §2): side 0 attacks (8009C2DC writes
// D_80178C78 = 0, D_80178B50 = 1), 0x1074 bytes each.
constexpr uint32_t records=0x800F97E0,record_size=0x1074;
// Game mode (80080188 writes it; the previous one beside it). The title overlay runs in
// modes 7 (after the boot screens) and 0x1D / 0x1E (back from a demo); its major state
// D_801CC3A6 is 2/3 on the title, and D_801CC390 counts the idle frames to the attract
// demo (801CA21C starts it at 180); D_801CC3A4 (u16) counts them on 请按START and the ring
// to the opening story (801C5D94, 801C6514: past 0x385 they call 801C9BF8, major 12).
constexpr uint32_t mode=0x8015DA02,previous_mode=0x8015DD60,title_state=0x801CC3A6,title_idle=0x801CC390,title_story_idle=0x801CC3A4;
constexpr uint8_t demo_mode=0x1C;
bool title_mode(unsigned m){return m==7 || m==0x1D || m==0x1E;}
// Cleared before the demo starts (§5): D_80161310 = 1 would replay the next demo record
// and after five return to the boot screens; D_801614EA counts demos; D_801CC3A3 is the
// title's "start the game" flag its exit checks.
constexpr uint32_t demo_repeat=0x80161310,demo_count=0x801614EA,title_start=0x801CC3A3;
// The pilot's ability record number per character (u16), resident.
constexpr uint32_t abilities=0x800CA9C4;
// The same table in the ROM (resident data loads at 0x80075610 from ROM 0): the voice part
// a character's battle quotes come from, -1 for one who has none (docs/data/battle-quotes.md).
constexpr uint32_t voice_parts=abilities-0x80075610;
constexpr unsigned voice_part_count=361;
// ROM: unit records (HP, EN, size bits at +4), the per-unit weapon animation overrides
// {weapon, unit, animation} that 800AB470 applies (0-terminated), and the title's
// サウンドセレクト {text, song} x 49 (title overlay D_801CB290).
constexpr uint32_t unit_records=0x71B80,unit_record_size=0x24,animation_overrides=0x561AC;
constexpr uint32_t sound_table=0x801CB290;
constexpr unsigned sound_songs=49;
// The song playing (8007E810 keeps it; -1 none).
constexpr uint32_t playing=0x800FFA6C;
// The defender's reactions that take no HP (801C3E7C): everything but a hit (-1), a
// broken barrier (0xD-0x10) and the shield (0x11).
bool takes_damage(int reaction){return reaction==-1 || (reaction>=0xD && reaction<=0x11);}

// Battle backgrounds, one daytime record per kind of the battle scenes catalog
// (assets/hd-ai/battle-backgrounds/catalog): the record is D_800C5940[a] x 101 + b,
// written as +0xB / +0xA; +0xC is 1 for the scenes the units float in.
struct Scene{const char* key;uint8_t a,b,c;};
constexpr Scene scenes_table[]={
    {"plains",0,0,0},{"wasteland",0,7,0},{"rocks",0,21,0},{"village",0,22,0},{"mountains",0,24,0},
    {"forest",0,25,0},{"sea",0,31,0},{"city",0,37,0},{"sky",0,39,1},{"ruins",0,41,0},{"base",0,51,0},
    {"bridge",0,54,0},{"harbor",0,58,0},{"snow",6,32,0},{"desert",10,7,0},{"cave",15,15,0},{"moon",17,21,0},
    {"space",17,100,1},{"fortress",20,15,0},{"other",20,83,0},{"otherworld",22,61,1},
    {"earth",22,81,1}};

struct Write{unsigned side;uint32_t offset;std::vector<uint8_t> bytes;};
std::mutex mutex;
std::vector<Write> raw;          // a debug request: the bytes as given
json choice;                     // a page request: computed when the records are filled
bool pending=false,armed=false,running=false;
std::atomic_bool page_open{},returned{},held{};
unsigned started=0,filled=0;
int song=-1;
// A request's route (-1 none): written as the name page would before the battle, so the
// protagonist's and the partner's portraits (characters 25 / 29) are drawn; a fresh boot
// leaves the route variable 0 and they are not. A request's `record`: a gated recording
// of the animation alone (Recording in debug_protocol.hpp), opened at the demo's second
// frame (the first can still be the title's late present) and closed when the demo mode
// ends, black frames trimmed at both ends; record.stop then finishes the file.
int route=-1;
bool recording_armed=false,gate_open=false;unsigned demo_frames=0;
std::filesystem::path run_dir;
// A song the page plays to listen (-1 none), what it asked for last, and the title's own
// song to put back when it stops (-2: nothing to put back).
std::atomic_int listen{-1};
int listening=-1,title_song=-2;
json last,songs_cache=json::array();
std::ofstream log;

void note(const json& event){if(log.is_open()){log<<event.dump()<<'\n';log.flush();}}

std::span<const uint8_t> rom(){return recomp::get_rom();}
// As the game reads the ROM: a number MOD's or the rules file's bytes over it (mod_data.hpp).
unsigned rom8(uint32_t at){const auto r=rom();return upgrades::game_byte({r.data(),r.size()},at);}
unsigned rom16(uint32_t at){return rom8(at)<<8|rom8(at+1);}

// Who may fly each unit and its default pilot (src/native/ui/frontend.cpp lists the same).
struct Crew{unsigned unit,pilot;std::vector<unsigned> actors;};
const Crew crews[]={
#include "battle_viewer_pilots.inc"
};
const Crew* crew_of(unsigned unit) {
    for(const auto& c:crews)if(c.unit==unit)return &c;
    return nullptr;
}
bool flies(unsigned actor,unsigned unit) {
    const auto* c=crew_of(unit);
    return c && std::find(c->actors.begin(),c->actors.end(),actor)!=c->actors.end();
}

// The demo battle (docs/data/battle-quotes.md): the quote pick tests codes 5000-9999 (a
// female opponent, the combination attacks) only after a map, and 80221ACC finds a
// combination attack's pair in the map's participant slot. While a viewer battle plays the
// pick skips those checks (game_hooks.hpp quote_demo, generate_cpu.py) and the pair is the
// speaking side's lead and the partners chosen here; nothing of the game's state changes.
constexpr unsigned max_partners=4;
std::array<std::vector<unsigned>,2> partners;   // per side, its weapon's partners' characters
uint32_t speaking=0;                            // the record whose quote is being picked, 0 none

// The characters joining a combination attack: the row its unit leads (by unit, or by its
// pilot, whose partners are then characters). Partner units take the others of the first
// pilot pairing with the lead pilot in it whose members fly them all (Mazinger's 甲児 +
// 鉄也 + デューク, ショウ + マーベル), one each; a unit left over its default pilot.
std::vector<unsigned> partners_of(unsigned unit,unsigned actor,unsigned weapon) {
    std::vector<unsigned> out;
    const auto attack=combo_attacks::find(rom(),uint16_t(weapon));
    if(!attack)return out;
    const auto* row=combo_attacks::lead_row(*attack,int(unit),int(actor));
    if(!row)return out;
    const size_t count=std::min<size_t>(row->partners.size(),max_partners);
    if(row->by_pilot){for(size_t n=0;n<count;++n)out.push_back(unsigned(row->partners[n]));return out;}
    std::vector<int> pilots(count,-1);
    const auto used=[&](int p){return unsigned(p)==actor || std::find(pilots.begin(),pilots.end(),p)!=pilots.end();};
    for(const auto& pairing:attack->pilots) {
        if(std::find(pairing.begin(),pairing.end(),int16_t(actor))==pairing.end())continue;
        std::vector<int> tried(count,-1);
        for(size_t n=0;n<count;++n)
            for(const int16_t p:pairing)
                if(tried[n]<0 && unsigned(p)!=actor && std::find(tried.begin(),tried.end(),p)==tried.end() && flies(unsigned(p),unsigned(row->partners[n])))tried[n]=p;
        if(std::find(tried.begin(),tried.end(),-1)==tried.end()){pilots=tried;break;}
    }
    for(size_t n=0;n<count;++n) {
        if(pilots[n]>=0)continue;
        const auto* c=crew_of(unsigned(row->partners[n]));
        if(!c)continue;
        if(!used(int(c->pilot)))pilots[n]=int(c->pilot);
        else for(const unsigned p:c->actors)if(pilots[n]<0 && !used(int(p)))pilots[n]=int(p);
    }
    for(const int p:pilots)if(p>=0)out.push_back(unsigned(p));
    return out;
}

bool quote_demo(uint8_t* ram){return running && read(ram,mode,1)==demo_mode;}
void quote_pick(uint8_t*,uint32_t record){speaking=record;}
int quote_participants(uint8_t* ram,unsigned* actors,unsigned max) {
    if(!quote_demo(ram))return -1;
    const unsigned s=speaking==records?0:speaking==records+record_size?1:2;
    std::lock_guard lock(mutex);
    if(s>1 || !choice.is_object() || partners[s].empty() || !max)return 0;
    unsigned n=0;
    actors[n++]=choice.at(s?"defender":"attacker").at("pilot").get<unsigned>();
    for(const unsigned p:partners[s])if(n<max)actors[n++]=p;
    return int(n);
}

// The battle music (801E085C, docs/design/battle-viewer.md §6.7): a player unit plays its
// pilot's song (s16 per character, ROM 0x7D6A0), except the forms its super mode makes
// (ゴッドガンダムH, the S forms, V-MAX); an enemy its unit's (s16 per unit, 0x7DF30). The
// viewer plays the attacker's: its pilot's when it has one, else its unit's. A new character's
// and unit's rows are the table window's (table_window.hpp); a package's music.json "battle"
// entry goes first while MOD music is on (music.hpp package_battle_song), as on the map.
constexpr uint32_t pilot_songs=0x7D6A0;
constexpr unsigned pilot_song_count=361;
int attacker_song(unsigned unit,unsigned actor) {
    if(unit==2)return 0xA;                                                       // 明鏡止水
    if(unit==4 || unit==10 || unit==12 || unit==14 || unit==16)return 0xB;      // 燃え上がれ闘志
    if(unit==270 || unit==273 || unit==277 || unit==278)return 0xD;            // V-MAX
    const uint32_t pilot_at=actor<pilot_song_count?pilot_songs+2*actor:table_window::new_pilot(actor)?table_window::row(table_window::pilot_songs,actor):0;
    const uint32_t unit_at=table_window::row(table_window::unit_songs,unit);
    if(pilot_at) {
        if(const auto chosen=music::package_battle_song(pilot_at))return *chosen;
        if(const int pilot=int16_t(rom16(pilot_at));pilot>0)return pilot;
    }
    if(const auto chosen=music::package_battle_song(unit_at))return *chosen;
    return int16_t(rom16(unit_at));
}

int animation(unsigned unit,unsigned weapon) {
    for(uint32_t at=animation_overrides;;at+=6) {
        const unsigned w=rom16(at),u=rom16(at+2),a=rom16(at+4);
        if(!w && !u && !a)return int(weapon);
        if(w==weapon && u==unit)return int(a);
    }
}

void put(std::vector<Write>& out,unsigned side,uint32_t offset,unsigned size,int value) {
    Write w{side,offset,{}};
    for(unsigned n=size;n-->0;)w.bytes.push_back(uint8_t(unsigned(value)>>(8*n)));
    out.push_back(std::move(w));
}

// The participant records for a page choice (§5.3).
std::vector<Write> compute(const uint8_t* ram,const json& c) {
    std::vector<Write> out;
    const json* sides[2]={&c.at("attacker"),&c.at("defender")};
    unsigned hp[2]{};
    for(unsigned s=0;s<2;++s)hp[s]=rom16(table_window::row(table_window::units,sides[s]->at("unit").get<unsigned>()));
    const int reaction=c.value("reaction",-1);
    const bool counter=c.value("counter",false);
    const auto dealt=[&](unsigned target,unsigned damage,bool destroy){
        return destroy?std::max(damage,hp[target]):std::min(damage,hp[target]>1?hp[target]-1:0u);
    };
    for(unsigned s=0;s<2;++s) {
        const json& side=*sides[s];
        const unsigned unit=side.at("unit").get<unsigned>(),pilot=side.at("pilot").get<unsigned>();
        const uint32_t record=table_window::row(table_window::units,unit);
        const unsigned en=rom16(record+2),size_bits=rom8(record+4);
        const auto& scene=scenes_table[std::min<size_t>(c.at("scene").at(s).get<size_t>(),std::size(scenes_table)-1)];
        const bool attacking=s==0;
        const int weapon=side.contains("weapon") && side.at("weapon").is_number()?animation(unit,side.at("weapon").get<unsigned>()):0;
        // The voice slot as the battle reads it: the quotes' copy of the map, where a new
        // character has the one it borrows (table_window.hpp pilot_voice_copy).
        put(out,s,0x2,2,int(read(ram,table_window::pilot_voice_copy+2*pilot,2)));
        put(out,s,0x4,2,int(unit));
        put(out,s,0x6,2,attacking || counter?weapon:0);
        // The defender's reaction to the attack; the attacker's to the counter.
        put(out,s,0x8,2,attacking?(counter?c.value("counter_reaction",-1):-1):reaction);
        put(out,s,0xA,1,scene.b);put(out,s,0xB,1,scene.a);put(out,s,0xC,1,scene.c);
        for(unsigned bit=0;bit<5;++bit)if(size_bits&(1u<<bit)){put(out,s,0xD,1,int(bit));break;}
        // The defender's order: 0 counters, 1 defends (HUD 防御), 2 evades (回避).
        put(out,s,0x18,1,attacking?0:counter?0:reaction==0x16?2:1);
        const unsigned damage=attacking?dealt(1,c.value("damage",0u),c.value("destroy",false)):
                                        dealt(0,c.value("counter_damage",0u),c.value("counter_destroy",false));
        put(out,s,0x1A,2,int(damage));
        put(out,s,0x20,2,int(hp[s]));put(out,s,0x22,2,int(hp[s]));put(out,s,0x24,2,int(en));put(out,s,0x26,2,int(en));
        // A co-pilot (character number: ローレンス 24, アイシャ 32, チャム 183 ...), read by
        // 801C4A08 for the quotes conditioned on it (codes 880-889); the demo leaves it 0.
        if(side.contains("copilot") && side.at("copilot").is_number())put(out,s,0x1068,2,side.at("copilot").get<int>());
    }
    return out;
}

bool start(uint8_t* ram,int* music) {
    const unsigned current=read(ram,mode,1);
    // The recording of the animation alone: opened by animation_frame() (the battle loop's
    // first frame; the demo mode's own first frames still show the title fading out), closed
    // when the demo mode ends.
    if(running && recording_armed) {
        if(current==demo_mode)++demo_frames;
        else if(demo_frames) {
            debug::recording().close_gate();recording_armed=false;gate_open=false;
            note({{"event","record_close"},{"vi",srw64_current_vi()},{"mode",current},{"demo_frames",demo_frames}});
        }
    }
    // Back on the title after a viewer battle: the page opens again.
    if(running && current!=demo_mode && title_mode(current)) {
        std::lock_guard lock(mutex);
        running=false;returned=true;
        battle_speaker::viewer()={};
        note({{"event","returned"},{"vi",srw64_current_vi()},{"mode",current}});
    }
    if(!title_mode(current))return false;
    const unsigned state=read(ram,title_state,1);
    if(state>=1 && state<=3) {
        // The song list once the title overlay is in, for the page.
        if(songs_cache.empty()) {
            json list=json::array();
            for(unsigned n=0;n<sound_songs;++n)
                list.push_back({{"song",read(ram,sound_table+4*n+2,2)},{"text",dialogue::ui_text(ram,uint16_t(read(ram,sound_table+4*n,2)))}});
            std::lock_guard lock(mutex);songs_cache=std::move(list);
        }
        // No attract demo or opening story while a page is open or a battle waits.
        bool waiting;{std::lock_guard lock(mutex);waiting=pending;}
        if(page_open || held || waiting || returned){write32(ram,title_idle,0);write16(ram,title_story_idle,0);}
        // Listening on the BGM list: the song, and the title's back when it stops or the
        // page closes.
        const int wanted=page_open?listen.load():-1;
        if(wanted!=listening) {
            if(wanted>=0) {
                if(title_song==-2)title_song=int16_t(read(ram,playing,2));
                *music=wanted;
            } else if(title_song!=-2) {
                *music=title_song;title_song=-2;
            }
            listening=wanted;
            note({{"event","listen"},{"vi",srw64_current_vi()},{"song",wanted}});
        }
    }
    std::lock_guard lock(mutex);
    if(!pending || (state!=2 && state!=3))return false;
    write8(ram,demo_repeat,0);write8(ram,demo_count,0);write8(ram,title_start,0);
    bool names=false;
    if(route>=0)names=mini_stage::write_route(ram,unsigned(route));
    pending=false;armed=true;running=true;++started;demo_frames=0;gate_open=false;
    // The battle's song replaces one being listened to.
    listen=-1;listening=-1;title_song=-2;
    *music=song>=0?song:no_music;
    note({{"event","start"},{"vi",srw64_current_vi()},{"mode",current},{"title_state",state},{"song",song},{"route",route},{"names",names},{"record",recording_armed}});
    return true;
}

void filled_records(uint8_t* ram) {
    std::lock_guard lock(mutex);
    if(!armed)return;
    armed=false;++filled;
    const auto writes=choice.is_object()?compute(ram,choice):raw;
    // Whose records these are, for the quotes' speaker (battle_speaker.hpp).
    if(choice.is_object())
        battle_speaker::viewer()={true,{choice.at("attacker").at("pilot").get<unsigned>(),choice.at("defender").at("pilot").get<unsigned>()}};
    // A combination attack's partners, for its quotes (quote_participants); the defender's only
    // when it counters.
    for(unsigned s=0;s<2;++s) {
        partners[s].clear();
        if(!choice.is_object() || (s && !choice.value("counter",false)))continue;
        const auto& side=choice.at(s?"defender":"attacker");
        if(side.contains("weapon") && side.at("weapon").is_number())
            partners[s]=partners_of(side.at("unit").get<unsigned>(),side.at("pilot").get<unsigned>(),side.at("weapon").get<unsigned>());
    }
    for(const auto& w:writes)
        for(size_t i=0;i<w.bytes.size();++i)write8(ram,records+w.side*record_size+w.offset+uint32_t(i),w.bytes[i]);
    last={{"event","filled"},{"vi",srw64_current_vi()},{"mode",read(ram,mode,1)},{"previous_mode",read(ram,previous_mode,1)},
          {"writes",writes.size()},{"choice",choice},{"partners",partners}};
    note(last);
}
}

void install(const std::filesystem::path& output) {
    run_dir=output;
    if(!output.empty())srw64::open_run_log(log,output/"battle-viewer-events.jsonl");
    srw64_game_hooks.viewer_start=start;
    srw64_game_hooks.demo_battle_filled=filled_records;
    srw64_game_hooks.quote_demo=quote_demo;
    srw64_game_hooks.quote_pick=quote_pick;
    srw64_game_hooks.quote_participants=quote_participants;
}

// The route a page choice plays under (issues #22 / #23). The portrait drawer maps only the
// protagonist 25 and the partner 29 through the route variable (25 -> 25 + person, 29 ->
// 29 + person); the other six of the eight are actors of their own, drawn as themselves.
// アーク's route maps 25 and 29 to themselves, so with アーク or エルリッヒ on a side it
// is the one route under which every pairing shows its own faces (アーク against ブラッド
// too). Otherwise the first side's person's route, so the quotes' name tokens name them.
int route_for(const json& c) {
    constexpr unsigned first=25,people=8,ark_route=2;
    int person=-1;
    for(const char* side:{"attacker","defender"}) {
        const unsigned actor=c.at(side).at("pilot").get<unsigned>();
        if(actor<first || actor>=first+people)continue;
        if(actor==first || actor==first+4)return ark_route;
        if(person<0)person=int(actor-first);
    }
    return person<0?int(ark_route):(person%4+2)%4;
}

json request(const json& params) {
    std::vector<Write> next;
    json picked;
    if(params.contains("choice")) {
        picked=params.at("choice");
        for(const char* side:{"attacker","defender"}) {
            if(!picked.contains(side) || !picked.at(side).contains("unit") || !picked.at(side).contains("pilot"))throw std::invalid_argument("choice needs both sides' unit and pilot");
            // A character without a voice part (バニー 5 next to ドモン 4) sends the quote pick
            // outside its tables: the general segment then holds 12368 records from 38609, a
            // story line opens as the quote, and the quote state (801C840C) waits for a close
            // that never comes. The page never offers such a one; a hand-written request did.
            const unsigned actor=picked.at(side).at("pilot").get<unsigned>();
            // A package's new character speaks with its own part when it has quotes
            // (mod_quotes.hpp), else as the one it borrows (mod_pilots.hpp).
            const auto voices=mod_data::voices();
            const auto voice=voices.find(actor);
            const unsigned speaker=voice!=voices.end()?voice->second:actor;
            if(!mod_data::own_voices().count(actor) && (speaker>=voice_part_count || int16_t(rom16(voice_parts+2*speaker))<0))
                throw std::invalid_argument(std::string(side)+" pilot "+std::to_string(actor)+" has no battle quotes (D_800CA9C4 is -1), the quote would never close: use a pilot the original flies");
        }
        if(!picked.contains("scene") || picked.at("scene").size()!=2)throw std::invalid_argument("choice needs two scenes");
    } else {
        for(const auto& w:params.at("writes")) {
            Write item{w.at("side").get<unsigned>(),w.at("offset").get<uint32_t>(),{}};
            const std::string hex=w.at("hex").get<std::string>();
            if(item.side>1 || hex.size()%2 || item.offset+hex.size()/2>record_size)throw std::invalid_argument("bad viewer write");
            for(size_t i=0;i<hex.size();i+=2)item.bytes.push_back(uint8_t(std::stoul(hex.substr(i,2),nullptr,16)));
            next.push_back(std::move(item));
        }
    }
    const int wanted_route=params.value("route",-1);
    if(wanted_route<-1 || wanted_route>3)throw std::invalid_argument("route is 0 Brad, 1 Manami, 2 Ark, 3 Selain");
    json recorded;
    if(params.contains("record") && !params.at("record").is_null()) {
        if(run_dir.empty())throw std::invalid_argument("no run directory to record into");
        const auto& r=params.at("record");
        debug::Recording::Options options;
        options.width=r.value("width",960u);options.fps=r.value("fps",30u);
        options.encode=r.value("encode",true);options.lockstep=r.value("lockstep",options.encode);
        options.ffmpeg=r.value("ffmpeg","");options.queue=r.value("queue",12u);
        options.gated=true;options.trim_black=r.value("trim_black",true);
        const auto directory=run_dir/("record-"+std::to_string(srw64_current_vi()));
        if(!debug::recording().start(directory,options))throw std::invalid_argument("already recording, or cannot write "+directory.string());
        recorded={{"directory",directory.string()},{"fps",options.fps},{"width",options.width},{"gated",true},{"trim_black",options.trim_black}};
    }
    std::lock_guard lock(mutex);
    raw=std::move(next);choice=std::move(picked);
    song=params.value("song",choice.is_object()?choice.value("song",-1):-1);
    if(song<0 && choice.is_object())
        song=attacker_song(choice.at("attacker").at("unit").get<unsigned>(),choice.at("attacker").at("pilot").get<unsigned>());
    route=wanted_route>=0 || !choice.is_object()?wanted_route:route_for(choice);
    recording_armed=!recorded.is_null();demo_frames=0;gate_open=false;
    pending=true;armed=false;returned=false;listen=-1;
    if(choice.is_object()) {   // while the title fades
        const auto place=[](size_t side)->const Scene& { return scenes_table[std::min<size_t>(choice.at("scene").at(side).get<size_t>(),std::size(scenes_table)-1)]; };
        battle_preload::coming(place(0).a,place(0).b,place(1).a,place(1).b);
    }
    return {{"pending",true},{"writes",raw.size()},{"choice",choice.is_object()},{"route",route},{"recording",recorded}};
}

json state() {
    std::lock_guard lock(mutex);
    return {{"pending",pending},{"armed",armed},{"running",running},{"returned",bool(returned)},{"page_open",bool(page_open)},
            {"started",started},{"filled",filled},{"last",last},{"route",route},
            {"recording",recording_armed},{"gate_open",gate_open},{"demo_frames",demo_frames},{"record",debug::recording().gate_state()}};
}

json songs(){std::lock_guard lock(mutex);return songs_cache;}
json scenes() {
    json list=json::array();
    for(const auto& s:scenes_table)list.push_back(s.key);
    return list;
}
int default_song(unsigned unit,unsigned actor){return attacker_song(unit,actor);}
int pilot_song(unsigned actor){return actor<pilot_song_count?int16_t(rom16(pilot_songs+2*actor)):-1;}
void set_page_open(bool open){page_open=open;}
void hold_title(bool hold){held=hold;}
void listen_song(int number){listen=number;}
int listened(){return listen;}
bool take_returned(){return returned.exchange(false);}
void animation_frame() {
    if(!running || !recording_armed || gate_open)return;
    // The second frame of the loop: over the first the host's title menu is still drawn
    // (its page hides a frame late), and the picture is black until the sprites are in.
    static unsigned frames=0;
    if(demo_frames && ++frames<2)return;
    frames=0;gate_open=true;debug::recording().open_gate();
    note({{"event","record_open"},{"vi",srw64_current_vi()},{"demo_frames",demo_frames}});
}
bool busy(){std::lock_guard lock(mutex);return pending || running;}
}
