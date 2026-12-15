// Offline layout audit of the shared UI (src/native/ui/frontend.cpp) with recorded page
// states: no ROM, no game thread. Every page adapter below is a stand-in that returns
// the fixture's state. For each fixture the page is laid out at the requested window
// size, saved as a screenshot, and text that runs out of its box is reported.
// Built and driven by run_audit.py (docs/guide/ui-layout-audit.md).
#include "frontend.hpp"
#include "probe_surface.hpp"
#include "localization/catalog.hpp"
#include "presentation_settings.hpp"
#include "presentation/image_mode.hpp"
#include "update_check.hpp"
#include "bug_report.hpp"
#include "cheats.hpp"
#include "post_filter.hpp"
#include "game_frame.hpp"
#include "native_name_entry.hpp"
#include "link_page.hpp"
#include "battle_page.hpp"
#include "intermission_page.hpp"
#include "upgrade_page.hpp"
#include "parts_page.hpp"
#include "ability_page.hpp"
#include "swap_page.hpp"
#include "save_page.hpp"
#include "save_store.hpp"
#include "title_page.hpp"
#include "settings_window.hpp"
#include "debug_ui.hpp"
#include "app_menu.hpp"
#include "battle_viewer.hpp"
#include "campaign_switch.hpp"
#include "library.hpp"
#include "quick_load.hpp"
#include "stage_info.hpp"
#include "text_update.hpp"
#include "autosave.hpp"
#include "mod_library.hpp"
#include "map_movie.hpp"
#include "web_link.hpp"
#include "native_sprite.hpp"
#include "native_portrait.hpp"
#include "ui_renderer_gl.hpp"
#include "native_dialogue.hpp"
#include "native_intro.hpp"
#include "native_sprite.hpp"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <algorithm>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>

using json=nlohmann::json;
namespace fs=std::filesystem;

// ---- stand-ins for the game-side modules ------------------------------------------
namespace fixture {
std::map<std::string,json> states;
unsigned generation=0;   // bumped when a fixture's states are put in
json get(const std::string& page){auto it=states.find(page);return it==states.end()?json{{"visible",false}}:it->second;}
}
#define PAGE(ns) namespace srw64::ns { json state(){return fixture::get(#ns);} void answer(uint64_t,const std::string&){} \
    bool owns_input(){return false;} void window_claim_input(bool){} \
    std::pair<std::shared_ptr<const json>,uint64_t> shared_state(){return {std::make_shared<const json>(fixture::get(#ns)),fixture::generation};} }
PAGE(battle_page) PAGE(intermission_page) PAGE(upgrade_page) PAGE(parts_page) PAGE(ability_page) PAGE(swap_page) PAGE(save_page) PAGE(title_page)
// The セーブ settings page: the library is on, with the fixture's import folder.
namespace srw64::save_store {
Settings value;
bool enabled(){return true;}
fs::path library_directory(){return "/Users/player/Library/Application Support/SRW64Recomp/saves";}
Settings settings(){return value;} void set_settings(const Settings& v){value=v;}
json import_candidates(){return fixture::get("save_store").value("import",json::array());}
std::optional<unsigned> import_slot(const std::string&,unsigned,bool,std::string&){return 3u;}
std::vector<fs::path> export_all(std::string&){return {};}
}
namespace srw64::link_page {
Request request() {
    Request r;const auto s=fixture::get("link_page");r.visible=s.value("visible",false);r.serial=1;
    for(unsigned i=0;i<3;++i){r.joined[i]=s.value("joined",json::array({true,true,true}))[i];r.scheduled[i]=s.value("scheduled",json::array({false,false,false}))[i];}
    return r;
}
void answer(uint64_t,unsigned,bool){} bool owns_input(){return false;} void window_claim_input(bool){}
}
namespace srw64::names {
DefaultNames& default_names(){static DefaultNames names;return names;}
Request request(){return {};} bool owns_input(){return false;} void window_claim_input(bool){}
void select(uint64_t,unsigned){} void choose(uint64_t,unsigned){} void review(uint64_t,bool){}
}
namespace srw64::settings {
bool mod_music(){return false;} void set_mod_music(bool){} unsigned mod_music_volume(){return 100;} void set_mod_music_volume(unsigned){}
bool mod_voice(){return false;} void set_mod_voice(bool){} unsigned mod_voice_volume(){return 100;} void set_mod_voice_volume(unsigned){}
const char* mod_voice_speed(){return "original";} void set_mod_voice_speed(const std::string&){}
bool mod_voice_wait(){return true;} void set_mod_voice_wait(bool){}
BattleUi battle_value=BattleUi::Native;UiSize size_value=UiSize::Largest;std::string page="general";
bool intermission=true,name_entry=true,title=true,wide=true;
BattleUi battle_ui(){return battle_value;}
BattleUi battle_ui_from(std::string_view v){return v=="hd"?BattleUi::HD:v=="original"?BattleUi::Original:BattleUi::Native;}
const char* battle_ui_name(BattleUi ui){return ui==BattleUi::HD?"hd":ui==BattleUi::Original?"original":"native";}
bool failed(){return false;} bool owns_input(){return false;}
std::string key_display_name(int key){return SDL_GetScancodeName(SDL_Scancode(key));}
bool unified_flag=true; bool unified_weapon_upgrades(){return unified_flag;} void set_unified_weapon_upgrades(bool v){unified_flag=v;}
bool native_intermission_ui(){return intermission;} bool native_name_entry_ui(){return name_entry;} bool native_title_ui(){return title;}
void request_locale(const std::string& locale){if(auto c=localization::find(locale))localization::activate(c);}
void set_battle_ui(BattleUi v){battle_value=v;} void set_native_intermission_ui(bool v){intermission=v;}
void set_native_name_entry_ui(bool v){name_entry=v;} void set_native_title_ui(bool v){title=v;}
void set_settings_page(const std::string& v){page=v;} std::string settings_page(){return page;}
void set_ui_size(UiSize v){size_value=v;} UiSize ui_size(){return size_value;}
float ui_scale(UiSize s){return s==UiSize::Largest?1.5f:s==UiSize::Large?1.25f:1.f;}
const char* ui_size_name(UiSize s){return s==UiSize::Largest?"largest":s==UiSize::Large?"large":"standard";}
void set_wide_picture(bool v){wide=v;} bool wide_picture(){return wide;}
bool map_icons_hd=true; bool hd_map_unit_icons(){return map_icons_hd;} void set_hd_map_unit_icons(bool v){map_icons_hd=v;}
bool msaa_on=true; bool msaa(){return msaa_on;} bool msaa_at_start(){return true;} void set_msaa(bool v){msaa_on=v;}
bool fps_shown=false; bool show_fps(){return fps_shown;} void set_show_fps(bool v){fps_shown=v;}
bool launch_fullscreen=false; bool fullscreen_on_launch(){return launch_fullscreen;} void set_fullscreen_on_launch(bool v){launch_fullscreen=v;}
unsigned speed_level=1; unsigned game_speed_level(){return speed_level;} unsigned game_speed_top(){return 4;} void set_game_speed_level(unsigned v){speed_level=v;} bool game_speed_double(){return speed_level>1;}
RefreshRate rate_choice=RefreshRate::Original; RefreshRate refresh_rate(){return rate_choice;} void set_refresh_rate(RefreshRate v){rate_choice=v;}
const char* refresh_rate_name(RefreshRate r){return r==RefreshRate::Original?"original":r==RefreshRate::Sixty?"60":"display";}
RefreshRate refresh_rate_from(const std::string& n){return n=="original"?RefreshRate::Original:n=="60"?RefreshRate::Sixty:RefreshRate::Display;}
bool hints_always=false; bool dialogue_hints_always(){return hints_always;} void set_dialogue_hints_always(bool v){hints_always=v;}
bool mouse_on=true; bool mouse_controls(){return mouse_on;} void set_mouse_controls(bool v){mouse_on=v;}
unsigned touch_alpha=100; unsigned touch_opacity(){return touch_alpha;}
void set_touch_opacity(unsigned v){touch_alpha=std::clamp(v,0u,100u);}
touch_pad::Customs touch_placed{}; touch_pad::Customs touch_customs(){return touch_placed;} void set_touch_customs(const touch_pad::Customs& v){touch_placed=v;}
unsigned dialogue_size=13; unsigned dialogue_font_size(){return dialogue_size;}
void set_dialogue_font_size(unsigned v,bool){dialogue_size=std::clamp(v,10u,18u);}
// On, so the About page is audited with its longest row: the address and the run directory.
bool debug_on=true; bool debug_interface(){return debug_on;} void set_debug_interface(bool v){debug_on=v;} bool debug_interface_forced(){return false;}
DebugEndpoint debug_endpoint(){return debug_on?DebugEndpoint{"127.0.0.1:52817","/home/a-rather-long-user-name/.local/share/srw64-recomp/sessions/65d26a293f88c-c10a9e5f/run"}:DebugEndpoint{};}
void set_debug_endpoint(DebugEndpoint){}
std::filesystem::path data_folder(){return "/home/a-rather-long-user-name/.local/share/srw64-recomp";}
// No bezel, filter or cheat chosen.
std::string bezel(){return {};} void set_bezel(const std::string&){} std::string filter(){return {};} void set_filter(const std::string&){}
unsigned filter_scale(){return 1;} void set_filter_scale(unsigned){} unsigned cheats(){return 0;} void set_cheats(unsigned){}
std::vector<LookFolder> bezel_roots(){return {};} std::vector<LookFolder> filter_roots(){return {};}
// The RT64 renderer's features; the web link off.
RendererFeatures renderer_features(){return {};} unsigned picture_scale(){return 1;} unsigned picture_scale_at_start(){return 1;} void set_picture_scale(unsigned){}
bool web_link(){return false;} void set_web_link(bool){}
}
// No map movie, sprite frame or web page link in the audit.
namespace srw64::map_movie {
const Info& info(unsigned){static const Info none{};return none;}
void play(unsigned){} void pause(bool){} void step(int){} void set_loop(bool){} void stop(){}
Picture picture(){return {};} Picture preview(unsigned,unsigned){return {};} unsigned length(unsigned){return 0;} unsigned scenes(unsigned){return 0;}
std::optional<Image> frame_image(uint16_t,uint16_t,uint16_t,uint8_t){return std::nullopt;}
}
namespace srw64::sprites { std::string frame_file(uint16_t,uint16_t,uint16_t,uint8_t){return {};} }
namespace srw64::web_link {
bool listening(){return false;} std::string failure(){return {};} std::optional<Prompt> prompt(){return std::nullopt;} void answer(unsigned,bool){}
void run_view(const std::function<std::string(const nlohmann::json&)>&){}
}
namespace srw64::cheats { std::vector<Pilot> pilots(){return {};} void request_level(unsigned,unsigned){} }
namespace srw64::post_filter { Status status(){return {};} }
namespace srw64::app_menu {
void update(const Labels&,const std::vector<Menu>&,bool){} bool available(){return false;} bool activate_settings(){return false;}
bool activate(const std::string&){return false;} bool take_settings_request(){return false;} bool take_reload_request(){return false;}
std::string take_request(){return {};} bool reveal(const std::filesystem::path&){return false;} void shutdown(){}
bool take_about_request(){return false;} bool take_update_request(){return false;}
}
// The update check as a first launch sees it: never checked, the start-up question unanswered.
namespace srw64::update {
void init(std::string_view){} bool supported(){return true;} std::optional<bool> automatic(){return std::nullopt;}
void set_automatic(bool){} bool should_ask(){return false;} void check(bool){} void check_on_start(){}
Status status(std::string_view){return {};} bool open_url(const std::string&){return true;}
}
// Text updates (text_update.hpp): none checked, none installed; MOD switches do nothing.
namespace srw64::text_update { Status status(){return {};} void set_bypassed(bool){} std::string note(const Pack&,std::string_view){return {};} }
// MOD packages (mod_library.hpp): none installed, nothing in the folder, every action a no-op.
namespace srw64::mods {
std::vector<Package> installed(const Version&){return {};} std::vector<LooseResult> loose_results(){return {};}
InstallResult install(const fs::path&){return {};} bool set_enabled(const std::string&,bool){return true;} bool remove(const std::string&){return true;}
void set_game_version(const Version&){} fs::path directory(){return {};}
std::vector<std::string> archive_voices(const fs::path&){return {};}
std::shared_ptr<const Files> open_files(const fs::path&){return nullptr;} bool remove_failed(const std::string&){return true;}
}
// No language package brings faces of its own, and no game runs (mini_stage.hpp).
namespace srw64::text { std::vector<std::filesystem::path> locale_fonts(const std::string&){return {};} }
uint8_t* srw64_rdram=nullptr;
namespace srw64::portraits { std::string mod_picture(const std::string& original){return original;} }
// The OpenGL renderer (the Vita path) is never made here: the Metal probe surface draws.
namespace recompui {
struct RmlRenderInterface_GL::Impl {};
RmlRenderInterface_GL::RmlRenderInterface_GL(){} RmlRenderInterface_GL::~RmlRenderInterface_GL(){}
Rml::RenderInterface* RmlRenderInterface_GL::get_rml_interface(){return nullptr;} void RmlRenderInterface_GL::begin(int,int){} uint64_t RmlRenderInterface_GL::finish(){return 0;} void RmlRenderInterface_GL::draw(){}
void RmlRenderInterface_GL::release_gl(){} void RmlRenderInterface_GL::queue_image_from_bytes_file(const std::string&,const std::vector<char>&){}
void RmlRenderInterface_GL::queue_image_from_bytes_rgba32(const std::string&,const std::vector<char>&,uint32_t,uint32_t){}
}
namespace srw64::dialogue {
void request_reload(bool){}
void request_reload(){}
ReadingControls reading_controls(){return {};}
fs::path text_overrides_dir(){return "/Users/player/Library/Application Support/SRW64Recomp/dialogue";}
json text_summary(){return {{"locales",json::object()},{"problems",0}};}
}
// Title 3 (the title screen) when a fixture opens the battle viewer, whose 戦闘開始 needs it.
namespace srw64::intro { int title_major(){return fixture::states.contains("battle_viewer")?3:0;} bool title_waiting(){return false;} }
// The Library's units and pilots (library.hpp): the fixture's, else none.
namespace srw64::library {
const json& contents() {   // callers keep references across calls: rebuilt only for a new fixture
    static json value;static unsigned built=~0u;
    if(built!=fixture::generation) {
        built=fixture::generation;value=fixture::get("library");
        for(const char* key:{"units","pilots"})if(!value.contains(key))value[key]=json::array();
        for(const char* key:{"labels","weapon_labels","upgrade_types"})if(!value.contains(key))value[key]=json::object();
    }
    return value;
}
}
// The battle viewer with its scene keys (battle_viewer.cpp scenes_table) and the fixture's songs.
namespace srw64::battle_viewer {
json request(const json&){return json::object();}
json songs(){return fixture::get("battle_viewer").value("songs",json::array());}
json scenes() {
    return {"plains","wasteland","rocks","village","mountains","forest","sea","city","sky","ruins","base",
            "bridge","harbor","snow","desert","cave","moon","space","fortress","other","otherworld","earth"};
}
int default_song(unsigned,unsigned){return fixture::get("battle_viewer").value("default_song",-1);}
int pilot_song(unsigned){return -1;}
void set_page_open(bool){} void hold_title(bool){} void listen_song(int){} int listened(){return -1;}
bool take_returned(){return false;} bool busy(){return false;}
}
namespace srw64::sprites { std::string viewer_scene_image(const std::string&){return {};} }
namespace srw64::campaign_switch { bool available(){return false;} void enter(const campaign_library::Entry&){} void leave(){} }
namespace srw64::battle_page { bool original_screen(){return false;} nlohmann::json map_art(){return nlohmann::json::array();} uint64_t map_art_revision(){return 0;} std::string state_key(){return fixture::get("battle_page").dump();} }
namespace srw64::quick_load { bool usable(){return false;} Saved saved(){return {};} void request(){} bool usable_title(){return false;} void request_title(){} }
namespace srw64::stage_info { json snapshot(){return json::object();} uint64_t want(bool){return 0;} json meta(int){return json::object();} }
uint32_t srw64_pad_state(){return 0;}
uint32_t srw64_keyboard_state(){return 0;}
void srw64_request_screenshot(){}
bool srw64_take_screenshot_request(){return false;}
void srw64_arm_screenshot(){}
bool srw64_screenshot_armed(){return false;}
std::string srw64_pad_name(){return "Steam Deck Controller";}
json srw64_window_status(){return json::object();}
json srw64_graphics_info(){return json::object();}
namespace srw64::autosave { std::optional<Offer> offer(){return std::nullopt;} void answer(bool){} }
namespace srw64::bug_report { Result write(const std::filesystem::path&,const std::filesystem::path&,json){return {};} std::string summary(const json&){return {};} }
uint64_t srw64_current_vi(){return 1000;}

// ---- overflow scan ---------------------------------------------------------------
namespace {
constexpr float slack=1.2f;   // dp: less is sub-pixel rounding
bool inline_box(Rml::Element* e){const auto d=e->GetDisplay();return d==Rml::Style::Display::Inline || d==Rml::Style::Display::InlineBlock;}
bool shown(Rml::Element* e){for(;e;e=e->GetParentNode())if(!e->IsVisible())return false;return true;}
std::string path_of(Rml::Element* e) {
    std::string path;
    for(int depth=0;e && depth<4;e=e->GetParentNode(),++depth) {
        std::string part=e->GetTagName();
        if(!e->GetId().empty())part+="#"+e->GetId();else if(!e->GetClassNames().empty())part+="."+e->GetClassNames();
        path=part+(path.empty()?"":" > "+path);
    }
    return path;
}
float right_edge(Rml::Element* e,Rml::BoxArea area){return e->GetAbsoluteOffset(area).x+e->GetBox().GetSize(area).x;}
// One line of text as drawn: its span, and the nearest ancestor that clips it (a panel).
struct Drawn {float x0,x1,y0,y1;Rml::Element* clip;Rml::Element* block;Rml::Element* layer;std::string text,path;};
// The nearest positioned box with a background (a box opened over the page): it hides what is
// under it, so its lines cannot collide with the page's.
Rml::Element* layer_of(Rml::Element* e) {
    for(;e;e=e->GetParentNode()) {
        const auto& v=e->GetComputedValues();
        if((v.position()==Rml::Style::Position::Absolute || v.position()==Rml::Style::Position::Fixed) && v.background_color().alpha>0)return e;
    }
    return nullptr;
}
Rml::Element* clipper(Rml::Element* e) {
    // Either axis: a list that scrolls (overflow-y: auto) clips its rows on both, as in CSS.
    for(e=e->GetParentNode();e;e=e->GetParentNode()) {
        const auto& v=e->GetComputedValues();
        if(v.overflow_x()!=Rml::Style::Overflow::Visible || v.overflow_y()!=Rml::Style::Overflow::Visible)return e;
    }
    return nullptr;
}
// RmlUi breaks lines only at white space, so a run between spaces wider than its block
// runs out of it; text that does not wrap must fit from where it starts. A bordered box
// must stay inside its parent's frame.
void scan(Rml::Element* e,json& out,float ratio,std::vector<Drawn>& drawn) {
    if(!shown(e))return;
    const float limit=slack*ratio;   // the scan measures pixels
    if(auto* t=dynamic_cast<Rml::ElementText*>(e)) {
        const auto text=t->GetText();
        if(text.find_first_not_of(" \t\n")==std::string::npos)return;
        Rml::Element* owner=t->GetParentNode();Rml::Element* block=owner;
        while(block && inline_box(block) && block->GetParentNode())block=block->GetParentNode();
        const auto space=owner->GetComputedValues().white_space();
        const bool nowrap=space==Rml::Style::WhiteSpace::Nowrap || space==Rml::Style::WhiteSpace::Pre;
        // nowrap (unlike pre) lays a run of spaces out as one: measure the text as drawn.
        std::string laid=text;
        if(space==Rml::Style::WhiteSpace::Nowrap)laid.erase(std::unique(laid.begin(),laid.end(),[](char a,char b){return a==' ' && b==' ';}),laid.end());
        const float x0=t->GetAbsoluteOffset(Rml::BoxArea::Border).x,width=float(Rml::ElementUtilities::GetStringWidth(t,laid));
        if(nowrap) {
            if(const float over=x0+width-right_edge(block,Rml::BoxArea::Padding);over>limit)
                out.push_back({{"kind","text-past-box"},{"text",text},{"over_dp",over/ratio},{"path",path_of(owner)}});
            // An inline-block or flex item of its own: the text past its edge.
            if(owner!=block && owner->GetDisplay()!=Rml::Style::Display::Inline)
                if(const float over=x0+width-right_edge(owner,Rml::BoxArea::Padding);over>limit)
                    out.push_back({{"kind","text-past-item"},{"text",text},{"over_dp",over/ratio},{"path",path_of(owner)}});
            // The block's own box gives the line's height and place (a text node's offset is its baseline).
            Rml::Element* box=owner;while(box->GetDisplay()==Rml::Style::Display::Inline && box->GetParentNode())box=box->GetParentNode();
            const float y0=box->GetAbsoluteOffset(Rml::BoxArea::Border).y,line=box->GetBox().GetSize(Rml::BoxArea::Border).y;
            bool transformed=false;   // a squeezed line (transform: scale) is narrower than measured
            for(auto* up=owner;up;up=up->GetParentNode())transformed|=up->GetTransformState()!=nullptr;
            // bh-num: the original's number pool, one glyph per 8-pixel cell as the original lays it.
            if(!transformed && !owner->IsClassSet("bh-num"))drawn.push_back({x0,x0+width,y0,y0+line,clipper(t),block,layer_of(owner),text,path_of(owner)});
        } else {
            float widest=0;std::string run;
            for(size_t at=0;at<text.size();) {
                size_t end=text.find(' ',at);if(end==std::string::npos)end=text.size();
                const auto piece=text.substr(at,end-at);
                if(const float w=float(Rml::ElementUtilities::GetStringWidth(t,piece));w>widest){widest=w;run=piece;}
                at=end+1;
            }
            if(const float over=widest-block->GetBox().GetSize(Rml::BoxArea::Padding).x;over>limit)
                out.push_back({{"kind","run-wider-than-block"},{"text",text},{"run",run},{"over_dp",over/ratio},{"path",path_of(owner)}});
        }
        return;
    }
    if(auto* parent=e->GetParentNode();parent && parent->GetParentNode()) {
        const auto& box=e->GetBox();bool bordered=false;
        for(auto edge:{Rml::BoxEdge::Top,Rml::BoxEdge::Right,Rml::BoxEdge::Bottom,Rml::BoxEdge::Left})bordered|=box.GetEdge(Rml::BoxArea::Border,edge)>0;
        if(bordered) {
            const float past=std::max(right_edge(e,Rml::BoxArea::Border)-right_edge(parent,Rml::BoxArea::Border),
                                      parent->GetAbsoluteOffset(Rml::BoxArea::Border).x-e->GetAbsoluteOffset(Rml::BoxArea::Border).x);
            if(past>limit)out.push_back({{"kind","box-past-parent"},{"over_dp",past/ratio},{"path",path_of(e)}});
        }
    }
    for(int i=0;i<e->GetNumChildren();++i)scan(e->GetChild(i),out,ratio,drawn);
}
// Lines cut off by the panel that holds them, and lines of one panel running into each other
// (absolutely placed cells size to their text, so neither overflows its own box).
void collide(const std::vector<Drawn>& drawn,json& out,float ratio) {
    const float limit=slack*ratio;
    for(size_t i=0;i<drawn.size();++i) {
        const auto& a=drawn[i];
        if(a.clip)if(const float over=a.x1-right_edge(a.clip,Rml::BoxArea::Padding);over>limit)
            out.push_back({{"kind","text-clipped"},{"text",a.text},{"over_dp",over/ratio},{"path",a.path}});
        // A line mostly below the panel that clips it is lost (scrolling lists excepted).
        if(a.clip && a.clip->GetComputedValues().overflow_y()==Rml::Style::Overflow::Hidden) {
            const float bottom=a.clip->GetAbsoluteOffset(Rml::BoxArea::Padding).y+a.clip->GetBox().GetSize(Rml::BoxArea::Padding).y;
            if(const float below=a.y1-bottom;below>.5f*(a.y1-a.y0))
                out.push_back({{"kind","text-cut-below"},{"text",a.text},{"over_dp",below/ratio},{"path",a.path}});
        }
        for(size_t j=i+1;j<drawn.size();++j) {
            const auto& b=drawn[j];
            if(a.clip!=b.clip || a.block==b.block || a.layer!=b.layer)continue;   // pieces of one block flow, they cannot collide
            const float rows=std::min(a.y1,b.y1)-std::max(a.y0,b.y0),cols=std::min(a.x1,b.x1)-std::max(a.x0,b.x0);
            // Glyph edges of neighbouring cells touch by a dp or two; more is a collision.
            if(rows>.5f*std::min(a.y1-a.y0,b.y1-b.y0) && cols>3*ratio)
                out.push_back({{"kind","text-overlap"},{"text",a.text+" | "+b.text},{"over_dp",cols/ratio},{"path",a.path}});
        }
    }
}
json load(const fs::path& p){std::ifstream in(p);if(!in)throw std::runtime_error("Cannot open "+p.string());return json::parse(in);}
}

int main(int argc,char** argv){try{
    if(argc!=6){std::cerr<<"srw64-ui-audit LOCALE_DIR FIXTURES.json OUTPUT_DIR WIDTH HEIGHT\n";return 2;}
    const fs::path locales=argv[1],output=fs::absolute(argv[3]);const auto fixtures=load(argv[2]);
    const int width=std::stoi(argv[4]),height=std::stoi(argv[5]);
    fs::create_directories(output);
    // SRW64_AUDIT_HD lays the pages out as the HD images mode draws them (pictures embedded
    // in the host, such as the pilot page's two-actions W).
    if(std::getenv("SRW64_AUDIT_HD"))srw64::presentation::image_mode.acknowledge(true);
    // The catalogs as the host registers them; the pages only read their UI labels.
    json data={{"schema","srw64.native-dialogue-data.v2"},{"config",{{"locale","zh-Hans"},{"font","-"}}},{"entries",json::object()},
        {"source_entries",json::object()},{"ui",json::object()},{"locale_catalogs",json::object()},{"locale_options",json::array()}};
    for(const auto* locale:{"ja","zh-Hans","zh-Hant","zh-Hant-HK","en","ko"}) {
        const auto doc=load(locales/(std::string(locale)+".json"));
        json config={{"locale",locale},{"font","-"}},ui=doc.at("ui");
        if(doc.contains("region"))config["region"]=doc.at("region");
        // Korean stands on English (docs/design/korean.md), Hong Kong on Taiwan: its labels over those.
        if(doc.contains("fallback")) {
            const auto fallback=doc.at("fallback").get<std::string>();
            config["fallback"]=fallback;
            ui=data["locale_catalogs"].at(fallback).at("ui");ui.update(doc.at("ui"));
        }
        data["locale_catalogs"][locale]={{"config",config},{"ui",ui}};
        data["locale_options"].push_back({{"locale",locale},{"label",doc.value("display_name",locale)}});
    }
    srw64::localization::initialize(data);
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS))throw std::runtime_error(SDL_GetError());
    srw64::ui::ProbeSurface surface(width,height,true);SDL_SetWindowTitle(surface.window,"SRW64 UI layout audit");
    using namespace plume;
    auto device=surface.interface->createDevice();auto queue=device->createCommandQueue(RenderCommandListType::DIRECT);
    auto fence=device->createCommandFence();auto acquire=device->createCommandSemaphore();
    auto swapchain=queue->createSwapChain(RenderSwapChainDesc(surface.handle,RenderFormat::B8G8R8A8_UNORM,2));
    if(!swapchain || !swapchain->resize())throw std::runtime_error("Cannot create swapchain");
    auto commands=queue->createCommandList();
    std::vector<std::unique_ptr<RenderFramebuffer>> frames;std::vector<std::unique_ptr<RenderCommandSemaphore>> release;
    auto rebuild=[&]{frames.clear();release.clear();for(unsigned i=0;i<swapchain->getTextureCount();++i){
        const auto* texture=swapchain->getTexture(i);RenderFramebufferDesc desc{};desc.colorAttachments=&texture;desc.colorAttachmentsCount=1;
        frames.push_back(device->createFramebuffer(desc));release.push_back(device->createCommandSemaphore());}};
    rebuild();
    srw64::ui::window_init(surface.window,output);srw64::ui::render_init(surface.interface.get(),device.get());
    const auto frame=[&](const fs::path& shot) {
        SDL_Event e;while(SDL_PollEvent(&e)){}
        srw64::ui::update();
        if(swapchain->needsResize()){frames.clear();swapchain->resize();rebuild();}
        unsigned index=0;if(!swapchain->acquireTexture(acquire.get(),&index))throw std::runtime_error("Cannot acquire a swapchain image");
        const auto w=swapchain->getWidth(),h=swapchain->getHeight();
        commands->begin();auto* texture=swapchain->getTexture(index);
        commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(texture,RenderTextureLayout::COLOR_WRITE));commands->setFramebuffer(frames[index].get());
        commands->setViewports(RenderViewport(0,0,float(w),float(h)));commands->setScissors(RenderRect(0,0,w,h));commands->clearColor(0,RenderColor(.18,.22,.16,1));
        srw64::ui::draw(commands.get(),frames[index].get(),false);
        std::function<void()> finish;if(!shot.empty())finish=surface.capture(device.get(),commands.get(),texture,w,h,shot);
        commands->barriers(RenderBarrierStage::NONE,RenderTextureBarrier(texture,RenderTextureLayout::PRESENT));commands->end();
        const auto* list=commands.get();auto* wait=acquire.get();auto* signal=release[index].get();
        queue->executeCommandLists(&list,1,&wait,1,&signal,1,fence.get());swapchain->present(index,&signal,1);queue->waitForCommandFence(fence.get());
        srw64::ui::presented();if(finish)finish();
    };
    json report=json::array();
    for(const auto& f:fixtures) {
        const auto name=f.at("name").get<std::string>();
        try {
            fixture::states.clear();
            const json pages=f.value("pages",json::object());
            for(const auto& [page,state]:pages.items())fixture::states[page]=state;
            ++fixture::generation;
            srw64::settings::request_locale(f.value("locale","zh-Hans"));
            srw64::settings::battle_value=srw64::settings::battle_ui_from(f.value("battle_ui","native"));
            const auto size=f.value("ui_size","largest");
            srw64::settings::size_value=size=="standard"?srw64::settings::UiSize::Standard:size=="large"?srw64::settings::UiSize::Large:srw64::settings::UiSize::Largest;
            srw64::settings::wide=f.value("aspect","auto")!="4:3";srw64::frame::wide=srw64::settings::wide;
            srw64::settings_window::close();frame({});
            if(f.contains("settings")){srw64::settings::page=f.at("settings");srw64::settings_window::open();}
            for(int i=0;i<4;++i)frame({});
            // Controls clicked by id as a player would (the battle viewer's entry, then a box).
            for(const auto& id:f.value("clicks",json::array())){srw64::ui::click({{"id",id}});frame({});frame({});}
            frame(output/(name+".png"));
            json issues=json::array(),shrunk=json::array();float ratio=1;
            if(auto* context=Rml::GetContext("game-ui")) {
                ratio=context->GetDensityIndependentPixelRatio();
                for(int i=0;i<context->GetNumDocuments();++i)if(context->GetDocument(i)->IsVisible()) {
                    std::vector<Drawn> drawn;scan(context->GetDocument(i),issues,ratio,drawn);collide(drawn,issues,ratio);
                    // Lines fit_lines set smaller (data-fit-from is the face they started with): how far each went.
                    Rml::ElementList lines;context->GetDocument(i)->QuerySelectorAll(lines,".fit");
                    for(auto* line:lines)if(line->HasAttribute("data-fit-from") && shown(line)) {
                        const float from=line->GetAttribute<float>("data-fit-from",0),to=line->GetComputedValues().font_size();
                        if(from>0 && to<from-.01f)shrunk.push_back({{"text",line->GetInnerRML()},{"from_dp",from/ratio},{"to_dp",to/ratio},{"scale",to/from},{"path",path_of(line)}});
                    }
                }
            }
            report.push_back({{"name",name},{"issues",issues},{"shrunk",shrunk}});
            std::cout<<name<<": "<<issues.size()<<" issue(s)\n";
        } catch(const std::exception& e) {
            report.push_back({{"name",name},{"error",e.what()}});std::cout<<name<<": ERROR "<<e.what()<<"\n";
            fixture::states.clear();++fixture::generation;try{frame({});}catch(...){}
        }
    }
    std::ofstream(output/"audit.json")<<report.dump(2)<<'\n';
    srw64::ui::render_shutdown();srw64::ui::shutdown();
    return 0;
}catch(const std::exception& e){std::cerr<<"UI audit failed: "<<e.what()<<'\n';return 1;}}
