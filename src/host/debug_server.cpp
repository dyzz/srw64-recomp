#include "debug_server.hpp"
#include "debug_protocol.hpp"
#include "debug_transport.hpp"
#include "debug_ui.hpp"
#include "graphics.hpp"
#include "audio.hpp"
#include "native_dialogue.hpp"
#include "native_intro.hpp"
#include "native_name_entry.hpp"
#include "link_page.hpp"
#include "battle_page.hpp"
#include "intermission_page.hpp"
#include "upgrade_page.hpp"
#include "parts_page.hpp"
#include "ability_page.hpp"
#include "swap_page.hpp"
#include "save_page.hpp"
#include "title_page.hpp"
#include "battle_viewer.hpp"
#include "map_movie.hpp"
#include "ui_text.hpp"
#include "move_jump.hpp"
#include "enemy_cycle.hpp"
#include "quick_load.hpp"
#include "quote_force.hpp"
#include "input_mode.hpp"
#include "mini_stage.hpp"
#include "story_mod.hpp"
#include "forced_game_over.hpp"
#include "music.hpp"
#include "script_inject.hpp"
#include "presentation_settings.hpp"
#include "post_filter.hpp"
#include "presentation/image_mode.hpp"
#include "rule_fixes.hpp"
#include "settings_window.hpp"
#include "game_frame.hpp"
#include "frame_rate.hpp"
#include "big_cores.hpp"
#include "game_pause.hpp"
#include "mouse.hpp"
#include "game_speed.hpp"
#include "wide_map.hpp"
#include "notices.hpp"
#include "guest_memory.hpp"
#include "localization/catalog.hpp"
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <cstddef>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

extern uint8_t* srw64_rdram;  // host.cpp

#ifdef __SWITCH__
std::string srw64_switch_log_tail();   // switch/switch_platform.cpp: console.log's tail
#endif
namespace srw64::debug {
namespace {
using json=nlohmann::json;
// The Library's map movie: which, where, and the songs and sounds it played (map_movie.hpp).
json map_movie_state() {
    const auto h=map_movie::played();
    json sounds=json::array();
    for(const auto& [tick,id]:h.sounds)sounds.push_back({tick,id});
    return {{"movie",h.movie},{"tick",h.tick},{"playing",h.playing},{"songs",h.songs},{"sounds",sounds}};
}
using namespace std::chrono_literals;

std::filesystem::path output;
json host_info;
bool running{};
bool prepared{},failed_switch{};  // start() has run; a listen that failed, until the switch changes
uint64_t shots{};
std::mutex shot_mutex;

struct Task {std::function<json()> work;std::promise<json> result;};
std::mutex queue_mutex;
std::deque<std::shared_ptr<Task>> queue;

// Runs on the window thread, which services the queue every frame.
json on_window(std::function<json()> work) {
    auto task=std::make_shared<Task>();
    task->work=std::move(work);
    auto future=task->result.get_future();
    {std::lock_guard lock(queue_mutex);queue.push_back(task);}
    if(future.wait_for(5s)!=std::future_status::ready) {
        // Android can pause the window thread while the system Files app is open.
        // Discard work that has not started; callbacks already running own their
        // arguments, so returning this timeout cannot leave dangling references.
        {std::lock_guard lock(queue_mutex);std::erase(queue,task);}
        throw RpcError(ServerError,"the window thread did not answer within 5 s");
    }
    return future.get();
}

std::string utf8(const std::u16string& value){return dialogue::utf8(value);}
json name_page() {
    const auto request=names::request();
    json page={{"visible",request.visible},{"active",request.active},{"pending",request.pending},
               {"person",request.person},{"serial",request.serial}};
    if(request.person==names::Selection) {   // the protagonist selection page
        page["route"]=request.route;page["choices"]=json::array();
        for(const auto& choice:request.choices)page["choices"].push_back({
            {"protagonist",utf8(choice.names[0][0]+u"・"+choice.names[0][1])},
            {"partner",utf8(choice.names[1][0]+u"・"+choice.names[1][1])}});
    }
    return page;
}
json dialogue_state(bool full_history) {
    auto state=dialogue::state();
    if(state.is_null() || full_history)return state;
    auto& history=state["history"];
    if(history.size()>3)history=json(std::vector<json>(history.end()-3,history.end()));
    return state;
}
// A choice (3D44, handler 8009FA94 on the script VM at engine+0x948): its operands past the
// opcode (window slot, option count, text id of the first option), the cursor (+0x2C, the
// answer 3DD9 + cursor goes to engine+0x994 on A) and the phase (+0x26: 0 before its window
// opens, 1 while it waits). The reader's state does not show it (unit_name.hpp answers the
// naming one before any window); a shooting script reads this and uses choice.pick.
json choice_state() {
    constexpr uint32_t owner=0x8015F950+0x948;
    json state={{"active",false}};
    if(!srw64_rdram)return state;
    const uint32_t handler=guest::read(srw64_rdram,owner+0x30,4);
    if(handler!=0x8009FA94)return state;
    const uint32_t pc=guest::read(srw64_rdram,owner+0x1C,4);
    if(!guest::valid(pc,6))return state;
    state["active"]=true;state["options"]=guest::read(srw64_rdram,pc+2,2);state["text_id"]=guest::read(srw64_rdram,pc+4,2);
    state["cursor"]=guest::read(srw64_rdram,owner+0x2C,2);state["phase"]=guest::read(srw64_rdram,owner+0x26,2);
    state["last_answer"]=guest::read(srw64_rdram,0x801602E4,2);
    return state;
}
// Moves the choice's cursor to `index` and presses A for a few polls.
json choice_pick(const json& params) {
    constexpr uint32_t owner=0x8015F950+0x948;
    const auto state=choice_state();
    if(!state["active"].get<bool>())throw RpcError(ServerError,"no choice is open");
    if(!params.contains("index") || !params["index"].is_number_unsigned())throw RpcError(InvalidParams,"index must be the option number from 0");
    const unsigned index=params["index"].get<unsigned>(),options=state["options"].get<unsigned>();
    if(index>=options)throw RpcError(InvalidParams,"index must be below "+std::to_string(options));
    if(state["phase"].get<unsigned>()!=1)throw RpcError(ServerError,"the choice's window is not up yet");
    guest::write16(srw64_rdram,owner+0x2C,uint16_t(index));
    srw64_debug_buttons(0x8000,params.value("vis",4u));
    return {{"vi",srw64_current_vi()},{"index",index},{"options",options},{"text_id",state["text_id"]}};
}
// A choice box on demand (a recording of the moment of choosing): an event of optional
// dialogue lines (3D3E, one text id each; `line_op` picks another of 3D3E-3D43) and one 3D44
// [window slot, option count, option text] run by the script injection at the next idle frame
// of the player's phase, like victory. The option text is one text whose <BR> lines are the
// options (docs/script/stage-script-exploration.md); the answer lands in 801602E4.
// An injected event (script_inject.hpp) queued and waited for: "running"/"done" with `extra`
// in the reply, or an error naming why the map never had an idle frame in time.
json inject_event(const std::vector<uint16_t>& words,int timeout_ms,json extra) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout_ms);
    const auto sequence=script_inject::queue(words);
    if(!sequence)throw RpcError(ServerError,"another injected script is waiting or running");
    auto reply=[&](const std::string& where){json r=extra;r["vi"]=srw64_current_vi();r["script"]=where;return r;};
    for(std::string waiting;;) {
        const auto where=script_inject::progress(sequence,&waiting);
        if(where=="running" || where=="done")return reply(where);
        if(where=="dropped")throw RpcError(ServerError,"the script injection dropped it");
        if(std::chrono::steady_clock::now()>=deadline) {
            script_inject::withdraw(sequence);
            const auto now=script_inject::progress(sequence);
            if(now=="running" || now=="done")return reply(now);
            throw RpcError(ServerError,"no idle frame on the player's phase: "+(waiting.empty()?std::string("not yet checked"):waiting));
        }
        std::this_thread::sleep_for(5ms);
    }
}
json choice_show(const json& params) {
    if(!params.contains("text_id") || !params["text_id"].is_number_unsigned())throw RpcError(InvalidParams,"text_id must be the option text's id");
    const unsigned text=params["text_id"].get<unsigned>(),options=params.value("options",2u),slot=params.value("slot",0u);
    if(text>0xFFFF || options<1 || options>8 || slot>1)throw RpcError(InvalidParams,"options 1-8, slot 0 or 1, text_id below 65536");
    unsigned line_op=0x3D3E;
    if(params.contains("line_op")) {
        line_op=unsigned(std::stoul(params["line_op"].get<std::string>(),nullptr,16));
        if(line_op<0x3D3E || line_op>0x3D43)throw RpcError(InvalidParams,"line_op is one of 3D3E to 3D43");
    }
    std::vector<uint16_t> words={0,0,0,0,0};
    if(params.contains("lines"))for(const auto& line:params["lines"]) {
        if(!line.is_number_unsigned() || line.get<unsigned>()>0xFFFF)throw RpcError(InvalidParams,"lines are text ids");
        words.push_back(uint16_t(line_op));words.push_back(uint16_t(line.get<unsigned>()));
    }
    words.insert(words.end(),{0x3D44,uint16_t(slot),uint16_t(options),uint16_t(text),0xFFFF});
    return inject_event(words,params.value("timeout_ms",10000),{{"text_id",text},{"options",options}});
}
// dialogue.show {lines: [text ids], line_op?, timeout_ms?}: the lines said on the tactical map
// as an injected event (one 3D3E each; 3D3E-3D43 by line_op), at the next idle frame of the
// player's phase. For a line a recording could not reach through its own event (a clear's
// ending that needs conditions the condensed stage lacks): the same picture, the map behind.
json dialogue_show(const json& params) {
    if(!params.contains("lines") || !params["lines"].is_array() || params["lines"].empty())throw RpcError(InvalidParams,"lines must be a list of text ids");
    unsigned line_op=0x3D3E;
    if(params.contains("line_op")) {
        line_op=unsigned(std::stoul(params["line_op"].get<std::string>(),nullptr,16));
        if(line_op<0x3D3E || line_op>0x3D43)throw RpcError(InvalidParams,"line_op is one of 3D3E to 3D43");
    }
    std::vector<uint16_t> words={0,0,0,0,0};
    for(const auto& line:params["lines"]) {
        if(!line.is_number_unsigned() || line.get<unsigned>()>0xFFFF)throw RpcError(InvalidParams,"lines are text ids");
        words.push_back(uint16_t(line_op));words.push_back(uint16_t(line.get<unsigned>()));
    }
    words.push_back(0xFFFF);
    return inject_event(words,params.value("timeout_ms",10000),{{"lines",params["lines"]}});
}
json rules_state() {
    const unsigned fixes=rules::active_fixes();
    json ids=json::array();
    for(const auto& entry:rules::catalog)if(fixes&entry.fix)ids.push_back(entry.id);
    return ids;
}

uint16_t button_mask(const json& value) {
    static const std::pair<const char*,uint16_t> names[]={{"a",0x8000},{"b",0x4000},{"z",0x2000},{"start",0x1000},
        {"up",0x800},{"down",0x400},{"left",0x200},{"right",0x100},{"l",0x20},{"r",0x10},
        {"c_up",8},{"c_down",4},{"c_left",2},{"c_right",1}};
    if(value.is_number_unsigned())return uint16_t(value.get<unsigned>());
    if(!value.is_string())throw RpcError(InvalidParams,"buttons must be names like \"a+start\" or a mask");
    uint16_t mask=0;
    const auto text=value.get<std::string>();
    size_t start=0;
    while(start<=text.size()) {
        const auto plus=text.find('+',start);
        const auto name=text.substr(start,plus==std::string::npos?std::string::npos:plus-start);
        bool known=false;
        for(const auto& [key,bit]:names)if(name==key){mask|=bit;known=true;}
        if(!known)throw RpcError(InvalidParams,"unknown button '"+name+"'");
        if(plus==std::string::npos)break;
        start=plus+1;
    }
    return mask;
}

// Controller buttons by name, "a+r2": the Steam Deck's names, pressing what the default
// bindings give them (input_bindings.hpp); a remapped controller is not followed.
uint32_t pad_mask(const std::string& text) {
    static const std::pair<const char*,uint32_t> names[]={{"a",0x8000},{"b",0x4000},{"x",0x0002},{"y",input::pad_animation},
        {"l3",input::pad_language},{"r3",input::pad_images},{"r4",input::pad_speed},
        {"menu",0x1000},{"up",0x800},{"down",0x400},{"left",0x200},{"right",0x100},{"l1",0x20},{"r1",0x10},
        {"rs_up",8},{"rs_down",4},{"rs_left",2},{"rs_right",1},
        {"ls_up",1u<<16},{"ls_down",1u<<17},{"ls_left",1u<<18},{"ls_right",1u<<19},
        {"view",input::pad_view},{"l2",input::pad_l2},{"r2",input::pad_r2},
        {"pause",input::pad_pause}};  // no Deck button: P on the keyboard
    uint32_t mask=0;
    size_t start=0;
    while(start<=text.size()) {
        const auto plus=text.find('+',start);
        const auto name=text.substr(start,plus==std::string::npos?std::string::npos:plus-start);
        bool known=false;
        for(const auto& [key,bit]:names)if(name==key){mask|=bit;known=true;}
        if(!known)throw RpcError(InvalidParams,"unknown pad button '"+name+"'");
        if(plus==std::string::npos)break;
        start=plus+1;
    }
    return mask;
}
// Same fields as keys: down, up, press (+ hold_ms), release_all.
json pad_buttons(const json& params) {
    auto& held=pad();
    auto mask=[&](const char* field){return pad_mask(params[field].get<std::string>());};
    if(params.value("release_all",false))held=0;
    if(params.contains("down"))held|=mask("down");
    if(params.contains("up"))held&=~mask("up");
    if(params.contains("press")) {
        const auto buttons=mask("press");
        const auto hold=params.value("hold_ms",120);
        if(hold<0 || hold>10000)throw RpcError(InvalidParams,"hold_ms must be 0..10000");
        held|=buttons;
        std::this_thread::sleep_for(std::chrono::milliseconds(hold));
        held&=~buttons;
    }
    return {{"held",held.load()},{"vi",srw64_current_vi()}};
}

json status(const json& params) {
    json state={{"vi",srw64_current_vi()},{"mode",srw64_rdram?guest::read(srw64_rdram,0x8015DA02,1):0},{"pid",transport::process_id()},{"run",output.string()},{"host",host_info},{"graphics",srw64_graphics_info()},
        {"image_mode",{{"current",presentation::image_mode.current()},{"requested",presentation::image_mode.requested()},
                       {"hd_available",presentation::image_mode.enabled()}}},
        {"aspect",settings::wide_picture()?"auto":"4:3"},{"picture_width",frame::picture_width.load()},
        {"frame_lists",frame_rate::lists.load()},{"presents",frame_rate::presents.load()},{"rt64_original_rate",frame_rate::original_rate.load()},{"lists_without_rate",frame_rate::lists_without_rate.load()},{"audio_stats",[]{const auto a=srw64_audio_stats();return json{{"rate",a.rate},{"queues",a.queues},{"queued_before_frames",a.queued_before_frames},{"asks",a.asks},{"asked_queue_frames",a.asked_queue_frames},{"told_frames",a.told_frames},{"told_capped",a.told_capped},{"empty",a.empty},{"gaps",std::vector<uint64_t>(std::begin(a.gaps),std::end(a.gaps))}};}()},{"present_steps",{frame_rate::present_steps[0].load(),frame_rate::present_steps[1].load(),frame_rate::present_steps[2].load(),frame_rate::present_steps[3].load()}},{"present_gaps",{frame_rate::present_gaps[0].load(),frame_rate::present_gaps[1].load(),frame_rate::present_gaps[2].load(),frame_rate::present_gaps[3].load(),frame_rate::present_gaps[4].load()}},
        {"game_speed",{{"double",settings::game_speed_double()},{"level",game_speed::level.load()},{"top",game_speed::top_level()},{"running",game_speed::running.load()}}},
        {"paused",game_pause::on()},
        {"draw_skip",{{"slow",draw_skip::slow.load()},{"every",draw_skip::every.load()},{"skipped",draw_skip::skipped.load()},{"holds",draw_skip::holds.load()}}},
#ifdef __ANDROID__
        {"big_cores",{{"mode",big_cores::mode()},{"on",big_cores::on.load()},{"bound",big_cores::bound.load()},{"released",big_cores::released.load()}}},
#endif
        {"sched",{{"latch_slow_spells",sched_rate::latch_slow_spells.load()},{"logic_ticks",std::vector<uint64_t>(std::begin(sched_rate::logic_ticks),std::end(sched_rate::logic_ticks))},{"picture_ticks",std::vector<uint64_t>(std::begin(sched_rate::picture_ticks),std::end(sched_rate::picture_ticks))},{"factor",sched_rate::factor()},{"retraces",sched_rate::retraces.load()},{"audio_skipped",sched_rate::audio_skipped.load()},{"interval",srw64_rdram?guest::read(srw64_rdram,0x8010F0C8,4):0},{"rendered",srw64_rdram?guest::read(srw64_rdram,0x8010E09C,4):0},{"sync_mode",srw64_rdram?guest::read(srw64_rdram,0x8010F5DC,1):0}}},
        {"wide_map",{{"extra",wide_map::extra()},{"shown",wide_map::map_shown()},{"placed",wide_map::placed_draws()},{"map_width",wide_map::map_width_seen()},{"scroll_x",wide_map::scroll_seen()}}},
        {"rules",rules_state()},{"keys_held",key_list(keyboard().held())},
        {"intro",intro::state()},{"dialogue",dialogue_state(params.value("history",false))},{"choice",choice_state()},{"name_page",name_page()},
        {"mini_stage",mini_stage::snapshot()},{"story_mod",story_mod::snapshot()},{"battle_page",battle_page::state()},{"link_page",link_page::state()},{"intermission_page",intermission_page::state()},{"upgrade_page",upgrade_page::state()},{"parts_page",parts_page::state()},{"ability_page",ability_page::state()},{"swap_page",swap_page::state()},{"save_page",save_page::state()},{"title_page",title_page::state()},{"battle_viewer",battle_viewer::state()},{"map_movie",map_movie_state()},{"move_jump",move_jump::state()},{"enemy_cycle",enemy_cycle::state()},{"quick_load",quick_load::state()},{"mouse",mouse::state()},{"pad_held",pad().load()},{"ui_text",ui_text::state()},{"notices",notices::recent()}};
    const auto window=on_window([] {
        return json{{"window",srw64_window_status()},{"locale",localization::catalog().locale},
                    {"settings_window",settings_window::visible()},{"ui",debug_ui::summary()},
                    {"filter",[]{const auto f=post_filter::status();return json{{"available",f.available},{"loading",f.loading},{"preset",f.preset},{"error",f.error}};}()}};
    });
    state.update(window);
    state["music"]=music::status();   // MOD music (music.hpp)
    return state;
}

json keys(const json& params) {
    auto& board=keyboard();
    auto mask=[&](const char* field){
        try {return parse_keys(params[field].get<std::string>());}
        catch(const std::exception& error){throw RpcError(InvalidParams,error.what());}
    };
    if(params.value("release_all",false))board.release_all();
    if(params.contains("down"))board.down(mask("down"));
    if(params.contains("up"))board.up(mask("up"));
    if(params.contains("press")) {
        const auto keys=mask("press");
        const auto hold=params.value("hold_ms",120);
        if(hold<0 || hold>10000)throw RpcError(InvalidParams,"hold_ms must be 0..10000");
        board.down(keys);
        std::this_thread::sleep_for(std::chrono::milliseconds(hold));
        board.up(keys);
    }
    return {{"held",key_list(board.held())},{"vi",srw64_current_vi()}};
}

json screenshot(const json& params) {
    std::filesystem::path path;
    if(params.contains("path"))path=params["path"].get<std::string>();
    else {
        std::lock_guard lock(shot_mutex);
        std::filesystem::create_directories(output/"debug-shots");
        path=output/"debug-shots"/("shot-"+std::to_string(++shots)+".png");
    }
    if(params.contains("window") && params["window"]!="game")
        return on_window([=]{return debug_ui::capture(params,path);});
    auto result=screenshots().capture(path,std::chrono::milliseconds(params.value("timeout_ms",3000)));
    if(!result)throw RpcError(ServerError,"no frame was presented in time (is the game paused or minimised?)");
    if(result->contains("error"))throw RpcError(ServerError,(*result)["error"].get<std::string>());
    if(params.value("overlays",true))result->update(on_window([=]{return debug_ui::compose(path);}));
    return *result;
}

json settings(const json& params) {
    json done=json::object();
    if(params.contains("rules")) {
        const auto& value=params["rules"];
        unsigned fixes=0;
        if(value.is_string()) {
            const auto name=value.get<std::string>();
            if(name=="defaults")fixes=rules::default_fixes;
            else if(name=="original")fixes=0;
            else if(name=="all")fixes=rules::all_fixes;
            else try{fixes=rules::parse(name);}catch(const std::exception& error){throw RpcError(InvalidParams,error.what());}
        } else if(value.is_array()) {
            for(const auto& id:value)
                try{fixes|=rules::parse(id.get<std::string>());}catch(const std::exception& error){throw RpcError(InvalidParams,error.what());}
        } else throw RpcError(InvalidParams,"rules must be a preset name, an id list or a comma list");
        rules::set_fixes(fixes);
        done["rules"]=rules_state();
    }
    if(params.contains("images")) {
        const auto images=params["images"].get<std::string>();
        if(images!="original" && images!="hd")throw RpcError(InvalidParams,"images must be original or hd");
        presentation::image_mode.request(images=="hd");
        done["images"]=images;
    }
    if(params.contains("battle_ui")) {
        const auto ui=params["battle_ui"].get<std::string>();
        if(ui!="native" && ui!="hd" && ui!="original")throw RpcError(InvalidParams,"battle_ui must be native, hd or original");
        on_window([=]{settings::set_battle_ui(settings::battle_ui_from(ui));return json(nullptr);});
        done["battle_ui"]=ui;
    }
    if(params.contains("weapon_upgrade")) {
        const auto mode=params["weapon_upgrade"].get<std::string>();
        if(mode!="unified" && mode!="single")throw RpcError(InvalidParams,"weapon_upgrade must be unified or single");
        on_window([=]{settings::set_unified_weapon_upgrades(mode=="unified");return json(nullptr);});
        done["weapon_upgrade"]=mode;
    }
    if(params.contains("aspect")) {
        const auto aspect=params["aspect"].get<std::string>();
        if(aspect!="auto" && aspect!="4:3")throw RpcError(InvalidParams,"aspect must be auto or 4:3");
        on_window([=]{settings::set_wide_picture(aspect=="auto");return json(nullptr);});
        done["aspect"]=aspect;
    }
    if(params.contains("refresh_rate")) {
        const auto rate=params["refresh_rate"].get<std::string>();
        if(rate!="original" && rate!="60" && rate!="display")throw RpcError(InvalidParams,"refresh_rate must be original, 60 or display");
        on_window([=]{settings::set_refresh_rate(settings::refresh_rate_from(rate));return json(nullptr);});
        done["refresh_rate"]=rate;
    }
    if(params.contains("show_fps")) {
        const auto& value=params["show_fps"];   // a bool, or "true" / "false" from a client that sends strings
        if(!value.is_boolean() && !(value.is_string() && (value=="true" || value=="false")))throw RpcError(InvalidParams,"show_fps must be true or false");
        const bool show=value.is_boolean()?value.get<bool>():value=="true";
        on_window([=]{settings::set_show_fps(show);return json(nullptr);});
        done["show_fps"]=show;
    }
    if(params.contains("game_speed")) {
        const auto& value=params["game_speed"];
        const int speed=value.is_number()?value.get<int>():value.is_string()?std::atoi(value.get<std::string>().c_str()):0;
        if(speed<1 || speed>int(settings::game_speed_top()))throw RpcError(InvalidParams,"game_speed must be 1 to "+std::to_string(settings::game_speed_top()));
        on_window([=]{settings::set_game_speed_level(unsigned(speed));return json(nullptr);});
        done["game_speed"]=speed;
    }
    if(params.contains("ui_size")) {
        const auto size=params["ui_size"].get<std::string>();
        if(size!="standard" && size!="large" && size!="largest")throw RpcError(InvalidParams,"ui_size must be standard, large or largest");
        on_window([=]{settings::set_ui_size(size=="largest"?settings::UiSize::Largest:size=="large"?settings::UiSize::Large:settings::UiSize::Standard);return json(nullptr);});
        done["ui_size"]=size;
    }
    if(params.contains("intermission_ui")) {
        const auto ui=params["intermission_ui"].get<std::string>();
        if(ui!="native" && ui!="original")throw RpcError(InvalidParams,"intermission_ui must be native or original");
        on_window([=]{settings::set_native_intermission_ui(ui=="native");return json(nullptr);});
        done["intermission_ui"]=ui;
    }
    if(params.contains("name_entry_ui")) {
        const auto ui=params["name_entry_ui"].get<std::string>();
        if(ui!="native" && ui!="original")throw RpcError(InvalidParams,"name_entry_ui must be native or original");
        on_window([=]{settings::set_native_name_entry_ui(ui=="native");return json(nullptr);});
        done["name_entry_ui"]=ui;
    }
    if(params.contains("title_ui")) {
        const auto ui=params["title_ui"].get<std::string>();
        if(ui!="native" && ui!="original")throw RpcError(InvalidParams,"title_ui must be native or original");
        on_window([=]{settings::set_native_title_ui(ui=="native");return json(nullptr);});
        done["title_ui"]=ui;
    }
    if(params.contains("dialogue_hints")) {
        // "off" keeps the reading controls bar off the picture (a recording); "auto" and
        // "always" are the player's setting.
        const auto hints=params["dialogue_hints"].get<std::string>();
        if(hints!="off" && hints!="auto" && hints!="always")throw RpcError(InvalidParams,"dialogue_hints must be off, auto or always");
        dialogue::set_hints_hidden(hints=="off");
        if(hints!="off")on_window([=]{settings::set_dialogue_hints_always(hints=="always");return json(nullptr);});
        done["dialogue_hints"]=hints;
    }
    if(params.contains("locale")) {
        const auto locale=params["locale"].get<std::string>();
        on_window([=]{settings::request_locale(locale);return json(nullptr);});
        done["locale"]=locale;
    }
    // Bezel and filter (docs/native/bezels-and-filters.md): absolute paths, "" for none.
    if(params.contains("bezel")) {
        const auto path=params["bezel"].get<std::string>();
        on_window([=]{settings::set_bezel(path);return json(nullptr);});
        done["bezel"]=path;
    }
    if(params.contains("filter")) {
        const auto path=params["filter"].get<std::string>();
        on_window([=]{settings::set_filter(path);return json(nullptr);});
        done["filter"]=path;
    }
    if(params.contains("filter_scale")) {
        const auto scale=params["filter_scale"].get<unsigned>();
        if(scale>4)throw RpcError(InvalidParams,"filter_scale must be 0-4");
        on_window([=]{settings::set_filter_scale(scale);return json(nullptr);});
        done["filter_scale"]=scale;
    }
    return done;
}

// A GAME OVER at the next idle frame of the player's phase (forced_game_over.hpp), waited for.
json game_over(const json& params) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(params.value("timeout_ms",10000));
    forced_game_over::request();
    while(!forced_game_over::applied()) {
        if(std::chrono::steady_clock::now()>=deadline) {
            const auto why=forced_game_over::cancel();
            if(const auto vi=forced_game_over::applied())return {{"vi",vi}};
            throw RpcError(ServerError,"no idle frame on the player's phase: "+(why.empty()?std::string("not at the map's idle"):why));
        }
        std::this_thread::sleep_for(5ms);
    }
    return {{"vi",forced_game_over::applied()}};
}

// A won stage: an event of one 3D4A (the stage's result screens, then its end event, type 14)
// run by the script injection at the next idle frame of the player's phase, waited for until
// the script engine has taken it.
json victory(const json& params) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(params.value("timeout_ms",10000));
    const auto sequence=script_inject::queue({0,0,0,0,0,0x3D4A,0xFFFF});
    if(!sequence)throw RpcError(ServerError,"another injected script is waiting or running");
    for(std::string waiting;;) {
        const auto where=script_inject::progress(sequence,&waiting);
        if(where=="running" || where=="done")return {{"vi",srw64_current_vi()},{"script",where}};
        if(where=="dropped")throw RpcError(ServerError,"the script injection dropped it");
        if(std::chrono::steady_clock::now()>=deadline) {
            script_inject::withdraw(sequence);
            const auto now=script_inject::progress(sequence);
            if(now=="running" || now=="done")return {{"vi",srw64_current_vi()},{"script",now}};
            throw RpcError(ServerError,"no idle frame on the player's phase: "+(waiting.empty()?std::string("not yet checked"):waiting));
        }
        std::this_thread::sleep_for(5ms);
    }
}

json wait_vi(const json& params) {
    const auto target=params.value("vi",uint64_t{0});
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(params.value("timeout_ms",10000));
    while(srw64_current_vi()<target) {
        if(std::chrono::steady_clock::now()>=deadline)throw RpcError(ServerError,"timed out at VI "+std::to_string(srw64_current_vi()));
        std::this_thread::sleep_for(5ms);
    }
    return {{"vi",srw64_current_vi()}};
}

std::string base64(std::string_view bytes) {
    static constexpr char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size()+2)/3*4);
    for(size_t i=0;i<bytes.size();i+=3) {
        const uint32_t n=uint32_t(uint8_t(bytes[i]))<<16|(i+1<bytes.size()?uint32_t(uint8_t(bytes[i+1]))<<8:0)|
                         (i+2<bytes.size()?uint32_t(uint8_t(bytes[i+2])):0);
        out+=digits[n>>18&63];out+=digits[n>>12&63];
        out+=i+1<bytes.size()?digits[n>>6&63]:'=';
        out+=i+2<bytes.size()?digits[n&63]:'=';
    }
    return out;
}
// A file this run wrote (a screenshot, a recording's frames, an event log), for a client on
// another machine that cannot open the path the host names: the Deck through ssh, a phone
// through adb. Only under the run directory; a relative path is taken from there.
std::filesystem::path run_file(const json& params) {
    if(!params.contains("path") || !params["path"].is_string())throw RpcError(InvalidParams,"path must be a string");
    std::filesystem::path path=params["path"].get<std::string>();
    if(path.is_relative())path=output/path;
    const auto root=std::filesystem::weakly_canonical(output),target=std::filesystem::weakly_canonical(path);
    if(std::mismatch(root.begin(),root.end(),target.begin(),target.end()).first!=root.end())
        throw RpcError(InvalidParams,"only files under the run directory "+root.string());
    return target;
}
// {path, offset, size}: up to 4 MiB from offset, as base64; size in the reply is the file's.
json read_run_file(const json& params) {
#ifdef __SWITCH__
    // Horizon opens or stats no file another handle is writing: console.log comes from the
    // log's own tail in memory (the last 512 KiB), the other open logs not at all.
    if(params.contains("path") && params["path"].is_string() &&
       std::filesystem::path(params["path"].get<std::string>()).filename()=="console.log") {
        const auto tail=::srw64_switch_log_tail();
        const uint64_t offset=params.value("offset",uint64_t{0});
        const uint64_t wanted=std::min<uint64_t>(params.value("size",uint64_t{1}<<20),uint64_t{4}<<20);
        const auto data=offset<tail.size()?tail.substr(size_t(offset),size_t(wanted)):std::string();
        return {{"path",(output/"console.log").string()},{"offset",offset},{"size",tail.size()},
                {"data",base64(data)},{"eof",offset+data.size()>=tail.size()}};
    }
#endif
    const auto path=run_file(params);
    std::error_code error;
    const auto total=std::filesystem::file_size(path,error);
    if(error)throw RpcError(ServerError,"cannot read "+path.string()+": "+error.message());
    const uint64_t offset=params.value("offset",uint64_t{0});
    const uint64_t wanted=std::min<uint64_t>(params.value("size",uint64_t{1}<<20),uint64_t{4}<<20);
    std::string data(size_t(offset<total?std::min(wanted,total-offset):0),'\0');
    std::ifstream in(path,std::ios::binary);
    in.seekg(std::streamoff(offset));
    in.read(data.data(),std::streamsize(data.size()));
    data.resize(size_t(in.gcount()));
    return {{"path",path.string()},{"offset",offset},{"size",total},{"data",base64(data)},{"eof",offset+data.size()>=total}};
}
json dispatch(const std::string& method,const json& params) {
    if(method=="status")return status(params);
    if(method=="keys")return keys(params);
    if(method=="pad")return pad_buttons(params);
    if(method=="buttons") {
        if(!params.contains("buttons"))throw RpcError(InvalidParams,"buttons needs buttons");
        const auto vis=params.value("vis",6);
        if(vis<1 || vis>600)throw RpcError(InvalidParams,"vis must be 1..600");
        srw64_debug_buttons(button_mask(params["buttons"]),vis);
        return {{"vi",srw64_current_vi()}};
    }
    if(method=="screenshot")return screenshot(params);
    if(method=="record.start") {
        const auto directory=output/("record-"+std::to_string(srw64_current_vi()));
        Recording::Options options;
        options.width=params.value("width",960u);options.fps=params.value("fps",30u);
        options.encode=params.value("encode",true);options.lockstep=params.value("lockstep",options.encode);
        options.ffmpeg=params.value("ffmpeg","");options.queue=params.value("queue",12u);
        if(!recording().start(directory,options))throw RpcError(ServerError,"already recording, or cannot write "+directory.string());
        return {{"directory",directory.string()},{"vi",srw64_current_vi()},{"fps",options.fps},{"encode",options.encode},{"lockstep",options.lockstep}};
    }
    if(method=="record.stop") {
        auto result=recording().stop();
        if(result.contains("error"))throw RpcError(ServerError,result["error"].get<std::string>());
        return result;
    }
    if(method=="ui.tree")return on_window([=]{return debug_ui::tree(params);});
    if(method=="ui.click")return on_window([=]{return debug_ui::click(params);});
    if(method=="ui.key")return on_window([=]{return debug_ui::key(params);});
    if(method=="ui.type")return on_window([=]{return debug_ui::type(params);});
    if(method=="menu")return on_window([=]{return debug_ui::menu(params);});
    if(method=="ui.drop")return on_window([=]{return debug_ui::drop(params);});
    if(method=="settings")return settings(params);
    if(method=="window")return on_window([=] {
        try{return srw64_window_control(params);}
        catch(const std::invalid_argument& error){throw RpcError(InvalidParams,error.what());}
    });
    if(method=="mouse")return on_window([=] {
        try{return srw64_mouse_inject(params);}
        catch(const std::invalid_argument& error){throw RpcError(InvalidParams,error.what());}
    });
    if(method=="wait_vi")return wait_vi(params);
    if(method=="game_over")return game_over(params);
    if(method=="victory")return victory(params);
    if(method=="mini_stage.load") {
        // `route` 0-3 (Brad, Manami, Ark, Selain) in place of the stage's own; a stage names
        // none plays as Ark.
        std::optional<unsigned> route;
        if(params.contains("route") && !params["route"].is_null()) {
            if(!params["route"].is_number_unsigned() || params["route"].get<unsigned>()>3)throw RpcError(InvalidParams,"route must be 0-3 (Brad, Manami, Ark, Selain)");
            route=params["route"].get<unsigned>();
        }
        const auto name=mini_stage::load_file(params.at("path").get<std::string>(),true,route);
        return {{"name",name},{"restart",mini_stage::snapshot().value("restarting",false)}};
    }
    if(method=="choice.pick")return choice_pick(params);
    if(method=="choice.show")return choice_show(params);
    if(method=="dialogue.show")return dialogue_show(params);
    // The next generic battle quotes forced to given records (quote_force.hpp): the speaker and
    // the context follow from each record itself; `slot` is accepted for old callers. `text_id`
    // one record, `text_ids` several (a whole exchange); either -1/4294967295 clears them all.
    if(method=="quote.force") {
        std::vector<int> records;
        if(params.contains("text_ids")) {
            if(!params["text_ids"].is_array())throw RpcError(InvalidParams,"text_ids must be a list of battle quote records");
            for(const auto& v:params["text_ids"]) { if(!v.is_number_unsigned())throw RpcError(InvalidParams,"text_ids must be battle quote records"); records.push_back(int(v.get<unsigned>())); }
        } else {
            if(!params.contains("text_id") || !params["text_id"].is_number_unsigned())throw RpcError(InvalidParams,"text_id must be a battle quote record");
            records.push_back(int(params["text_id"].get<unsigned>()));
        }
        const bool clear=records.size()==1 && records[0]<0;
        if(!clear && !quote_force::rom)throw RpcError(InvalidParams,"the ROM's quote segments are not loaded");
        json served_ids=json::array();
        for(const auto& s:quote_force::served_ids) if(s.load()>=0)served_ids.push_back(s.load());
        if(clear)quote_force::clear();
        else for(int r:records) if(r>=0 && !quote_force::add(r))throw RpcError(InvalidParams,"quote.force holds 8 records at most");
        json pending=json::array();
        for(const auto& p:quote_force::pending) if(p.load()>=0)pending.push_back(p.load());
        return {{"vi",srw64_current_vi()},{"text_id",pending.empty()?-1:pending[0].get<int>()},{"pending",pending},{"served_ids",served_ids},
                {"served",quote_force::served.load()},{"seen",quote_force::seen.load()},{"last_voice",quote_force::last_voice.load()},
                {"last_context",quote_force::last_context.load()},{"last_drawn",quote_force::last_drawn.load()}};
    }
    // Back to the title the way F10 asks (quick_load.hpp): the original's Z+START reset on the
    // map, the intermission or the world map, refused with a notice elsewhere.
    if(method=="title.return"){quick_load::request_title();return {{"vi",srw64_current_vi()},{"usable",quick_load::usable_title()}};}
    // Straight to the title at the next frame, from wherever the game is (a recording script).
    if(method=="title.reset"){mini_stage::request_title_reset();return {{"vi",srw64_current_vi()}};}
    if(method=="memory.read") {
        // Guest RAM as hex, read without stopping the game (a debugging view, not a snapshot).
        const uint32_t address=params.at("address").get<uint32_t>(),size=params.value("size",4u);
        if(!srw64_rdram || size>0x10000 || !guest::valid(address,size))throw RpcError(InvalidParams,"address or size out of RDRAM");
        std::string hex;char byte[3];
        for(uint32_t i=0;i<size;++i){std::snprintf(byte,sizeof byte,"%02X",guest::read(srw64_rdram,address+i,1));hex+=byte;}
        return {{"address",address},{"size",size},{"hex",hex},{"vi",srw64_current_vi()}};
    }
    if(method=="memory.write") {
        // Bytes into guest RAM, between the game's own writes (for probes such as forcing a
        // battle background; a debug session only, never the player's game).
        const uint32_t address=params.at("address").get<uint32_t>();
        const std::string hex=params.at("hex").get<std::string>();
        if(hex.size()%2 || hex.size()>2*0x1000)throw RpcError(InvalidParams,"hex must be whole bytes, at most 4096");
        if(!srw64_rdram || !guest::valid(address,uint32_t(hex.size()/2)))throw RpcError(InvalidParams,"address or size out of RDRAM");
        for(size_t i=0;i<hex.size();i+=2)guest::write8(srw64_rdram,address+uint32_t(i/2),uint8_t(std::stoul(hex.substr(i,2),nullptr,16)));
        return {{"address",address},{"size",hex.size()/2},{"vi",srw64_current_vi()}};
    }
    if(method=="viewer.start") {
        // The battle viewer's prototype (battle_viewer.hpp): raw participant-record writes.
        try{return battle_viewer::request(params);}
        catch(const std::exception& error){throw RpcError(InvalidParams,error.what());}
    }
    if(method=="file.read")return read_run_file(params);
    if(method=="file.remove") {
        const auto path=run_file(params);
        if(path==std::filesystem::weakly_canonical(output))throw RpcError(InvalidParams,"not the run directory itself");
        std::error_code error;
        const auto removed=std::filesystem::remove_all(path,error);
        if(error)throw RpcError(ServerError,"cannot remove "+path.string()+": "+error.message());
        return {{"removed",removed}};
    }
    if(method=="quit"){srw64_debug_quit();return {{"quitting",true}};}
    if(method=="methods")return {"status","keys","pad","buttons","screenshot","record.start","record.stop","ui.tree","ui.click","ui.key","ui.type",
                                 "menu","ui.drop","settings","window","mouse","wait_vi","game_over","victory","mini_stage.load","choice.pick","choice.show","dialogue.show","title.return","title.reset","quote.force","memory.read","memory.write","viewer.start","file.read","file.remove",
                                 "quit","methods"};
    throw RpcError(MethodNotFound,"unknown method '"+method+"'");
}

std::string handle(const std::string& line) {
    Call call;
    try{call=parse_call(line);}
    catch(const RpcError& error){return failure(nullptr,error.code,error.what());}
    try{return reply(call.id,dispatch(call.method,call.params));}
    catch(const RpcError& error){return failure(call.id,error.code,error.what());}
    catch(const std::exception& error){return failure(call.id,ServerError,error.what());}
}

}

bool enabled(){return running;}

namespace {
// Starts listening; `announce`: switched on in the About page, so a banner says so.
void listen_now(bool announce) {
    running=true;  // before the first connection can queue window-thread work
    try {
        const auto endpoint=transport::listen(output,handle);
        settings::set_debug_endpoint({endpoint.address,output.string()});
        std::fprintf(stderr,"SRW64_DEBUG tcp=%s endpoint=%s\n",endpoint.address.c_str(),endpoint.file.string().c_str());
        if(announce)notices::post("debug",localization::catalog().ui("debug_interface_notice"));
    } catch(...) {
        running=false;
        throw;
    }
}
// The switch turned off: no new connections, the open ones ended, debug.json removed.
void stop_now() {
    transport::stop();
    running=false;
    settings::set_debug_endpoint({});
    std::deque<std::shared_ptr<Task>> work;
    {std::lock_guard lock(queue_mutex);work.swap(queue);}
    for(auto& task:work)task->result.set_exception(std::make_exception_ptr(RpcError(ServerError,"the debug interface was switched off")));
    std::fprintf(stderr,"SRW64_DEBUG stopped\n");
}
}

void start(const std::filesystem::path& directory,json host) {
    output=directory;host_info=std::move(host);prepared=true;
    // --debug (SRW64_DEBUG=1) listens before the window opens, as the tools expect; the
    // About page's switch is followed from the first frame (service_main).
    if(settings::debug_interface_forced())listen_now(false);
}

void stop() {
    if(running)stop_now();
}

void service_main() {
    if(prepared) {
        const bool forced=settings::debug_interface_forced(),wanted=forced || settings::debug_interface();
        if(!wanted)failed_switch=false;
        if(wanted && !running && !failed_switch) {
            try{listen_now(!forced);}
            catch(const std::exception& error){failed_switch=true;std::fprintf(stderr,"SRW64_DEBUG_FAILED %s\n",error.what());}
        } else if(!wanted && running) {
            stop_now();
        }
    }
    if(!running)return;
    std::deque<std::shared_ptr<Task>> work;
    {std::lock_guard lock(queue_mutex);work.swap(queue);}
    for(auto& task:work) {
        try{task->result.set_value(task->work());}
        catch(...){task->result.set_exception(std::current_exception());}
    }
}
}
