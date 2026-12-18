#pragma once
#include "../native/presentation/file_source.hpp"
#include "recomp.h"
#include "script_inject.hpp"
#include "native_intro.hpp"
#include "state_probe.hpp"
#include "campaign.hpp"
#include "notices.hpp"
#include "sched_rate.hpp"
#include "json/json.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

extern uint8_t* srw64_rdram;   // host.cpp: the guest RAM, for a load's mode test

// Opt-in debug facility: substitute a compiled mini stage for one scene. When the
// game registers a scene's scripts (8009DD58 -> 8009DE7C) the host overwrites the
// per-scene event buffer (8019B400) and deployment block (80199400) with the image
// and rebuilds the pointer table the registration walks. The map index chosen by
// 80209D6C is replaced afterwards when the image names one. ROM, catalog and the
// other scenes are untouched; without SRW64_MINI_STAGE nothing runs.
//
// A campaign (SRW64_CAMPAIGN, docs/design/custom-campaign.md) is a set of images,
// one per borrowed scene: each registration takes the image of the scene being
// registered, so 3D4B chains stages and Continue, retries and loads find theirs.
namespace srw64::mini_stage {
using script_trace::read;
using guest::write8;
using guest::write32;
constexpr uint32_t event_block=0x8019B400, event_limit=0x1A00, aux_block=0x80199400, aux_limit=0x2000, max_events=63;

struct Image {
    std::string name;
    std::vector<uint8_t> events, aux;
    std::vector<uint32_t> pointers;
    std::optional<uint32_t> map, slot;
    nlohmann::json initial_resources=nlohmann::json::array();
    // Story set-up the direct entry supplies in place of the stages before this one
    // (docs/script/mini-stage.md, 直接进入): the protagonist route (0 Brad, 1 Manami, 2 Ark,
    // 3 Selain: the route variable 801602EE and both people's default names, which the
    // skipped name page would set; a mini stage without one plays as Ark, since an unset
    // route draws the protagonist group's portraits as garbage), story variables (index, value 0-3) and the last choice (3DD9 + option - 1),
    // written when the scene registers, before any event reads them.
    std::optional<unsigned> route;
    std::optional<unsigned> episode;
    std::vector<std::pair<unsigned,unsigned>> story_vars;
    std::optional<unsigned> last_choice;
    // A campaign stage's own map (tools/mods/stage.py): its name under the campaign's maps/
    // (map_mod.hpp); `map` is then the original map it stands in for.
    std::string custom_map;
};
struct State {
    std::mutex mutex;
    std::filesystem::path directory;
    std::optional<Image> image;      // the stage image in use (a campaign's: the last registered)
    std::map<uint32_t,Image> stages; // a campaign's images by the scene each borrows
    std::optional<uint32_t> bound;   // scene index the image is bound to
    bool ready{};
    std::string waiting_reason;
    bool active{};                   // the bound scene is the one currently registered
    unsigned applied{};
    // Main-menu entry: armed by the hotkey (or SRW64_MINI_STAGE_ARM_VI) while the
    // title menu shows; the host then selects New Game and skips both prologues.
    bool armed{}, in_sequence{};
    // Direct entry (default; SRW64_MINI_STAGE_DIRECT=0 keeps the New Game path):
    // the armed title menu hands over to the scenario mode the way the
    // intermission's next-stage exit does, without prologues or name entry.
    bool direct{true}, direct_done{};
    // A load from the map (load_file off the title): the next frame boundary leaves the
    // running stage the way the title's exit does and enters this one (take_restart).
    bool restart{};
    // title.reset (debug): the next frame boundary hands the game to the title (mode 1) the
    // way the map's Z+START does after its fade, from wherever the game is (a recording
    // script between two stages; not while an overlay is being copied in).
    bool title_reset{};
    uint64_t arm_vi{}, hotkey_vi{};
    unsigned skips{}, start_samples{};
    // Per-command state captures (SRW64_MINI_STAGE_CAPTURE=1): the script PC at
    // the last boundary that was captured, so each command is bracketed once.
    bool capture_commands{};
    uint32_t last_capture_pc{};
    unsigned captures{};
    // Early exit (SRW64_MINI_STAGE_EXIT_AFTER=<opcode>): once that opcode has been
    // reached in the substituted events, the run ends after a grace period instead
    // of burning the rest of the VI budget. A probe only needs the span around the
    // command under test; the grace lets its effect and a few frames after it land.
    uint32_t exit_opcode{};
    uint64_t exit_grace{300}, exit_deadline{};
    bool exit_seen{};
};
inline State& state(){static State s;return s;}
// native_name_entry.cpp: writes the route's default names into the name fields (the
// portraits of the protagonist group follow the route variable, the names the dialogue's
// name tokens). Null in a host without the name entry, and in the unit tests.
inline bool (*route_names)(uint8_t* ram,unsigned route){};
// The route the name page would have set (801C69D0: 3DD3 Brad, 3DD4 Manami, 3DD1 Ark, 3DD2
// Selain; the portrait drawer 8008F970 maps the protagonist 25 and the partner 29 through
// it) and both people's default names (route_names). Returns whether the names were written.
inline bool write_route(uint8_t* ram,unsigned route) {
    guest::write16(ram,0x801602EE,uint16_t(0x3DD1+((route+2)&3)));
    return route_names && route_names(ram,route);
}
inline bool active(){auto& s=state();std::lock_guard lock(s.mutex);return s.active;}
// The registered stage's own map ("" when it uses an original map or no stage is in place).
inline std::string custom_map(){auto& s=state();std::lock_guard lock(s.mutex);return s.active && s.image?s.image->custom_map:std::string();}

inline bool quick_start() {
    auto& s=state();std::lock_guard lock(s.mutex);return s.image && s.armed && !s.applied;
}
inline bool armed(){auto& s=state();std::lock_guard lock(s.mutex);return s.armed;}
inline nlohmann::json snapshot() {
    auto& s=state();std::lock_guard lock(s.mutex);
    nlohmann::json result={{"available",bool(s.image)},{"name",s.image?s.image->name:""},{"entering",s.armed || s.restart},
        {"restarting",s.restart},{"active",s.active},{"ready",s.ready},{"waiting_reason",s.waiting_reason},{"applied",s.applied},
        {"route",s.image && s.image->route?nlohmann::json(*s.image->route):nlohmann::json()}};
    if(const auto info=campaign::info()) {
        nlohmann::json scenes=nlohmann::json::array();
        for(const auto& [scene,key]:info->keys)scenes.push_back({{"scene",scene},{"stage",key}});
        result["campaign"]={{"id",info->id},{"name",info->name},{"version",info->version},{"start",info->start},{"stages",scenes},
            {"scene",s.bound?nlohmann::json(*s.bound):nlohmann::json()}};
    }
    return result;
}

inline void log(const nlohmann::json& fields) {
    auto& s=state();
    if(s.directory.empty())return;
    nlohmann::json row=fields;row["schema"]="srw64.mini-stage-event.v1";row["vi"]=srw64_current_vi();
    std::ofstream(s.directory/"mini-stage-events.jsonl",std::ios::app)<<row.dump()<<'\n';
}

inline std::vector<uint8_t> unhex(const std::string& hex) {
    if(hex.size()%2 || hex.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos)throw std::runtime_error("mini stage image: bad hex");
    std::vector<uint8_t> out;
    for(size_t i=0;i<hex.size();i+=2)out.push_back(uint8_t(std::stoul(hex.substr(i,2),nullptr,16)));
    return out;
}

// New units and characters a stage's deployments name (mini_stage.py "numbers": the place in
// the deployment bytes, the name, "unit" or "pilot"): settled by the enabled packages, a
// campaign's names against its own package (host.cpp sets this to mod_ids). Without it, or for
// a name no enabled package gives, the image is refused.
using NameResolver=std::function<std::optional<unsigned>(const nlohmann::json& name,const std::string& package,bool unit)>;
inline NameResolver& name_resolver(){static NameResolver value;return value;}

inline Image parse(const nlohmann::json& document,const std::string& package={}) {
    if(document.value("schema","")!="srw64.mini-stage-image.v1")throw std::runtime_error("mini stage image: unsupported schema");
    Image image;
    image.name=document.value("name","mini-stage");
    image.events=unhex(document.at("events_hex").get<std::string>());
    image.aux=unhex(document.at("aux_hex").get<std::string>());
    if(image.events.empty() || image.events.size()>event_limit)throw std::runtime_error("mini stage image: event bytes out of range");
    if(image.aux.size()<4 || image.aux.size()>aux_limit)throw std::runtime_error("mini stage image: deployment bytes out of range");
    for(const auto& ref:document.value("numbers",nlohmann::json::array())) {
        const size_t at=ref.at(0).get<size_t>();
        const bool unit=ref.at(2).get<std::string>()=="unit";
        if(at+2>image.aux.size() || image.aux[at]!=0xFF || image.aux[at+1]!=0xFD)throw std::runtime_error("mini stage image: a named deployment field out of place");
        const auto found=name_resolver()?name_resolver()(ref.at(1),package,unit):std::nullopt;
        if(!found)throw std::runtime_error("mini stage: "+ref.at(1).dump()+" is no enabled package's new "+(unit?"unit":"character"));
        image.aux[at]=uint8_t(*found>>8);image.aux[at+1]=uint8_t(*found);
    }
    for(const auto& event:document.at("events")) {
        const uint32_t offset=event.at("offset").get<uint32_t>(), size=event.at("size").get<uint32_t>();
        if(offset%4 || offset+size>image.events.size())throw std::runtime_error("mini stage image: event outside the block");
        image.pointers.push_back(event_block+offset);
    }
    if(image.pointers.empty() || image.pointers.size()>max_events)throw std::runtime_error("mini stage image: event count out of range");
    if(!document.at("map").is_null())image.map=document.at("map").get<uint32_t>();
    if(!document.at("slot").is_null())image.slot=document.at("slot").get<uint32_t>();
    image.initial_resources=document.value("initial_resources",nlohmann::json::array());
    if(!image.initial_resources.is_array() || image.initial_resources.size()>90)throw std::runtime_error("mini stage resources: invalid array");
    std::vector<unsigned> seen;
    for(const auto& row:image.initial_resources) {
        if(row.size()!=4)throw std::runtime_error("mini stage resources: invalid fields");
        for(const char* key:{"side","slot","hp_percent","en_percent"})
            if(!row.at(key).is_number_integer())throw std::runtime_error("mini stage resources: expected integers");
        const int side=row.at("side"),slot=row.at("slot"),hp=row.at("hp_percent"),en=row.at("en_percent");
        if(side<0 || side>2 || slot<0 || slot>=30 || hp<1 || hp>100 || en<0 || en>100)throw std::runtime_error("mini stage resources: out of range");
        const unsigned key=side*30+slot;
        if(std::find(seen.begin(),seen.end(),key)!=seen.end())throw std::runtime_error("mini stage resources: duplicate slot");
        seen.push_back(key);
    }
    // JSON numbers come signed from most writers: a small non-negative integer.
    const auto small_int=[](const nlohmann::json& value,unsigned most)->std::optional<unsigned> {
        if(!value.is_number_integer() || value.get<int64_t>()<0 || value.get<int64_t>()>int64_t(most))return std::nullopt;
        return unsigned(value.get<int64_t>());
    };
    if(document.contains("episode") && !document.at("episode").is_null()) {
        image.episode=small_int(document.at("episode"),99);
        if(!image.episode || *image.episode<1)throw std::runtime_error("mini stage episode: 1 to 99");
    }
    if(document.contains("route") && !document.at("route").is_null()) {
        image.route=small_int(document.at("route"),3);
        if(!image.route)throw std::runtime_error("mini stage route: 0 to 3");
    }
    if(document.contains("story_vars") && !document.at("story_vars").is_null()) {
        // {"9": 0, "17": 2} or [[9, 0], [17, 2]]: 200 two-bit variables at 8015E818.
        const auto& vars=document.at("story_vars");
        const auto add=[&](std::optional<unsigned> index,const nlohmann::json& value) {
            const auto v=small_int(value,3);
            if(!index || *index>=200 || !v)throw std::runtime_error("mini stage story_vars: index 0-199, value 0-3");
            image.story_vars.emplace_back(*index,*v);
        };
        if(vars.is_object())for(const auto& [key,value]:vars.items()){
            if(key.empty() || key.find_first_not_of("0123456789")!=std::string::npos)throw std::runtime_error("mini stage story_vars: index 0-199, value 0-3");
            add(unsigned(std::stoul(key)),value);
        }
        else if(vars.is_array())for(const auto& row:vars){if(!row.is_array() || row.size()!=2)throw std::runtime_error("mini stage story_vars: [index, value] pairs");add(small_int(row[0],199),row[1]);}
        else throw std::runtime_error("mini stage story_vars: an object or an array");
        if(image.story_vars.size()>200)throw std::runtime_error("mini stage story_vars: too many");
    }
    if(document.contains("last_choice") && !document.at("last_choice").is_null()) {
        image.last_choice=small_int(document.at("last_choice"),8);
        if(!image.last_choice || *image.last_choice<1)throw std::runtime_error("mini stage last_choice: option 1 to 8");
    }
    image.custom_map=document.value("custom_map",std::string());
    if(image.custom_map.find_first_of("/\\.")!=std::string::npos)throw std::runtime_error("mini stage custom_map: a name, not a path");
    return image;
}

// A compiled campaign: every stage's image and the scene it borrows. v1 is mini_stage.py
// campaign's; v2 (tools/mods/stage.py) has most of its events in the story image beside it
// (`file`'s folder, story.json), which only a host that runs them may play.
inline bool campaign_image(const std::string& schema){return schema=="srw64.campaign-image.v1" || schema=="srw64.campaign-image.v2";}
// Throws on a scene no stage may borrow.
inline std::pair<campaign::Info,std::map<uint32_t,Image>> parse_campaign(const nlohmann::json& document,const std::filesystem::path& file={}) {
    if(!campaign_image(document.value("schema","")))throw std::runtime_error("campaign: unsupported schema");
    campaign::Info info;
    if(!file.empty())info.story=file.parent_path()/"story.json";
    info.id=document.at("id").get<std::string>();info.name=document.value("name",nlohmann::json(info.id));info.version=document.value("version","");
    info.start=document.at("start_scene").get<uint32_t>();
    std::map<uint32_t,Image> stages;
    for(const auto& stage:document.at("stages")) {
        const uint32_t scene=stage.at("scene").get<uint32_t>();
        if(!campaign::borrowable(scene))throw std::runtime_error("campaign: scene "+std::to_string(scene)+" cannot be borrowed");
        if(stages.count(scene))throw std::runtime_error("campaign: two stages borrow scene "+std::to_string(scene));
        auto image=parse(stage.at("image"),info.id);
        image.slot=scene;
        stages.emplace(scene,std::move(image));
        info.keys[scene]=stage.at("key").get<std::string>();
        if(stage.contains("title") && !stage.at("title").is_null())info.titles[scene]=stage.at("title");
        if(stage.contains("meta") && stage.at("meta").is_object())info.meta[scene]=stage.at("meta");
    }
    if(document.contains("status") && document.at("status").is_object())info.status=document.at("status");
    if(!stages.count(info.start))throw std::runtime_error("campaign: no stage borrows the start scene");
    return {std::move(info),std::move(stages)};
}
// Caller holds the state lock.
inline void use_campaign(State& s,campaign::Info info,std::map<uint32_t,Image> stages) {
    s.stages=std::move(stages);
    s.image=s.stages.at(info.start);
    campaign::set(std::move(info));
}

inline void configure(const std::filesystem::path& directory) {
    const char* path=std::getenv("SRW64_MINI_STAGE");
    auto& s=state();
    std::lock_guard lock(s.mutex);
    s.directory=directory; // runtime loads (load_file) log here as well
    if(const char* direct=std::getenv("SRW64_MINI_STAGE_DIRECT"))s.direct=std::string_view(direct)!="0";
    if(const char* campaign_path=std::getenv("SRW64_CAMPAIGN");campaign_path && *campaign_path) {
        // A package's campaign is read in place from its .srw64mod (presentation/file_source.hpp).
        const auto bytes=srw64::presentation::read_file(campaign_path);
        if(!bytes)throw std::runtime_error(std::string("campaign image unreadable: ")+campaign_path);
        const auto document=nlohmann::json::parse(bytes->begin(),bytes->end());
        auto [info,stages]=parse_campaign(document,campaign_path);
        log({{"action","campaign-loaded"},{"path",campaign_path},{"id",info.id},{"stages",stages.size()},{"start",info.start}});
        use_campaign(s,std::move(info),std::move(stages));
        return;
    }
    if(!path || !*path)return;
    std::ifstream file(path);
    if(!file)throw std::runtime_error(std::string("mini stage image unreadable: ")+path);
    nlohmann::json document;file>>document;
    s.image=parse(document);
    const char* capture=std::getenv("SRW64_MINI_STAGE_CAPTURE");
    s.capture_commands=capture && std::string_view(capture)=="1";
    if(const char* stop=std::getenv("SRW64_MINI_STAGE_EXIT_AFTER")) {
        s.exit_opcode=uint32_t(std::strtoul(stop,nullptr,16));
        if(s.exit_opcode<0x3D30 || s.exit_opcode>0x3E1F)throw std::runtime_error("SRW64_MINI_STAGE_EXIT_AFTER must be a script opcode in hex");
    }
    if(const char* grace=std::getenv("SRW64_MINI_STAGE_EXIT_GRACE"))s.exit_grace=std::strtoull(grace,nullptr,10);
    log({{"action","loaded"},{"capture_commands",s.capture_commands},{"path",path},{"name",s.image->name},{"events",s.image->pointers.size()},
         {"event_bytes",s.image->events.size()},{"aux_bytes",s.image->aux.size()},
         {"map",s.image->map?nlohmann::json(*s.image->map):nlohmann::json()},
         {"slot",s.image->slot?nlohmann::json(*s.image->slot):nlohmann::json()}});
}

// Game thread, entry of 8009DE7C(load mode, engine, pointer table, deployment
// block). The first registered scene binds the image unless it names a slot.
inline void register_hook(uint8_t* ram,recomp_context* ctx) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image)return;
    const uint32_t scene=read(ram,0x8010F5F0,1), mode=uint32_t(ctx->r4), table=uint32_t(ctx->r6), original_aux=uint32_t(ctx->r7);
    if(!s.stages.empty()) {
        // A campaign: the scene names the stage. A scene no stage borrows loads the
        // original, which means a 3D4B points outside the campaign; say so.
        const auto found=s.stages.find(scene);
        if(found==s.stages.end()) {
            s.active=false;
            log({{"action","unmapped"},{"scene",scene},{"mode",mode}});
            notices::post("campaign",campaign::notice("campaign_scene_unmapped",scene));
            return;
        }
        s.image=found->second;s.bound=scene;
    }
    if(!s.bound)s.bound=s.image->slot?*s.image->slot:scene;
    if(scene!=*s.bound){s.active=false;log({{"action","skipped"},{"scene",scene},{"bound",*s.bound},{"mode",mode}});return;}
    const auto& image=*s.image;
    for(size_t i=0;i<image.events.size();++i)write8(ram,event_block+uint32_t(i),image.events[i]);
    for(size_t i=0;i<image.aux.size();++i)write8(ram,aux_block+uint32_t(i),image.aux[i]);
    for(size_t i=0;i<image.pointers.size();++i)write32(ram,table+uint32_t(i*4),image.pointers[i]);
    write32(ram,table+uint32_t(image.pointers.size()*4),0xFFFFFFFF);
    ctx->r7=int32_t(aux_block); // deployment base the registration stores at engine+0
    // Direct entry set the episode count to 1 only so 801C2B9C would take the scene as
    // given; it has done so by now. A campaign starts from 0 as New Game does, so its
    // first clear (3D4A adds one) reads 第1話 in the intermission and the saves.
    // The original title card indexes the number sprites by completed episodes.
    if(image.episode)write8(ram,0x8010F5EF,uint8_t(*image.episode-1));
    else if(!s.stages.empty() && s.direct_done && !s.applied && read(ram,0x8010F5EF,1)==1)write8(ram,0x8010F5EF,0);
    // Story set-up before the opening runs: variables (two bits each, 8 to a halfword from
    // 8015E818) and the last choice (engine+0x994, the 3E10-3E12 tests read it). Only
    // when the stage begins (mode 0): a suspend record restored (mode 1) or the stage's own
    // screens coming back have their own, which the stage's events may have changed.
    if(mode==0)for(const auto& [index,value]:image.story_vars) {
        const uint32_t at=0x8015E818+(index/8)*2;const unsigned shift=2*(index%8);
        guest::write16(ram,at,uint16_t((read(ram,at,2)&~(3u<<shift))|(value<<shift)));
    }
    if(mode==0 && image.last_choice)guest::write16(ram,0x801602E4,uint16_t(0x3DD9+*image.last_choice-1));
    if(mode==0 && (!image.story_vars.empty() || image.last_choice))log({{"action","story-setup"},{"vars",image.story_vars.size()},{"last_choice",image.last_choice?nlohmann::json(*image.last_choice):nlohmann::json()}});
    // The one-time unit resources (service()) likewise only when the stage begins: on a
    // restored suspend record the units are the record's, and one may be gone (seen on
    // Windows: continuing after the unit was defeated threw "unit not deployed").
    s.active=true;s.ready=mode!=0;++s.applied;
    log({{"action","applied"},{"scene",scene},{"stage",s.image->name},{"mode",mode},{"pointer_table",table},{"original_aux",original_aux},
         {"events",image.pointers.size()},{"event_bytes",image.events.size()},{"aux_bytes",image.aux.size()},{"applied",s.applied}});
}

// Game thread, after 80209D6C wrote the scene's map index into 8010F5EE.
inline void map_hook(uint8_t* ram) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image || !s.active || !s.image->map)return;
    const uint32_t scene=read(ram,0x8010F5F0,1);
    if(s.bound && scene!=*s.bound)return;
    const auto original=read(ram,0x8010F5EE,1);
    write8(ram,0x8010F5EE,uint8_t(*s.image->map));
    log({{"action","map"},{"scene",scene},{"original",original},{"map",*s.image->map}});
}

// Game thread, each frame: polling scripts alone misses the transition to idle.
inline void service(uint8_t* ram) {
    auto& s=state();std::lock_guard lock(s.mutex);
    if(!s.image || !s.active || s.ready)return;
    s.waiting_reason=script_inject::idle_reason(ram);
    if(s.waiting_reason.empty()) {
        // Explicit mini-stage setup, once at the initial map-idle boundary.
        // It changes real unit resources, never presentation snapshots or ROM.
        for(const auto& row:s.image->initial_resources) {
            const unsigned side=row.at("side"),slot=row.at("slot");
            const auto entry=0x8015E100+side*0x258+slot*0x14,unit=read(ram,entry+0xC,4);
            if(read(ram,entry,1)!=1 || !guest::valid(unit,0x54))throw std::runtime_error("mini stage resources: unit not deployed");
            guest::write16(ram,unit+4,std::max(1u,read(ram,unit+6,2)*row.at("hp_percent").get<unsigned>()/100));
            guest::write16(ram,unit+8,read(ram,unit+10,2)*row.at("en_percent").get<unsigned>()/100);
            log({{"action","initial-resources"},{"side",side},{"slot",slot},{"hp",read(ram,unit+4,2)},{"en",read(ram,unit+8,2)}});
        }
        s.ready=true;log({{"action","ready"},{"name",s.image->name}});
    }
}

// Game thread, after each script poll. With SRW64_MINI_STAGE_CAPTURE=1 the state
// probe takes one snapshot per command boundary of the substituted events, so a
// command that finishes in zero VI and plays nothing still has a before/after
// pair to read its field writes from. The PC is the script engine's own cursor;
// nothing is written back.
inline void poll_hook(uint8_t* ram,uint32_t owner) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image || !s.active)return;
    const uint32_t pc=read(ram,owner+0x1C,4);
    if(pc<event_block || pc>=event_block+uint32_t(s.image->events.size()))return;
    const uint32_t offset=pc-event_block;
    // The exit watcher latches on exit_seen, so it needs no boundary dedup of its
    // own and must not share the capture's: capture can be switched on at any
    // time and would otherwise lose the boundary the watcher had already seen.
    if(s.exit_opcode && !s.exit_seen && offset+1<s.image->events.size() &&
       ((uint32_t(s.image->events[offset])<<8)|s.image->events[offset+1])==s.exit_opcode) {
        s.exit_seen=true;
        s.exit_deadline=srw64_current_vi()+s.exit_grace;
        log({{"action","exit-armed"},{"opcode",s.exit_opcode},{"offset",offset},{"deadline",s.exit_deadline}});
    }
    if(!s.capture_commands || !srw64::state_probe::enabled() || pc==s.last_capture_pc)return;
    s.last_capture_pc=pc;
    srw64::state_probe::capture(ram,"mini-stage-command",offset);
    ++s.captures;
    log({{"action","capture"},{"offset",offset},{"pc",pc},{"captures",s.captures}});
}

// VI thread. True once the watched opcode's grace period has elapsed.
inline bool finished() {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.exit_seen || !s.exit_deadline || srw64_current_vi()<s.exit_deadline)return false;
    s.exit_deadline=0;
    log({{"action","exit"},{"opcode",s.exit_opcode}});
    return true;
}

// Game thread, frame boundary. True once, when the armed title menu should hand
// over to scenario mode 12 (801C2D30 -> 801C2B9C(0)).
inline bool take_direct_entry() {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image || !s.direct || !s.armed || s.applied || s.direct_done || srw64::intro::title_major()!=3)return false;
    s.direct_done=true;
    return true;
}
// After the title exit's game-state reset (800A5138 -> 800814F0 clears these).
// 8010F5EF != 0 makes 801C2B9C take the scene in 8010F5F0 as given instead of
// deriving it from the route variable that only the skipped name entry sets.
inline void park_script_engine(uint8_t* ram);   // below
inline void direct_scene(uint8_t* ram) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    const auto info=campaign::info();
    const uint32_t scene=info?info->start:s.image->slot?*s.image->slot:0;
    write8(ram,0x8010F5F0,uint8_t(scene));write8(ram,0x8010F5EF,1);
    // The 部隊名 a new game writes after its name pages (801C5FCC: 12 halfwords cleared,
    // マーチウィンド from 801C6F54, 0xFFFF). The entry skips those pages, and the
    // dialogue's <G:012C> would print the empty buffer (docs/native/fixed-unit-name.md).
    if(!read(ram,0x8010F698,2)) {
        constexpr uint16_t unit[]={0x93,0xD3,0x85,0x77,0xA4,0xA2,0xBA,0xFFFF};
        for(uint32_t i=0;i<12;++i)guest::write16(ram,0x8010F698+2*i,i<std::size(unit)?unit[i]:0);
    }
    // The route the name page would have set (801C69D0: 3DD3 Brad, 3DD4 Manami, 3DD1 Ark,
    // 3DD2 Selain; 801C2B9C derives the first scene from it as (value - 3DCF) mod 4, and the
    // portrait drawer 8008F970 maps the protagonist 25 and the partner 29 through it), and
    // both people's default names. A mini stage that names none plays as Ark (2026-12-18:
    // the choice window's protagonist portrait was garbage); a campaign without one keeps
    // the variable as the reset left it.
    std::optional<unsigned> route=s.image?s.image->route:std::nullopt;
    if(!route && !info)route=2;
    bool names_written=false;
    if(route)names_written=write_route(ram,*route);
    // The script engine parked as at the end of an event (script_inject.hpp observe: PC 0,
    // state 0x80, no event running), so the new scene's opening starts as from the title. A
    // restart taken while the previous stage's end event still ran left its PC in place: the
    // registration went through, the engine kept waiting on the old event and the opening
    // never began (2026-11-02, a black screen in the scenario mode).
    park_script_engine(ram);
    log({{"action","direct-entry"},{"scene",scene},{"route",route?nlohmann::json(*route):nlohmann::json()},{"names",names_written}});
}

// A stage may replace the running one where the game is settled: the tactical map (modes
// 3/B/11/16/22, quick_load.cpp), the intermission (4, 12-15 after a load) and the world map
// (D). Not in C, the scenario loader: a restart there (2026-11-02, right after a stage's
// clear while the next scene was being set up) registered the new scene but its opening
// never ran; the client waits for a settled mode or goes through the title (title.return).
// Only the tactical map: a restart out of the intermission after a clear opened the next
// scene sometimes and left a black scenario screen other times (2026-11-02); from there the
// client goes through the title (title.return), the original's own way.
inline bool restartable_mode(unsigned mode) {
    return mode==3 || mode==0xB || mode==0x11 || mode==0x16 || mode==0x22;
}
// Game thread, frame boundary: true once, when a stage loaded off the title should take
// over from the running one (the same hand-over as take_direct_entry, from the map).
inline bool take_restart(const uint8_t* ram) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image || !s.restart || s.applied)return false;
    const unsigned mode=read(ram,0x8015DA02,1);
    if(!restartable_mode(mode))return false;
    // On the tactical map only between events: a restart while an event still ran (the end
    // event after a clear, 2026-11-02) left the new scene registered but never opened. The
    // request stays pending; after a clear the intermission (mode 4) takes it.
    if(read(ram,script_inject::engine+4,2)!=0xC0 || read(ram,script_inject::engine+0x97C,2)!=0x80)return false;
    s.restart=false;s.direct_done=true;
    log({{"action","restart"},{"mode",read(ram,0x8015DA02,1)}});
    return true;
}

// Any thread (debug server): back to the title at the next frame boundary.
inline void request_title_reset(){auto& s=state();std::lock_guard lock(s.mutex);s.title_reset=true;}
// Game thread, frame boundary: true once when the title reset is due. Not on the title
// itself, and not during the battle animation (mode 2), which has its own exit.
inline bool take_title_reset(const uint8_t* ram) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.title_reset)return false;
    const unsigned mode=read(ram,0x8015DA02,1);
    if(mode==1 || mode==7 || mode==2 || srw64::intro::title_major()==3)return false;
    s.title_reset=false;
    log({{"action","title-reset"},{"mode",mode}});
    return true;
}
// The script engine parked as at the end of an event (script_inject.hpp observe: PC 0,
// state 0x80, no event running). Used by the direct entry and the title reset.
inline void park_script_engine(uint8_t* ram) {
    using namespace script_inject;
    guest::write16(ram,engine+0x97C,0x80);guest::write16(ram,engine+0x990,0);
    write32(ram,owner+0x1C,0);
    for(uint32_t off=0x22;off<=0x2E;off+=2)guest::write16(ram,owner+off,0);
    guest::write16(ram,owner+0x24,0x80);write32(ram,owner+0x30,0);
}

// Any thread: replace the stage with a local file while the title menu shows and
// enter it. A compiled image (srw64.mini-stage-image.v1) loads as is; a stage
// source (srw64.mini-stage.v1) goes through SRW64_MINI_STAGE_COMPILER first,
// the launcher's shell-quoted "python mini_stage.py" prefix. Throws with a
// message fit for a notice.
// With enter=false the stage is only made ready: the title then offers it (a campaign
// from the MOD manager waits for 開始 or a save to be loaded).
// `route` (0-3) overrides the stage's own protagonist (mini_stage.load's route).
inline std::string load_file(const std::filesystem::path& file,bool enter=true,std::optional<unsigned> route={}) {
    const bool on_title=srw64::intro::title_major()==3;
    // Off the title the stage replaces the running one at the next frame boundary (a
    // direct entry from the map: no title, no restart of the game between two stages).
    bool restart=false;
    if(!on_title) {
        if(!enter || !srw64_rdram || !restartable_mode(read(srw64_rdram,0x8015DA02,1)))throw std::runtime_error("mini stage: open stage files from the title menu or the tactical map (mode "+std::to_string(srw64_rdram?read(srw64_rdram,0x8015DA02,1):0)+")");
        restart=true;
    }
    const auto read_json=[](const std::filesystem::path& path) {
        const auto bytes=srw64::presentation::read_file(path);   // a package's campaign too
        if(!bytes)throw std::runtime_error("mini stage: cannot read "+path.string());
        return nlohmann::json::parse(bytes->begin(),bytes->end());
    };
    auto document=read_json(file);
    static unsigned loads=0;
    std::filesystem::path compiled;   // the image built here from a source
    const auto schema=document.value("schema","");
    if(schema=="srw64.campaign.v2")throw std::runtime_error("mini stage: compile this campaign with tools/mods/stage.py (or pack it) and open campaign/campaign.json");
    if(schema=="srw64.mini-stage.v1" || schema=="srw64.campaign.v1") {
        const char* compiler=std::getenv("SRW64_MINI_STAGE_COMPILER");
        if(!compiler || !*compiler)throw std::runtime_error("mini stage: a stage source needs SRW64_MINI_STAGE_COMPILER; compile it with mini_stage.py first");
        const auto quote=[](const std::string& text){std::string out="'";for(char c:text){if(c=='\'')out+="'\\''";else out+=c;}return out+"'";};
        std::filesystem::path directory;
        {auto& s=state();std::lock_guard lock(s.mutex);directory=s.directory;}
        if(directory.empty())directory=std::filesystem::temp_directory_path();
        const auto image=directory/("runtime-mini-stage-"+std::to_string(++loads)+".json");
        const auto command=std::string(compiler)+(schema=="srw64.campaign.v1"?" campaign ":" compile ")+quote(file.string())+" --out "+quote(image.string())+" > "+quote((directory/"runtime-mini-stage-compile.log").string())+" 2>&1";
        if(std::system(command.c_str())!=0)throw std::runtime_error("mini stage: compile failed, see runtime-mini-stage-compile.log");
        document=read_json(image);
        compiled=image;
    }
    auto& s=state();
    std::unique_lock lock(s.mutex,std::defer_lock);
    if(campaign_image(document.value("schema",""))) {
        auto [info,stages]=parse_campaign(document,compiled.empty()?file:compiled);
        lock.lock();
        use_campaign(s,std::move(info),std::move(stages));
    } else {
        auto parsed=parse(document);
        lock.lock();
        s.stages.clear();campaign::set(std::nullopt);
        s.image=std::move(parsed);
        if(route)s.image->route=*route;
    }
    s.bound.reset();s.active=s.ready=false;s.waiting_reason.clear();s.applied=0;
    s.armed=s.in_sequence=s.direct_done=false;s.skips=s.start_samples=0;
    s.restart=restart;
    if(restart && !s.direct)throw std::runtime_error("mini stage: a restart from the map needs the direct entry (SRW64_MINI_STAGE_DIRECT)");
    s.hotkey_vi=enter && !restart?srw64_current_vi():0;
    log({{"action","loaded"},{"source","runtime"},{"path",file.string()},{"name",s.image->name},{"events",s.image->pointers.size()},{"restart",restart}});
    return s.image->name;
}

// Back to the main game from a campaign (campaign_switch.cpp): no stage is substituted.
inline void clear_campaign() {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    s.stages.clear();s.image.reset();campaign::set(std::nullopt);
    s.bound.reset();s.active=s.ready=false;s.waiting_reason.clear();s.applied=0;
    s.armed=s.in_sequence=s.direct_done=s.restart=false;s.skips=s.start_samples=0;s.hotkey_vi=0;
    log({{"action","campaign-cleared"}});
}

// Hotkey (window thread): remembered until the VI thread sees the main menu.
inline void hotkey() {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image)return;
    s.hotkey_vi=srw64_current_vi();
}

// Input filter (VI thread, after the keyboard/script merge). Arming needs the
// title main menu (intro overlay state 3); the host then presses START once to
// choose New Game and skips both text prologues. Native protagonist/name setup automatically accepts
// the default route and names while armed; the entry completes when the first
// scene is registered with the image.
inline uint16_t input(uint16_t buttons) {
    auto& s=state();
    std::lock_guard lock(s.mutex);
    if(!s.image)return buttons;
    const auto vi=srw64_current_vi();
    static const uint64_t auto_arm=[]{const char* p=std::getenv("SRW64_MINI_STAGE_ARM_VI");return p?std::strtoull(p,nullptr,10):0;}();
    const int major=srw64::intro::title_major();
    if(!s.armed && !s.applied) {
        const bool from_hotkey=s.hotkey_vi && vi>=s.hotkey_vi, from_env=auto_arm && vi>=auto_arm;
        if(major==3 && (from_hotkey || from_env)) {
            s.armed=true;s.arm_vi=vi;s.hotkey_vi=0;
            log({{"action","armed"},{"source",from_hotkey?"hotkey":"env"}});
        } else if(from_hotkey) {
            log({{"action","hotkey-ignored"},{"title_major",major}});s.hotkey_vi=0;
        }
    }
    if(!s.armed)return buttons;
    // START on the main menu chooses New Game. Hold it across several controller
    // polls: the game latches presses on consecutive reads, and the poll cadence
    // is not tied to the VI counter.
    if(major==3 && !s.direct) {
        // The menu may still be fading when the native button is clicked.
        // Retry a released START edge until its state confirms leaving the menu.
        // Polls come once a retrace: twice as often at 120 Hz (sched_rate.hpp).
        const unsigned f=sched_rate::factor(),sample=s.start_samples++%(32*f);
        return sample<4*f?uint16_t(buttons|0x1000):uint16_t(buttons&~0x1000);
    }
    if(major==13) {
        srw64::intro::request_skip();
        if(!s.in_sequence){s.in_sequence=true;++s.skips;log({{"action","skip-requested"},{"sequence",s.skips}});}
    } else s.in_sequence=false;
    if(s.applied){s.armed=false;log({{"action","entered"},{"skips",s.skips},{"since_arm_vis",vi-s.arm_vi}});}
    return buttons;
}
}
