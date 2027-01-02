#include "frontend.hpp"
#ifdef __ANDROID__
#include <jni.h>
#endif
#include "app_menu.hpp"
#include "ui_fonts.hpp"
#include "slant_decorator.hpp"
#include "name_page.hpp"
#include "text_input.hpp"
#ifndef SRW64_GL_ONLY
#include "ui_renderer.h"
#endif
#ifdef SRW64_GL_RENDERER
#include "ui_renderer_gl.hpp"
#endif
#include "double_move_w.hpp"
#include "RmlUi_Platform_SDL.h"
#include "native_dialogue.hpp"
#include "native_portrait.hpp"
#include "link_page.hpp"
#include "graphics.hpp"
#include "hd_pack.hpp"
#include "battle_page.hpp"
#include "intermission_page.hpp"
#include "upgrade_page.hpp"
#include "parts_page.hpp"
#include "ability_page.hpp"
#include "swap_page.hpp"
#include "save_page.hpp"
#include "save_store.hpp"
#include "library.hpp"
#include "map_movie.hpp"
#include "stage_info.hpp"
#include "quick_load.hpp"
#include "game_pause.hpp"
#include "autosave.hpp"
#include "title_row.hpp"
#include "text_wrap.hpp"
#include "battle_viewer.hpp"
#include "web_link.hpp"
#include "native_sprite.hpp"
#include "title_page.hpp"
#include "mini_stage.hpp"
#include "campaign_library.hpp"
#include "campaign_switch.hpp"
#include "mod_library.hpp"
#include "settings_window.hpp"
#include "presentation_settings.hpp"
#include "game_frame.hpp"
#include "frame_rate.hpp"
#include "steam_deck.hpp"
#include "rule_fixes.hpp"
#include "cheats.hpp"
#include "bezel.hpp"
#include "post_filter.hpp"
#include "notices.hpp"
#include "update_check.hpp"
#include "launcher_env.hpp"
#include "text_update.hpp"
#include "bug_report.hpp"
#include "debug_ui.hpp"
#include "debug_protocol.hpp"
#include "modal_input.hpp"
#include "presentation/image_mode.hpp"
#include "input_mode.hpp"
#include "touch_pad.hpp"
#include "touch_scene.hpp"
#include "presentation/rgba_file.hpp"
#include "text/button_prompts.hpp"
#include "text/game_fonts.hpp"
#include "stb/stb_image.h"
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>

#ifdef __SWITCH__
extern "C" void srw64_switch_background_thread();   // host/switch/switch_platform.cpp
#endif
namespace srw64::ui {
namespace {
using json=nlohmann::json;
std::mutex mutex;
std::condition_variable completed;
bool in_flight{}, ready{}, initialized{}, present_lost{};
SDL_Window* window{};
std::filesystem::path output;
#ifndef SRW64_GL_ONLY
std::unique_ptr<recompui::RmlRenderInterface_RT64> renderer;
#endif
#ifdef SRW64_GL_RENDERER
// The PS Vita's GL path (SRW64_RENDERER=gl, graphics.cpp): in place of the Plume adapter.
std::unique_ptr<recompui::RmlRenderInterface_GL> gl_renderer;
#endif
// A named image for RmlUi, to whichever renderer draws.
void queue_file(const std::string& name,const std::vector<char>& bytes) {
#ifdef SRW64_GL_RENDERER
    if(gl_renderer){gl_renderer->queue_image_from_bytes_file(name,bytes);return;}
#endif
#ifndef SRW64_GL_ONLY
    renderer->queue_image_from_bytes_file(name,bytes);
#else
    (void)name;(void)bytes;
#endif
}
void queue_rgba(const std::string& name,const std::vector<char>& bytes,uint32_t width,uint32_t height) {
#ifdef SRW64_GL_RENDERER
    if(gl_renderer){gl_renderer->queue_image_from_bytes_rgba32(name,bytes,width,height);return;}
#endif
#ifndef SRW64_GL_ONLY
    renderer->queue_image_from_bytes_rgba32(name,bytes,width,height);
#else
    (void)name;(void)bytes;(void)width;(void)height;
#endif
}
Rml::RenderInterface* rml_renderer() {
#ifdef SRW64_GL_RENDERER
    if(gl_renderer)return gl_renderer->get_rml_interface();
#endif
#ifndef SRW64_GL_ONLY
    return renderer->get_rml_interface();
#else
    return nullptr;
#endif
}
// All access, including Render(), holds mutex. SDL callbacks are deferred to the
// window thread, including text deactivation during render-device teardown.
// An RmlUi assert that still fires (inline in its headers, built here without NDEBUG) is a
// log line: RmlUi's default on Windows is a modal box, then a break with no debugger.
struct SystemInterface : SystemInterface_SDL {
    bool LogMessage(Rml::Log::Type type,const Rml::String& message) override {
        if(type!=Rml::Log::LT_ASSERT)return SystemInterface_SDL::LogMessage(type,message);
        std::fprintf(stderr,"%s\n",message.c_str());return true;
    }
} system;
TextInput input;
Rml::Context* context{};
std::unique_ptr<NamePage> name_page;
std::unique_ptr<SlantInstancer> slant_instancer;
// Two passes over the pages (docs/native/bezels-and-filters.md): those that belong to the
// game picture are drawn before a RetroArch filter, the rest after it. Every page starts
// with a <layer-mark>, chrome='1' for the rest; its render tells the proxy below whose
// geometry follows, and the proxy drops the other pass's. RmlUi paints an element's own
// background before its children, so a page's body background belongs to whatever the page
// before it ended on: every page therefore ends with a mark back to the game pass, painted
// last (layer-mark.layer-end). Without it a 4:3 bezel (chrome, always first) put the name
// and Link Battler pages' backgrounds in the chrome pass, over the whole filtered picture.
int layer_pass=-1,layer_now=0;
class LayerMark:public Rml::Element {
public:
    using Rml::Element::Element;
protected:
    void OnRender() override {layer_now=GetAttribute<int>("chrome",0);}
};
Rml::ElementInstancerGeneric<LayerMark> layer_mark_instancer;
class LayeredRender:public Rml::RenderInterface {
    Rml::RenderInterface* real;
    bool muted() const {return layer_pass>=0 && layer_now!=layer_pass;}
public:
    explicit LayeredRender(Rml::RenderInterface* to):real(to){}
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> v,Rml::Span<const int> i) override {return real->CompileGeometry(v,i);}
    void RenderGeometry(Rml::CompiledGeometryHandle g,Rml::Vector2f t,Rml::TextureHandle x) override {if(!muted())real->RenderGeometry(g,t,x);}
    void ReleaseGeometry(Rml::CompiledGeometryHandle g) override {real->ReleaseGeometry(g);}
    Rml::TextureHandle LoadTexture(Rml::Vector2i& d,const Rml::String& s) override {return real->LoadTexture(d,s);}
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> s,Rml::Vector2i d) override {return real->GenerateTexture(s,d);}
    void ReleaseTexture(Rml::TextureHandle x) override {real->ReleaseTexture(x);}
    void EnableScissorRegion(bool e) override {real->EnableScissorRegion(e);}
    void SetScissorRegion(Rml::Rectanglei r) override {real->SetScissorRegion(r);}
    void EnableClipMask(bool e) override {real->EnableClipMask(e);}
    void RenderToClipMask(Rml::ClipMaskOperation o,Rml::CompiledGeometryHandle g,Rml::Vector2f t) override {real->RenderToClipMask(o,g,t);}
    void SetTransform(const Rml::Matrix4f* m) override {real->SetTransform(m);}
    Rml::LayerHandle PushLayer() override {return real->PushLayer();}
    void CompositeLayers(Rml::LayerHandle s,Rml::LayerHandle d,Rml::BlendMode b,Rml::Span<const Rml::CompiledFilterHandle> f) override {real->CompositeLayers(s,d,b,f);}
    void PopLayer() override {real->PopLayer();}
    Rml::TextureHandle SaveLayerAsTexture() override {return real->SaveLayerAsTexture();}
    Rml::CompiledFilterHandle SaveLayerAsMaskImage() override {return real->SaveLayerAsMaskImage();}
    Rml::CompiledFilterHandle CompileFilter(const Rml::String& n,const Rml::Dictionary& p) override {return real->CompileFilter(n,p);}
    void ReleaseFilter(Rml::CompiledFilterHandle f) override {real->ReleaseFilter(f);}
    Rml::CompiledShaderHandle CompileShader(const Rml::String& n,const Rml::Dictionary& p) override {return real->CompileShader(n,p);}
    void RenderShader(Rml::CompiledShaderHandle h,Rml::CompiledGeometryHandle g,Rml::Vector2f t,Rml::TextureHandle x) override {if(!muted())real->RenderShader(h,g,t,x);}
    void ReleaseShader(Rml::CompiledShaderHandle h) override {real->ReleaseShader(h);}
};
std::unique_ptr<LayeredRender> layered;
std::map<std::string,std::array<int,5>> art_bounds;  // opaque bounds and file width of unit art, by path
std::vector<Rml::byte> font, chinese_font, traditional_font, japanese_font, english_font, symbol_font, prompt_font;
std::map<std::string,std::string> images;
std::atomic_bool settings_open{}, physical_held{};
// The settings window opened from the title's MOD entry is the MOD manager: its own pages
// (campaigns, art, dialogue, music) instead of the settings'; closing it ends that.
std::atomic_bool mod_open{};
// Its entries (the title's corner button, the settings row, and the MOD music settings
// beside it) show; SRW64_MOD_ENTRY=0 hides them. The first page lists the installed
// packages; a package file dropped on the window installs whether or not the entries show.
bool mod_entry_shown(){static const bool on=!(std::getenv("SRW64_MOD_ENTRY") && std::string(std::getenv("SRW64_MOD_ENTRY"))=="0");return on;}
constexpr const char* mod_pages[]={"installed","campaigns","art","dialogue","audio"};
unsigned mod_page{};
// The installed packages (mod_library.hpp), read again whenever the revision moves: an
// install (on its own thread), a switch or a removal.
std::atomic<unsigned> mod_revision{1};
unsigned mod_list_revision{};
std::vector<srw64::mods::Package> mod_list;
std::atomic_bool mod_installing{};
std::string mod_remove_pending;      // the package whose removal waits for a second press
// The Library opened from the title's corner beside MOD (library.hpp), in the same frame:
// units or characters in a list, the chosen one's details beside it. The list keeps its
// place per tab; the details follow the choice without rebuilding the window.
std::atomic_bool library_open{};
// The question, once, whether to check for updates on start-up (update_check.hpp), in the
// settings window's frame on the title; asked: put this run.
bool update_ask_open{},update_asked{};
// The offer to go back to a game the system closed in the background (autosave.hpp), asked once.
bool resume_ask_open{},resume_asked{};
// The question before a quick load of the suspend save (quick_load.hpp): the touch key and the stage info page ask it.
bool quick_load_ask_open{};
// The question before a return to the title screen (quick_load.hpp): the same entries ask it.
bool title_return_ask_open{};
bool quit_ask_open{};
// Esc on the game picture (ask_quit, the window thread's event loop): ask on the next update.
std::atomic_bool quit_asked{};
// The question came from the game picture: cancelling it goes back to the game, not to the settings.
bool quit_from_game{};
// A page of the site's unit MOD maker asking to link to the game (web_link.hpp): the
// question, its request and where the page is.
bool web_link_ask_open{};
unsigned web_link_ask_id{};
std::string web_link_ask_origin;
// The intermission menu's own last row, 返回标题画面 (not one of the original's items):
// selected below the original's cursor, confirmed as the title question.
unsigned library_tab{};
std::array<unsigned,3> library_index{};   // units, characters, map movies
bool movie_active{};           // a map movie plays on the Library's animations page (map_movie.hpp)
uint64_t movie_serial{};       // the last of its pictures shown
int movie_images=-1;           // the animations page's own Original (0) / HD (1); -1 follows the image mode
bool library_tab_focus{};
// The stage info page (stage_info.hpp), in the same frame: which column the controller
// scrolls.
std::atomic_bool stage_open{};
unsigned stage_column{};
// The paragraphs of the open page (stage info, MOD manager) that wrap_paragraphs() breaks
// into lines after layout: RmlUi breaks only at spaces (text_wrap.hpp).
std::vector<std::string> wrap_texts;
// The last input was a controller: hints use the "_pad" labels (Steam Deck).
bool pad_mode{};
// The mouse is in use: hover highlights show only then, not under a pointer left resting
// on a page while the keys or a controller move the cursor.
bool pointer_mode{};
ModalInputRelease settings_release;
link_page::Request link_request;
std::array<bool,3> ticked{};
unsigned link_focus{};
bool link_waiting{};
Rml::ElementDocument *settings_doc{}, *link_doc{}, *notice_doc{};
std::string settings_stamp, link_stamp, notice_stamp;
json battle_request;
uint64_t battle_request_serial{};   // the encounter the battle page shows
std::string battle_focus;           // the page's control the cursor was last on
Rml::ElementDocument* battle_doc{},*original_doc{};
std::string battle_stamp,original_stamp;
// The pre-battle spirit list shows one pilot at a time: which of the crew that have commands,
// and the row the cursor was on, kept when the pilot changes.
int battle_spirit_crew=0,battle_spirit_row=-1;
json intermission_request,upgrade_request,parts_request,ability_request,swap_request,save_request,title_request;
// The revision of each page's state last copied into its request (page_snapshot.hpp).
uint64_t intermission_seen=~0ull,upgrade_seen=~0ull,parts_seen=~0ull,ability_seen=~0ull,swap_seen=~0ull,save_seen=~0ull;
Rml::ElementDocument* title_doc{};
std::string title_stamp;
// "intermission" or "upgrade" while the player types a new 資金 figure into that page.
std::string funds_editing;
Rml::ElementDocument* upgrade_doc{},* parts_doc{},* ability_doc{},* swap_doc{},* save_doc{};
std::string upgrade_stamp,parts_stamp,ability_stamp,swap_stamp,save_stamp;
Rml::ElementDocument* intermission_doc{};
std::string intermission_stamp;
Rml::ElementDocument* mini_doc{};
std::string mini_stamp;
// The title screen's settings entry, for players with no menu bar (Steam Deck).
Rml::ElementDocument* home_doc{};
Rml::ElementDocument* home_chrome_doc{};   // the version and the settings entry, over a filter
std::string home_stamp;
// Every page's rebuild stamp, cleared when the hints change device.
std::array<std::string*,14> all_stamps() {
    return {&settings_stamp,&link_stamp,&notice_stamp,&battle_stamp,&original_stamp,&title_stamp,&upgrade_stamp,
            &parts_stamp,&ability_stamp,&swap_stamp,&save_stamp,&intermission_stamp,&mini_stamp,&home_stamp};
}
std::string preedit;
std::mutex notice_mutex;
std::deque<json> notices_pending, notices_kept;
struct Banner {std::string text;double until;};
std::deque<Banner> banners;
int pixels_w{},pixels_h{};
float pixel_ratio=1;
// The window and the game picture's width (game_frame.hpp), which place the pages drawn
// in the original's 320x240 coordinates.
std::string frame_stamp(){return std::to_string(pixels_w)+"x"+std::to_string(pixels_h)+"/"+std::to_string(frame::width(pixels_w,pixels_h));}
// Our pages' room, in screen pixels: the game picture while it is 4:3 (a bezel frames it,
// user 2026-10-06), else the whole window. The pages lay out in it and the dp follows it.
struct Area {float x,y,w,h;};
Area page_area() {
    if(settings::wide_picture())return {0,0,float(pixels_w),float(pixels_h)};
    const float u=frame::scale(float(pixels_w),float(pixels_h)),w=frame::width(float(pixels_w),float(pixels_h))*u,h=frame::kHeight*u;
    return {(pixels_w-w)/2,(pixels_h-h)/2,w,h};
}
// The View menu's window sizes (app_menu.hpp): n times the original's 240 lines, as wide
// as the picture is for the window's present shape, in points.
SDL_Point scaled_size(int w,int h,int n){return {int(std::lround(frame::width(float(w),float(h))*n)),int(frame::kHeight)*n};}
// The display's room for the window, below its title bar.
SDL_Rect window_room(int& top){
    SDL_Rect room{};SDL_GetDisplayUsableBounds(std::max(0,SDL_GetWindowDisplayIndex(window)),&room);
    top=0;SDL_GetWindowBordersSize(window,&top,nullptr,nullptr,nullptr);
    return room;
}
// What View shows (menu_bar): full screen checked; the scale whose size the window has
// checked (0 for none); scales up to `largest` fit the screen, none while full screen.
struct WindowState {
    bool fullscreen=false;
    int scale=0,largest=0;
};
WindowState window_menu_state(){
    WindowState state;
    if(!window)return state;
    state.fullscreen=SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN;
    int w,h,top;SDL_GetWindowSize(window,&w,&h);const SDL_Rect room=window_room(top);
    for(int n=1;n<=app_menu::kScales;++n){
        const SDL_Point size=scaled_size(w,h,n);
        if(std::abs(size.x-w)<=1 && size.y==h)state.scale=n;
        if(size.x<=room.w && size.y+top<=room.h)state.largest=n;
    }
    return state;
}
// Keeps the window's centre where it was, inside the display's room.
void scale_window(int n){
    if(SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN)return;
    if(SDL_GetWindowFlags(window)&SDL_WINDOW_MAXIMIZED)SDL_RestoreWindow(window);
    int w,h,x,y,top;SDL_GetWindowSize(window,&w,&h);SDL_GetWindowPosition(window,&x,&y);
    const SDL_Point size=scaled_size(w,h,n);const SDL_Rect room=window_room(top);
    x=std::clamp(x+(w-size.x)/2,room.x,std::max(room.x,room.x+room.w-size.x));
    y=std::clamp(y+(h-size.y)/2,room.y+top,std::max(room.y+top,room.y+room.h-size.y));
    SDL_SetWindowSize(window,size.x,size.y);SDL_SetWindowPosition(window,x,y);
}
void toggle_fullscreen(){SDL_SetWindowFullscreen(window,(SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN)?0:SDL_WINDOW_FULLSCREEN_DESKTOP);}
// The settings page's window rows follow the window (a Deck shows none).
std::string window_stamp(){
    if(on_steam_deck())return {};
    const auto state=window_menu_state();
    return "w"+std::to_string(state.fullscreen)+std::to_string(state.scale)+std::to_string(state.largest);
}
float ui_density=1;  // screen pixels per dp, as set on the RmlUi context
// The previous frame's pages are in flight until its present reports back (presented):
// the renderer's buffers are reused by the next draw, so the render thread waits for them.
std::unique_lock<std::mutex> lock_ui() {
    std::unique_lock lock(mutex);completed.wait(lock,[]{return !in_flight;});return lock;
}
// The window thread's lock (update, event). A present that never reports back — Android took
// the surface away and the driver held the present thread (a Seeker, 0.5.0, on the save page)
// — kept the window thread waiting too: the game ran on behind a frozen screen. After a
// second the window goes on without it and does not wait again until a present reports;
// in_flight stays, so the render thread still waits for the real present.
std::unique_lock<std::mutex> lock_ui_window() {
    std::unique_lock lock(mutex);
    if(present_lost)return lock;
    if(!completed.wait_for(lock,std::chrono::seconds(1),[]{return !in_flight;})) {
        std::fprintf(stderr,"SRW64_UI_PRESENT_LOST the last pages' present did not report back in 1 s\n");
        present_lost=true;
    }
    return lock;
}
// Where the UI's time goes, for perf_line(): the window thread's update and the render
// thread's draw, each its wait for the UI lock and its work under it, with the longest.
struct UiTimes{double update_wait=0,update_work=0,update_max=0,draw_wait=0,draw_work=0,draw_max=0;unsigned updates=0,draws=0;};
std::mutex ui_times_mutex;UiTimes ui_times;
using UiClock=std::chrono::steady_clock;
double ui_ms(UiClock::time_point a,UiClock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}
std::string escape(const std::string& text){return Rml::StringUtilities::EncodeRml(text);}
// A paragraph wrap_paragraphs() breaks into lines once the page is laid out.
std::string wrap_paragraph(const std::string& text,const std::string& cls={}) {
    wrap_texts.push_back(text);
    return "<p id='wrap:"+std::to_string(wrap_texts.size()-1)+"'"+(cls.empty()?std::string():" class='"+cls+"'")+">"+escape(text)+"</p>";
}
// Button tokens ("{A}", "{Esc}") become what the player bound to them, as icons of the
// controller in use or keys (text/button_prompts.hpp, the SRW64Prompts font).
text::PadFamily pad_family(){return text::PadFamily(input::pad_family.load());}
input::Bindings hint_bindings=input::live_bindings().get();  // refreshed with the hints (sync)
uint64_t hint_generation=0;  // counts those refreshes
text::PromptContext prompt_context(bool pad){return {pad,pad_family(),&hint_bindings,settings::key_display_name};}
// The native pages follow the player's bindings (input_bindings.hpp): a key bound to an N64
// button reads as that button's default key, which the page code knows (Z for A, Q for L,
// the arrows for the D-pad and the stick). Enter, Esc, Tab and the arrow keys keep their own
// meaning whatever else they are bound to, so no binding can lock the player out of a page.
// The animation button reads as C-down's key, which the pre-battle pages take. A key bound
// to something with no page meaning (the trigger functions) does nothing here, nor does an
// unbound letter: the letters are the page code's words (Z, X...), not the player's. Keys
// the debug interface presses (no window) are taken as page keys as they are. Returns the
// host button a key stands for (settings, language, Original / HD), for the caller; the
// controller bridge (pad_keys) already sends the default keys.
std::optional<input::Action> follow_bindings(SDL_Event& event) {
    if((event.type!=SDL_KEYDOWN && event.type!=SDL_KEYUP) || !event.key.windowID)return std::nullopt;
    const int key=int(event.key.keysym.scancode);
    using input::Action;
    namespace sc=input::scancode;
    if(key==sc::Return || key==sc::Escape || key==SDL_SCANCODE_TAB || key==sc::Up || key==sc::Down || key==sc::Left || key==sc::Right)return std::nullopt;
    const auto* action=input::action_of_key(hint_bindings,key);
    SDL_Keycode page=SDLK_UNKNOWN;
    if(!action) {
        if(key>=SDL_SCANCODE_A && key<=SDL_SCANCODE_Z){event.key.keysym.sym=SDLK_UNKNOWN;event.key.keysym.scancode=SDL_SCANCODE_UNKNOWN;}
        return std::nullopt;
    }
    switch(*action) {
    case Action::A:page=SDLK_z;break; case Action::B:page=SDLK_x;break; case Action::Z:page=SDLK_SPACE;break;
    case Action::Start:page=SDLK_RETURN;break; case Action::L:page=SDLK_q;break; case Action::R:page=SDLK_e;break;
    case Action::CUp:page=SDLK_i;break; case Action::CDown:page=SDLK_k;break; case Action::CLeft:page=SDLK_j;break; case Action::CRight:page=SDLK_l;break;
    case Action::DUp:case Action::StickUp:page=SDLK_UP;break; case Action::DDown:case Action::StickDown:page=SDLK_DOWN;break;
    case Action::DLeft:case Action::StickLeft:page=SDLK_LEFT;break; case Action::DRight:case Action::StickRight:page=SDLK_RIGHT;break;
    case Action::Animation:page=SDLK_k;break;
    case Action::Settings:case Action::Language:case Action::Images:return *action;
    default:break;
    }
    event.key.keysym.sym=page;
    event.key.keysym.scancode=page==SDLK_UNKNOWN?SDL_SCANCODE_UNKNOWN:SDL_GetScancodeFromKey(page);
    return std::nullopt;
}
std::string label_text(const std::string& key){
    const auto& catalog=localization::catalog();
    if(pad_mode){const auto pad=key+"_pad";if(auto value=catalog.ui(pad);value!=pad)return text::expand_prompts(value,prompt_context(true));}
    // A string with no controller variant still names the controller's buttons while it is in use.
    return text::expand_prompts(catalog.ui(key),prompt_context(pad_mode));
}
std::string label(const std::string& key){return escape(label_text(key));}
std::string wrap_label(const std::string& key,const std::string& cls={}){return wrap_paragraph(label_text(key),cls);}
// The upgrade pages: which gauge cells are the original cap and which the 上限突破 rule
// added; empty when the rule is off or the machine's own cap already is the cap.
std::string cap_legend(unsigned original,unsigned cap) {
    if(!original || cap<=original)return {};
    auto text=localization::catalog().ui("upgrade_cap_original");
    if(const auto at=text.find("{n}");at!=std::string::npos)text.replace(at,3,std::to_string(original));
    text=escape(text);
    if(const auto at=text.find("{extra}");at!=std::string::npos)text.replace(at,7,"<span class='im-gauge'><i>▶▷</i></span>");
    return text;
}
const char* css=R"(
scrollbarvertical { width: 12dp; } scrollbarhorizontal { height: 12dp; }
scrollbarvertical slidertrack, scrollbarhorizontal slidertrack { background-color: #122131; }
scrollbarvertical sliderbar, scrollbarhorizontal sliderbar { background-color: #506d81; min-height: 16dp; min-width: 12dp; }
body { display: block; width: 100%; height: 100%; margin: 0; font-family: srw64-ui; font-size: 17dp; color: #d6e2ef; }
layer-mark {display:block; width:0; height:0;}
layer-mark.layer-end {position:absolute; left:0; top:0; z-index:2000000000;}
div,h1,h2,p { display: block; } h1 {font-size: 28dp; margin: 0 0 12dp;} h2 {font-size: 20dp; margin: 18dp 0 10dp;}
p {color: #9eafc3; margin: 10dp 0;} .modal {background-color: #0b1421;} p.credit {font-size: 12dp; color: #7f8fa3; margin-top: 16dp;}
.page {width: 88%; max-width: 1080dp; margin: 24dp auto; height: 90%; overflow-y: auto;}
button {display: inline-block; background-color: #152436; color: #d6e2ef; border: 1dp #304859; border-radius: 6dp; padding: 10dp 14dp; margin: 4dp; cursor: pointer; tab-index: auto;}
button:hover,button:focus {border-color: #9be4f7;} button.on {background-color: #23506a; border-color: #9be4f7;}
.pad button:focus {border-color: #ffd75e; background-color: #2c4a63;}
button:disabled {opacity: 0.45;} .row {display: flex;}
.card {width: 28%;} img {width: 86dp; height: 86dp; margin: 8dp;}
.lk-page {position: absolute; left: 0; top: 0; right: 0; bottom: 0; padding: 20dp 4% 16dp; display: flex; flex-direction: column;}
.lk-head {display: flex; align-items: baseline;} .lk-head h1 {margin: 0 20dp 0 0; font-size: 28dp;} .lk-hint {flex: 1 1 auto; margin: 0;}
.lk-body {display: flex; flex: 1 1 auto; margin-top: 14dp;}
.lk-list {width: 35%; display: flex; flex-direction: column; margin-right: 18dp;}
button.lk-item {display: flex; align-items: center; margin: 0 0 10dp; padding: 10dp 12dp; text-align: left; background-color: #132235; border: 2dp #243a50; border-radius: 0;}
button.lk-item img {width: 64dp; height: 64dp; margin: 0 12dp 0 0; background-color: #0b1421;}
button.lk-item.cur {background-color: #1d4560; border-color: #ffd75e;} button.lk-item.joined {opacity: 0.55;}
.lk-text {flex: 1 1 0; min-width: 0; margin-right: 8dp; overflow: hidden;} .lk-name {font-size: 18dp; color: #ffffff; white-space: nowrap;} .lk-sub {font-size: 14dp; color: #9eafc3; margin-top: 4dp; white-space: nowrap;}
.lk-box {flex: 0 0 auto; white-space: nowrap; min-width: 30dp; height: 30dp; line-height: 30dp; text-align: center; font-size: 18dp; color: transparent; border: 2dp #4a6680; padding: 0 2dp;}
button.lk-item.on .lk-box {background-color: #ffd75e; color: #0b1421; border-color: #ffd75e;}
.lk-tick {display: inline-block; width: 7dp; height: 13dp; margin-top: 5dp; border-right: 3dp #0b1421; border-bottom: 3dp #0b1421; transform: rotate(45deg);}
button.lk-item.fixed .lk-box {font-size: 13dp; padding: 0 6dp; color: #0b1421; background-color: #9eafc3; border-color: #9eafc3;}
.lk-list .lk-fill {flex: 1 1 auto;} .lk-keys {margin: 8dp 0 0; font-size: 14dp;}
.lk-panels {flex: 1 1 auto; display: flex;}
.lk-detail {display: none; flex: 1 1 auto; flex-direction: column; padding: 0 26dp 22dp; background-color: #132235; border: 2dp #243a50;}
.lk-detail.shown {display: flex;}
.lk-stripe {height: 6dp; margin: 0 -26dp 18dp;} .lk-kana {font-size: 14dp; letter-spacing: 3dp;} .lk-title {font-size: 30dp; color: #ffffff; margin-top: 4dp;}
.lk-units {flex: 1 1 auto; display: flex; align-items: center; justify-content: center; margin: 6dp 0 12dp;} .lk-units img {margin: 0 8dp;}
.lk-foot-row {display: flex; align-items: flex-end;} .lk-faces {display: flex; margin-right: 22dp;}
.lk-faces img {width: 76dp; height: 76dp; margin: 0 10dp 0 0; background-color: #0b1421; border: 2dp #304859;}
.lk-info div {font-size: 17dp; margin: 3dp 0; white-space: nowrap;} .lk-info span {display: inline-block; width: 56dp; color: #6f8399;}
.lk-foot {display: flex; justify-content: flex-end; margin-top: 14dp;}
button.lk-go {background-color: #ffd75e; color: #0b1421; border-color: #ffd75e;}
#fps {position: absolute; right: 6dp; top: 6dp; padding: 1dp 6dp; font-size: 12dp; color: #e6f6ff; background-color: #000000a8;}
#speed-toast {position: absolute; left: 6dp; top: 6dp; padding: 1dp 6dp; font-size: 12dp; color: #e6f6ff; background-color: #000000a8;}
#notices {width: 86%; margin: 8dp auto; text-align: center;} .banner {padding: 12dp; background-color: #122131ed; border: 1dp #9be4f7; margin-bottom: 6dp;}

.set-shade {position:absolute; left:0; top:0; width:100%; height:100%; display:flex; justify-content:center; align-items:center; background-color:#040712b8;}
.set-panel {display:flex; flex-direction:column; width:88%; max-width:1040dp; height:88%; max-height:820dp; box-sizing:border-box; padding:14dp 26dp 12dp; color:#e8eefc; background-color:#0c122cf2; border:1dp #3fd0ff; border-top:3dp #3fd0ff;}
.set-panel h1 {margin:0 0 8dp; font-size:24dp; letter-spacing:2dp;}
.set-tabs {display:flex; width:100%; gap:6dp; margin-bottom:10dp;}
.set-tabs button {flex:1 1 0; min-width:0; margin:0; padding:0 6dp; height:34dp; line-height:32dp; box-sizing:border-box; text-align:center; white-space:nowrap; overflow:hidden; font-size:15dp; font-weight:bold; color:#a4b0d2; background-color:#0c122ceb; border:1dp #3fd0ff; border-radius:0;}
.set-tabs button.on {color:#0b1230; background-color:#3fd0ff; border-color:#3fd0ff;}
.set-tabs button:focus {color:#ffd75e; border-color:#ffd75e;}
.set-tabs button.on:focus {color:#0b1230; background-color:#ffd75e; border-color:#ffd75e;}
.set-body {flex:1 1 0; min-height:0; overflow-y:auto; padding-right:8dp;}
.set-body h2 {margin:16dp 0 4dp; padding-bottom:4dp; font-size:15dp; color:#3fd0ff; border-bottom:1dp #3fd0ff59;}
.set-body p {margin:3dp 0 0; font-size:12dp; line-height:1.35; color:#a4b0d2;}
.set-name {font-size:17dp; font-weight:bold; color:#e8eefc;}
.set-row {padding:10dp 12dp; border-bottom:1dp #3fd0ff1f;}
.set-path {margin:2dp 0 0; font-size:13dp; color:#7f8fa3;}
.set-message {margin:10dp 12dp; color:#9fe0ff;}
.set-note {font-size:13dp; color:#7f8fa3;}
.set-body p.set-warn {color:#ffd75e;}
.set-line {display:flex; align-items:center; gap:18dp;} .set-line .set-name {flex:1 1 0; min-width:0;}
.set-seg {display:flex; flex-shrink:0; border:2dp #3fd0ff; background-color:#0c122ceb;}
.set-seg button {margin:0; padding:7dp 16dp; border:0; border-radius:0; font-size:14dp; font-weight:bold; white-space:nowrap; color:#e8eefc; background-color:transparent;}
#touch-opacity {width:220dp; height:36dp; margin:0 8dp;}
#touch-opacity slidertrack {height:6dp; margin-top:15dp; background-color:#506d81; border-radius:3dp;}
#touch-opacity sliderbar {width:28dp; height:36dp; background-color:#3fd0ff; border-radius:10dp;}
#touch-opacity sliderbar:hover, #touch-opacity sliderbar:active {background-color:#ffd75e;}
#touch-opacity sliderarrowdec, #touch-opacity sliderarrowinc {display:none;}
#touch-opacity-value {width:48dp; margin-right:8dp; line-height:36dp; text-align:right;}
/* The touch layout screen (touch_edit_sync): sized in em from millimetres, as the controls are. */
.tl-bar {position:absolute; box-sizing:border-box; padding:.55em .7em; text-align:center; color:#e8eefc; background-color:#0b1230f0; border:.12em #3fd0ff; pointer-events:auto;}
.tl-bar p {margin:0 0 .5em; height:1.3em; line-height:1.3em; font-size:.9em; white-space:nowrap; color:#c5cde6;}
.tl-bar .tl-ask {height:2.4em; line-height:2.4em; font-size:1.15em; font-weight:bold; color:#ffffff;}
.tl-main {display:flex;} .tl-tools {display:flex; align-items:center; margin-top:.55em; height:2.8em;}
.tl-main button {flex:1 1 0; min-width:0; box-sizing:border-box; margin:0 .25em; padding:0; height:3.1em; line-height:3.1em; font-size:1.2em; font-weight:bold; text-align:center; white-space:nowrap; color:#0b1230; background-color:#ffffff; border:0; border-radius:.3em;}
.tl-main button:hover,.tl-main button:focus {background-color:#ffffff;} .tl-main button:active {background-color:#ffd75e;}
.tl-tools button {flex-shrink:0; box-sizing:border-box; margin:0 0 0 .4em; padding:0 .6em; height:2.8em; line-height:2.6em; font-size:1em; white-space:nowrap; color:#e8eefc; background-color:#152436; border:.1em #3fd0ff80; border-radius:.25em;}
.tl-tools button.on {color:#0b1230; background-color:#3fd0ff;}
.tl-tools button.tl-unfold {flex:1 1 0; margin:0; padding:0; text-align:center;}
.tl-name {flex-shrink:0; width:8em; line-height:2.8em; font-weight:bold; white-space:nowrap; overflow:hidden; text-align:left; color:#ffd75e;}
#touch-edit-size {flex:1 1 0; min-width:0; height:2.8em; margin:0 .3em;}
#touch-edit-size slidertrack {height:.4em; margin-top:1.2em; background-color:#506d81; border-radius:.2em;}
#touch-edit-size sliderbar {width:1.9em; height:2.8em; background-color:#3fd0ff; border-radius:.6em;}
#touch-edit-size sliderbar:hover, #touch-edit-size sliderbar:active {background-color:#ffd75e;}
#touch-edit-size sliderarrowdec, #touch-edit-size sliderarrowinc {display:none;}
#touch-edit-size-value {flex-shrink:0; width:3em; line-height:2.8em; text-align:right;}
.set-seg button.on {color:#0b1230; background-color:#3fd0ff;}
.set-seg button:focus {color:#0b1230; background-color:#ffd75e;}
.set-actions {display:flex; flex-wrap:wrap; gap:8dp; margin-top:8dp;}
.set-actions button {margin:0; padding:7dp 14dp; font-size:14dp; color:#e8eefc; background-color:#0c122ceb; border:2dp #3fd0ff; border-radius:0;}
.set-actions button:focus {color:#ffd75e; border-color:#ffd75e;}
button.set-toggle,button.set-toggle.on {display:flex; align-items:center; gap:14dp; width:100%; box-sizing:border-box; margin:0; padding:9dp 12dp; text-align:left; color:#e8eefc; background-color:transparent; border:0; border-bottom:1dp #3fd0ff1f; border-radius:0;}
.set-toggle .set-name {flex:1 1 0; min-width:0; font-size:15dp; font-weight:normal;}
.set-toggle .switch {display:block; flex-shrink:0; width:38dp; height:20dp; box-sizing:border-box; padding:2dp; border-radius:10dp; background-color:#2a3550;}
.set-toggle .switch span {display:block; width:16dp; height:16dp; border-radius:8dp; background-color:#a4b0d2;}
.set-toggle.on .switch {background-color:#3fd0ff;} .set-toggle.on .switch span {margin-left:18dp; background-color:#0b1230;}
button.set-toggle:focus {background-color:#ffd75e24;} button.set-toggle:focus .set-name {color:#ffd75e;}
.set-key {display:flex; align-items:center; gap:16dp; padding:6dp 12dp; font-size:14dp; border-bottom:1dp #3fd0ff14;}
.set-key span {flex:1 1 0; min-width:0; color:#d6ddf2;} .set-key b {flex:0 0 46%; text-align:right; font-weight:normal; color:#ffd75e;}
.ctl-found {margin:4dp 0 0; font-size:13dp; color:#a4b0d2;}
.ctl-head {display:flex; padding:6dp 12dp 2dp; font-size:12dp; color:#a4b0d2;}
.ctl-head .n,.ctl-row .n {flex:1 1 0; min-width:0;}
.ctl-head .k,.ctl-row .k {flex:0 0 150dp; text-align:center;}
button.ctl-row {display:flex; align-items:center; width:100%; box-sizing:border-box; margin:0; padding:7dp 12dp; text-align:left; font-size:14dp; color:#e8eefc; background-color:transparent; border:0; border-bottom:1dp #3fd0ff1f; border-radius:0;}
button.ctl-row .k {color:#ffd75e; font-size:16dp;}
button.ctl-row:focus,button.ctl-row:hover {background-color:#3fd0ff26;}
.ctl-capture {position:absolute; left:0; top:0; width:100%; height:100%; display:flex; justify-content:center; align-items:center; background-color:#040712a8;}
.ctl-capture-box {width:540dp; padding:18dp 22dp; text-align:center; background-color:#0c122cf8; border:2dp #ffd75e;}
.ctl-capture-title {font-size:18dp; font-weight:bold; color:#ffd75e;}
.ctl-capture-box p {margin:8dp 0 12dp; font-size:13dp; color:#a4b0d2;}
.set-about {padding:0 12dp;} .set-about div {margin-top:6dp; font-size:15dp; color:#d6ddf2;}
.set-about h2.app {font-size:22dp; letter-spacing:1dp; color:#ffd75e; border-bottom-width:0;}
.set-panel.set-ask {width:auto; min-width:460dp; max-width:640dp; height:auto; max-height:88%;}
.set-ask .set-body {flex:0 0 auto;} .set-ask .set-seg {display:inline-flex; margin-top:12dp;}
.set-row > .set-seg {display:inline-flex; margin-top:8dp;}
.set-error {margin-top:8dp; font-size:13dp; color:#ff8d8d;}
.set-foot {display:flex; align-items:center; gap:12dp; margin-top:8dp; padding-top:8dp; border-top:1dp #3fd0ff40;}
.set-hint {flex:1 1 0; min-width:0; font-size:12dp; color:#a4b0d2;}
.set-foot button {margin:0; padding:6dp 18dp; font-size:14dp; font-weight:bold; color:#0b1230; background-color:#3fd0ff; border:2dp #3fd0ff; border-radius:0;}
.set-foot button:focus {background-color:#ffd75e; border-color:#ffd75e;}
.set-foot button.foot-quit {color:#a4b0d2; background-color:transparent; border-color:#3fd0ff40;}
.set-foot button.foot-quit:focus {color:#0b1230; background-color:#ffd75e; border-color:#ffd75e;}
body.pointer .set-tabs button:focus {color:#a4b0d2; border-color:#3fd0ff;}
body.pointer .set-tabs button:hover {color:#e8eefc;}
body.pointer .set-tabs button.on {color:#0b1230; background-color:#3fd0ff; border-color:#3fd0ff;}
body.pointer .set-seg button:focus {color:#e8eefc; background-color:transparent;}
body.pointer .set-seg button:hover {background-color:#3fd0ff40;}
body.pointer .set-seg button.on {color:#0b1230; background-color:#3fd0ff;}
body.pointer .set-actions button:focus {color:#e8eefc; border-color:#3fd0ff;}
body.pointer .set-actions button:hover {background-color:#3fd0ff29;}
body.pointer button.set-toggle:focus {background-color:transparent;} body.pointer button.set-toggle:focus .set-name {color:#e8eefc;}
body.pointer button.set-toggle:hover {background-color:#3fd0ff1a;}
body.pointer .set-foot button:focus {background-color:#3fd0ff; border-color:#3fd0ff;}
body.pointer .set-foot button:hover {background-color:#8fe4ff;}
body.pointer .set-foot button.foot-quit:focus {color:#a4b0d2; background-color:transparent; border-color:#3fd0ff40;}
body.pointer .set-foot button.foot-quit:hover {color:#0b1230; background-color:#8fe4ff;}
/* The title's own pages (the Library, the battle viewer) hide the title under them. */
.set-shade.solid {background-color:#040712;}
.set-panel.lib-panel {width:96%; height:94%; max-width:1180dp; max-height:760dp; padding:10dp 18dp 8dp; background-color:#0c122c;}
.lib-top {display:flex; align-items:center; gap:18dp; margin-bottom:8dp;}
.lib-top h1 {margin:0; font-size:20dp; letter-spacing:1dp; white-space:nowrap;}
.lib-top .set-tabs {flex:1 1 0; margin:0;}
.lib-top .set-tabs button {height:30dp; line-height:28dp; font-size:14dp;}
.lib-panel .set-foot {margin-top:6dp; padding-top:6dp;}
.lib-panel .set-foot button {padding:4dp 16dp;}
.lib-main {flex:1 1 0; min-height:0; display:flex; gap:16dp;}
.lib-list {width:210dp; flex-shrink:0; overflow-y:auto; padding-right:6dp; border-right:1dp #3fd0ff40;}
button.lib-item {display:flex; align-items:center; gap:8dp; width:100%; box-sizing:border-box; margin:0; padding:5dp 8dp; text-align:left; white-space:nowrap; overflow:hidden; font-size:14dp;
    color:#c8d4ee; background-color:transparent; border-width:0 0 0 3dp; border-color:transparent; border-radius:0;}
button.lib-item .n {flex:1 1 0; min-width:0; overflow:hidden;}
button.lib-item .m {flex-shrink:0; font-size:11dp; color:#8f9bbd;}
button.lib-item .dot {width:6dp; height:6dp; flex-shrink:0; border-radius:3dp;}
button.lib-item .dot.enemy {background-color:#ff6b5a;}
button.lib-item.on {color:#ffffff; background-color:#23506a; border-color:#3fd0ff;}
button.lib-item:focus, .pad button.lib-item:focus {color:#ffd75e; border-color:#ffd75e;}
body.pointer button.lib-item:focus {color:#ffffff; border-color:#3fd0ff;} body.pointer button.lib-item:hover {background-color:#3fd0ff26;}
.lib-group {margin:10dp 0 2dp; padding:2dp 8dp; font-size:12dp; font-weight:bold; color:#3fd0ff; border-bottom:1dp #3fd0ff59; white-space:nowrap; overflow:hidden;}
.lib-group.first {margin-top:0;}
.lib-detail {flex:1 1 0; min-width:0; overflow-y:auto; padding-right:8dp;}
.lib-art {flex-shrink:0; display:flex; align-items:center; justify-content:center; background-color:#060a1c; border:1dp #3fd0ff59;}
.lib-art img {margin:0;}
.lib-name {font-size:26dp; font-weight:bold; color:#ffffff; white-space:nowrap; line-height:1.15;}
.lib-sub {font-size:13dp; color:#a4b0d2; white-space:nowrap;}
.lib-detail p.lib-note {font-size:12dp; color:#a4b0d2; margin:6dp 0 0;}
/* The stage info page (stage_panel): a header row, then hidden elements and enemies side by side.
   Its text is in em of the panel's 13dp, which stage_panel raises on a phone (stage_text_scale). */
.si-top {gap:12dp;}
.si-panel .set-hint {font-size:0.92em;}
.si-panel .set-foot button {font-size:1.08em;}
.si-top h1 {font-size:1.54em; overflow:hidden;}
.si-ep {flex-shrink:0; font-size:1em; font-weight:bold; color:#0b1230; background-color:#3fd0ff; padding:1dp 8dp; white-space:nowrap;}
.si-ja {flex-shrink:0; font-size:0.92em; color:#7f8fa3; white-space:nowrap;}
.si-lane {margin-left:auto; flex-shrink:0; font-size:0.92em; color:#a4b0d2; border:1dp #3fd0ff80; padding:1dp 8dp; white-space:nowrap;}
.si-cols {flex:1 1 0; min-height:0; display:flex; gap:14dp;}
.si-col {flex:1 1 0; min-width:0; overflow-y:auto; padding:0 8dp 0 4dp; border:1dp #00000000;}
.si-col.focus {border-color:#ffd75e55;}
body.pointer .si-col.focus {border-color:#00000000;}
.si-head {margin:2dp 0 2dp; padding:2dp 0 4dp; font-size:1.08em; font-weight:bold; color:#3fd0ff; border-bottom:1dp #3fd0ff59; white-space:nowrap;}
.si-head span {margin-left:8dp; font-size:0.79em; font-weight:normal; color:#7f8fa3;}
.si-secret, .si-enemy {padding:6dp 4dp 7dp; border-bottom:1dp #3fd0ff1f;}
.si-line {display:flex; align-items:center; gap:6dp; white-space:nowrap;}
.si-name {font-size:1.15em; font-weight:bold; color:#e8eefc; overflow:hidden;}
.si-chip {margin-left:auto; flex-shrink:0; font-size:0.85em; font-weight:bold; padding:0 6dp; color:#a4b0d2; border:1dp #a4b0d260;}
.si-chip.done {color:#6be3a0; border-color:#6be3a080;}
.si-chip.step, .si-chip.pending, .si-chip.count {color:#ffd75e; border-color:#ffd75e80;}
.si-chip.missed {color:#ff8a8a; border-color:#ff8a8a80;}
.si-chip.na {color:#7f8fa3; border-color:#7f8fa360;}
.si-chip.chosen {color:#9fe0ff; border-color:#3fd0ff80;}
p.si-wrap {margin:3dp 0 0; font-size:0.92em; line-height:1.45; color:#a4b0d2;}
p.si-note {color:#8f9bbd;}
.si-meter {display:flex; align-items:center; gap:6dp; margin-top:4dp; font-size:0.85em; color:#ffd75e; white-space:nowrap;}
.si-bar {width:90dp; height:4dp; background-color:#ffffff22;}
.si-bar div {height:4dp; background-color:#ffd75e;}
.si-part {font-size:1em; font-weight:bold; color:#e8eefc;}
.si-from {font-size:1em; color:#a4b0d2; overflow:hidden;}
.si-tag {flex-shrink:0; font-size:0.77em; padding:0 4dp;}
.si-tag.third {color:#d8b4ff; border:1dp #d8b4ff80;}
.si-tag.ever {margin-left:4dp; color:#6be3a0; border:1dp #6be3a050;}
.si-tag.retreat {color:#ffc56b; border:1dp #ffc56b80;}
.si-none {padding:8dp 2dp; font-size:1em; color:#7f8fa3;}
.si-empty {flex:1 1 0; padding:24dp 4dp; font-size:1.15em; color:#a4b0d2;}
.none {color:#5d6890;}
/* The battle viewer (docs/design/battle-viewer.md §9.4; the canvas design 2026-10-04, after the Z special disc): one page, 反 left, 攻 right; a choice opens a box over the other half */
.set-panel.vw-panel {position:relative; width:96%; height:94%; max-width:1180dp; max-height:760dp; padding:8dp 14dp 8dp; background-color:#070b1df5;}
.vw-top {position:relative; display:flex; align-items:center; gap:12dp; height:30dp; margin-bottom:6dp;}
.vw-title {height:26dp; line-height:26dp; padding:0 24dp 0 12dp; font-size:16dp; font-weight:bold; letter-spacing:2dp; color:#0b1230; decorator:slant(#ffd75e #ffd75e 0dp 0dp 0dp 12dp 0dp 0dp);}
.vw-sub {font-size:10dp; letter-spacing:3dp; color:#4f6aa0;}
.vw-roles {position:absolute; left:50%; top:0; width:150dp; margin-left:-75dp; height:30dp; display:flex; align-items:center; justify-content:center; gap:8dp;}
.vw-roles .r {width:34dp; height:26dp; line-height:26dp; text-align:center; font-size:19dp; font-weight:bold;}
.vw-roles .r.def {color:#3fd0ff; border:2dp #3fd0ff; height:22dp; line-height:22dp;} .vw-roles .r.att {color:#0b1230; background-color:#ffb547;}
button.vw-swap {width:52dp; height:26dp; margin:0; padding:0; line-height:22dp; text-align:center; font-size:11dp; color:#3fd0ff; background-color:#0c122c; border:2dp #3fd0ff; border-radius:13dp;}
button.vw-swap:focus {color:#0b1230; background-color:#ffd75e; border-color:#ffd75e;}
body.pointer button.vw-swap:focus {color:#3fd0ff; background-color:#0c122c; border-color:#3fd0ff;} body.pointer button.vw-swap:hover {background-color:#3fd0ff40;}
.vw-body {flex:1 1 0; min-height:0; display:flex; flex-direction:column; gap:6dp;}
.vw-cols {flex:1 1 0; min-height:0; display:flex; width:100%;}
.vw-col {flex:1 1 0; min-width:0; display:flex; flex-direction:column; gap:4dp;}
.vw-colgap {width:24dp; flex-shrink:0;}
.vw-card {position:relative; flex-shrink:0; overflow:hidden; background-color:#0d1430; border:1dp #2a3b66; border-top:3dp #ffb547;}
.vw-card.def {border-top-color:#3fd0ff;}
.vw-card .bg {position:absolute; left:0; top:0; right:0; bottom:0; overflow:hidden;}
.vw-card .bg img {margin-left:0;}
.vw-card .shade {position:absolute; left:0; top:0; right:0; bottom:0; background-color:#070b1d99;}
.vw-card .role {position:absolute; top:6dp; font-size:34dp; font-weight:bold; line-height:1;}
.vw-card.def .role {left:12dp; color:#3fd0ff;} .vw-card.att .role {right:12dp; color:#ffb547;}
.vw-card .badge {position:absolute; top:10dp; padding:0 6dp; font-size:10dp; line-height:16dp; font-weight:bold; color:#0b1230; background-color:#ffd75e;}
.vw-card.def .badge {right:12dp;} .vw-card.att .badge {left:12dp;}
.vw-card .art {position:absolute; left:0; right:0; top:4dp; display:flex; justify-content:center; align-items:center;}
.vw-card .art img, .vw-card .face img {margin:0;}
.vw-card.def .art img, .vw-card.def .face img {transform:scaleX(-1);}
.vw-card .face {position:absolute; bottom:28dp; border:1dp #3fd0ff; background-color:#0c122c; display:flex; align-items:center; justify-content:center; overflow:hidden;}
.vw-card.def .face {right:14dp;} .vw-card.att .face {left:14dp; border-color:#ffb547;}
.vw-card .foot {position:absolute; bottom:4dp; left:12dp; right:12dp; display:flex; align-items:center; gap:6dp; height:22dp;}
.vw-card.att .foot {justify-content:flex-end;}
.vw-card .hp {font-size:10dp; color:#8f9bbd;} .vw-card .hpv {font-size:14dp; font-weight:bold; color:#e8eefc;}
.vw-card .hpv.hurt {color:#ffd75e;} .vw-card .hpv.down {color:#ff6b5a;}
button.vw-cell {flex-shrink:0; display:flex; align-items:center; gap:8dp; box-sizing:border-box; width:100%; height:30dp; margin:0; padding:0 10dp; text-align:left; font-size:13dp; color:#e8eefc; background-color:#0d1430; border:1dp #2a3b66; border-radius:0;}
button.vw-cell .k {flex-shrink:0; width:52dp; font-size:10dp; color:#8f9bbd;}
button.vw-cell .v {flex:1 1 0; min-width:0; white-space:nowrap; overflow:hidden;}
button.vw-cell .m {flex-shrink:0; font-size:10dp; color:#8f9bbd; white-space:nowrap;}
button.vw-cell .t {flex-shrink:0; padding:0 4dp; font-size:10dp; font-weight:bold; color:#0b1230; background-color:#8fd7ff;}
button.vw-cell .t.melee {background-color:#ffb547;}
button.vw-cell .thumb {flex-shrink:0; width:40dp; height:22dp; overflow:hidden; margin-left:-6dp;}
button.vw-cell .thumb img {margin:0;}
button.vw-cell .gates {flex-shrink:0; display:flex; gap:3dp;}
button.vw-cell .gates span {width:16dp; height:16dp; line-height:16dp; text-align:center; font-size:9dp; font-weight:bold; color:#4f5b80; border:1dp #2a3b66;}
button.vw-cell .gates span.lit {color:#8fe4ff; border-color:#3fd0ff;}
button.vw-cell.on {border-color:#ffd75e; background-color:#1d1a2e;}
/* The keys' and the controller's cursor: a tinted row with a bar on its left, read from across a room (the 1dp outline alone was not). */
button.vw-cell:focus, .pad button.vw-cell:focus {color:#ffd75e; border-color:#ffd75e; border-left-width:4dp; padding-left:7dp; background-color:#ffd75e2e;}
body.pointer button.vw-cell:focus {color:#e8eefc; border-color:#2a3b66; border-left-width:1dp; padding-left:10dp; background-color:#0d1430;} body.pointer button.vw-cell.on:focus {border-color:#ffd75e; background-color:#1d1a2e;} body.pointer button.vw-cell:hover {border-color:#3fd0ff;}
button.vw-bgm {flex-shrink:0; display:flex; align-items:center; justify-content:center; gap:10dp; height:30dp; margin:0; padding:0 12dp; color:#e8eefc; background-color:#11112a; border:1dp #ffb54766; border-radius:0;}
button.vw-bgm .k {font-size:10dp; color:#ffb547;}
button.vw-bgm .t {font-size:13dp; letter-spacing:1dp; white-space:nowrap;}
button.vw-bgm.on, button.vw-bgm:focus {border-color:#ffd75e;}
button.vw-bgm:focus {background-color:#ffd75e2e;}
body.pointer button.vw-bgm:focus {border-color:#ffb54766; background-color:#11112a;} body.pointer button.vw-bgm.on:focus {border-color:#ffd75e;} body.pointer button.vw-bgm:hover {border-color:#3fd0ff;}
.vw-help {flex:1 1 0; min-width:0; font-size:12dp; color:#c8d4ee; white-space:nowrap;}
button.vw-start {margin:0; height:32dp; line-height:32dp; text-align:center; padding:0 34dp 0 38dp; font-size:16dp; font-weight:bold; letter-spacing:3dp; color:#0b1230; border:0; border-radius:0; background-color:transparent; decorator:slant(#ffd75e #ffd75e 0dp 0dp 12dp 0dp 0dp 12dp);}
button.vw-start:focus {decorator:slant(#ffffff #ffffff 0dp 0dp 12dp 0dp 0dp 12dp);}
body.pointer button.vw-start:focus {decorator:slant(#ffd75e #ffd75e 0dp 0dp 12dp 0dp 0dp 12dp);} body.pointer button.vw-start:hover {decorator:slant(#ffe48f #ffe48f 0dp 0dp 12dp 0dp 0dp 12dp);}
/* The slanted button is only its slant: none of the footers' or the controller's rectangle when focused. */
.set-panel.vw-panel button.vw-start, .set-panel.vw-panel button.vw-start:focus, .set-panel.vw-panel button.vw-start:hover, .pad .set-panel.vw-panel button.vw-start:focus,
body.pointer .set-panel.vw-panel button.vw-start:focus, body.pointer .set-panel.vw-panel button.vw-start:hover {background-color:transparent; border-width:0;}
/* Beside the yellow start button a focused close button goes white, as a focused start does, not yellow. */
.vw-panel .set-foot button:focus, .pad .vw-panel .set-foot button:focus {color:#0b1230; background-color:#ffffff; border-color:#ffffff;}
.vw-list {flex:1 1 0; min-height:0; width:auto; border-right:0;}
/* The box a choice opens, over the other side */
.vw-pop {position:absolute; top:44dp; bottom:50dp; display:flex; flex-direction:column; background-color:#090e26fa; border:2dp #3fd0ff;}
.vw-pop.left {left:14dp;} .vw-pop.right {right:14dp;}
.vw-pop-head {flex-shrink:0; display:flex; align-items:center; gap:8dp; height:34dp; padding:0 8dp; border-bottom:1dp #2a3b66;}
.vw-pop-head .role {height:22dp; line-height:22dp; padding:0 16dp 0 8dp; font-size:13dp; font-weight:bold; color:#0b1230; decorator:slant(#ffb547 #ffb547 0dp 0dp 0dp 10dp 0dp 0dp);}
.vw-pop-head .role.def {decorator:slant(#3fd0ff #3fd0ff 0dp 0dp 0dp 10dp 0dp 0dp);}
.vw-pop-head .ttl {font-size:14dp; font-weight:bold; white-space:nowrap;}
.vw-pop-head .gap {flex:1 1 0;}
.vw-pager-row {flex-shrink:0; display:flex; align-items:center; gap:10dp; box-sizing:border-box; width:100%; height:32dp; padding:0 8dp; border-bottom:1dp #2a3b66;}
.vw-pager-row .page {flex:1 1 0; min-width:0; text-align:center; font-size:15dp; font-weight:bold; color:#5be37d; white-space:nowrap;}
.vw-pager-row .no {font-size:12dp; color:#8fe4ff; white-space:nowrap;}
button.vw-pager {margin:0; width:28dp; height:26dp; padding:0; font-size:15dp; color:#3fd0ff; background-color:transparent; border:0; border-radius:0;}
button.vw-pager:focus {color:#0b1230; background-color:#ffd75e;}
body.pointer button.vw-pager:focus {color:#3fd0ff; background-color:transparent;} body.pointer button.vw-pager:hover {background-color:#3fd0ff26;}
.vw-cats {flex-shrink:0; display:flex; padding:6dp 8dp 2dp;}
.vw-cats button {margin:0; height:24dp; line-height:22dp; padding:0 12dp; font-size:12dp; color:#c8d4ee; background-color:#0c122c; border:1dp #3fd0ff; border-radius:0;}
.vw-cats button.on {background-color:#3fd0ff; color:#0b1230; font-weight:bold;}
.vw-cats button:focus {background-color:#ffd75e; color:#0b1230;}
body.pointer .vw-cats button:focus {background-color:#0c122c; color:#c8d4ee;} body.pointer .vw-cats button.on:focus {background-color:#3fd0ff; color:#0b1230;}
.vw-plist {flex:1 1 0; min-height:0; overflow-y:auto; padding:4dp 0;}
.vw-song-group {padding:6dp 10dp 1dp; font-size:10dp; font-weight:bold; letter-spacing:1dp; color:#3fd0ff; white-space:nowrap;}
button.vw-li {display:flex; align-items:center; gap:10dp; width:100%; box-sizing:border-box; height:34dp; margin:0; padding:0 10dp; text-align:left; font-size:13dp; color:#e8eefc; background-color:transparent; border:0; border-left:3dp transparent; border-radius:0;}
button.vw-li .ico {flex-shrink:0; width:34dp; height:30dp; display:flex; align-items:center; justify-content:center; overflow:hidden; background-color:#070b1d;}
button.vw-li .ico img {margin:0;}
button.vw-li .ph {font-size:14dp; font-weight:bold; color:#2a3b66;}
button.vw-li.scene {height:44dp;} button.vw-li.scene .ico {width:64dp; height:36dp;}
button.vw-li.song {height:26dp;} button.vw-li.auto {height:32dp;}
/* Name and subtitle (a pilot's skills) both give way, each in proportion to its width, then fit their share:
   a fixed subtitle and a badge left a long name less than its 60 % floor (Deck, the largest size). */
button.vw-li .n {flex:1 1 auto; min-width:0; white-space:nowrap; overflow:hidden;}
button.vw-li .s {flex:0 1 auto; min-width:0; font-size:10dp; color:#8f9bbd; white-space:nowrap; overflow:hidden;}
button.vw-li .t {flex-shrink:0; padding:0 4dp; font-size:10dp; font-weight:bold; color:#0b1230; background-color:#8fd7ff;}
button.vw-li .t.melee {background-color:#ffb547;}
button.vw-li .badge {flex-shrink:0; padding:0 5dp; font-size:9dp; line-height:15dp; font-weight:bold; color:#0b1230; background-color:#3fd0ff;}
button.vw-li.on {background-color:#2a1d3a; border-left-color:#ffd75e; color:#ffd75e; font-weight:bold;}
button.vw-li:focus {background-color:#3fd0ff33; border-left-color:#3fd0ff;} button.vw-li.on:focus {background-color:#3a2a4e; border-left-color:#ffd75e;}
body.pointer button.vw-li:focus {background-color:transparent; border-left-color:transparent;} body.pointer button.vw-li.on:focus {background-color:#2a1d3a; border-left-color:#ffd75e;} body.pointer button.vw-li:hover {background-color:#3fd0ff1a;}
.vw-pop-foot {flex-shrink:0; display:flex; align-items:center; gap:8dp; height:42dp; padding:0 8dp; border-top:1dp #2a3b66;}
.vw-pop-foot .set-hint {flex:1 1 0; min-width:0; white-space:nowrap;}
.vw-pop-foot button {margin:0; height:28dp; line-height:28dp; padding:0 14dp; font-size:13dp; color:#0b1230; background-color:#3fd0ff; border:0; border-radius:0;}
.vw-pop-foot button:focus {background-color:#ffffff;}
body.pointer .vw-pop-foot button:focus {background-color:#3fd0ff;} body.pointer .vw-pop-foot button:hover {background-color:#8fe4ff;}
.vw-pop-foot button.vw-start {height:28dp; line-height:28dp; padding:0 26dp 0 30dp; font-size:14dp; background-color:transparent;}
.vw-resbox {flex:1 1 0; min-height:0; display:flex; gap:8dp; box-sizing:border-box; width:100%; padding:8dp;}
.vw-resbox .col {flex:1 1 0; min-width:0; display:flex; flex-direction:column; border:1dp #2a3b66;}
.vw-resbox .col.dmg {flex:0 0 auto; width:44%;}
.vw-resbox .h {padding:4dp 8dp; font-size:11dp; font-weight:bold; color:#ffb547;}
.vw-resbox .gap {flex:1 1 0;}
button.vw-opt {display:flex; align-items:center; gap:6dp; width:100%; box-sizing:border-box; height:28dp; margin:0; padding:0 8dp; text-align:left; font-size:12dp; color:#e8eefc; background-color:transparent; border:0; border-left:3dp transparent; border-radius:0;}
button.vw-opt .g {flex:1 1 0;}
button.vw-opt .s {flex-shrink:0; font-size:9dp; font-weight:normal; color:#6c789c;}
button.vw-opt.on {background-color:#2a1d3a; border-left-color:#ffd75e; color:#ffd75e; font-weight:bold;}
button.vw-opt[disabled] {color:#4f5b80;}
button.vw-opt:focus {background-color:#3fd0ff26;} button.vw-opt.on:focus {background-color:#3a2a4e;}
body.pointer button.vw-opt:focus {background-color:transparent;} body.pointer button.vw-opt.on:focus {background-color:#2a1d3a;} body.pointer button.vw-opt:hover {background-color:#3fd0ff1a;}
.vw-resbox .seg {display:flex; gap:3dp; padding:0 6dp 4dp;}
.vw-resbox .seg button, .vw-resbox .steps button {flex:1 1 0; min-width:0; margin:0; height:24dp; line-height:24dp; padding:0; text-align:center; font-size:10dp;}
.vw-resbox .seg button.on {background-color:#3fd0ff; color:#0b1230; font-weight:bold;}
.vw-resbox .dmgv {text-align:center; font-size:20dp; font-weight:bold; color:#ffffff; padding:4dp 0;}
.vw-resbox .dmgv.down {color:#ff8d80;}
.vw-resbox .steps {display:flex; gap:3dp; padding:0 6dp 6dp;}
button.vw-listen {display:flex; align-items:center; gap:6dp; margin:0; height:26dp; white-space:nowrap; padding:0 12dp; font-size:12dp; font-weight:bold; color:#0b1230; background-color:#3fd0ff; border:0; border-radius:0;}
button.vw-listen.on {background-color:#ffd75e;}
button.vw-listen:focus {background-color:#ffffff;}
body.pointer button.vw-listen:focus {background-color:#3fd0ff;} body.pointer button.vw-listen.on:focus {background-color:#ffd75e;} body.pointer button.vw-listen:hover {background-color:#8fe4ff;}
/* Both pages: the art square and the side beside it */
.lx-hero {display:flex; gap:16dp;}
.lx-side {flex:1 1 0; min-width:0; display:flex; flex-direction:column; gap:6dp;}
.lx-name {display:flex; align-items:baseline; flex-wrap:wrap; gap:4dp 10dp;}
.lx-name .gold {margin-left:auto; padding:2dp 10dp; font-size:13dp; font-weight:bold; color:#0b1230; background-color:#ffd75e; white-space:nowrap;}
.lx-name .sub {font-size:14dp; color:#c8d4ee; white-space:nowrap;}
.lx-tags {display:flex; flex-wrap:wrap; align-items:center; gap:5dp 8dp;}
.lx-tags > span {padding:2dp 9dp; font-size:12dp; color:#c8d4ee; border:1dp #3fd0ff59; white-space:nowrap;}
.lx-tags > span.on {color:#e8eefc; background-color:#152436;}
.lx-name .tag {padding:1dp 8dp; font-size:12dp; border:1dp #3fd0ff59; white-space:nowrap;}
.lx-name .tag.ally {color:#9ff0c8; border-color:#5fd08a80;} .lx-name .tag.enemy {color:#ffb0a6; border-color:#ff6b5a80;} .lx-name .tag.role {color:#ffe9a8; border-color:#ffd75e80;}
.lx-love {display:flex; flex-wrap:wrap; align-items:center; gap:6dp 10dp; width:100%;}
.lx-love .k {font-size:12dp; color:#a4b0d2;}
.lx-love .who {display:flex; align-items:center; gap:6dp; padding:1dp 8dp 1dp 1dp; font-size:13dp; border:1dp #3fd0ff59;}
.lx-love .face {width:26dp; height:26dp; display:flex; align-items:center; justify-content:center; background-color:#060a1c; overflow:hidden;}
.lx-love .face img {margin:0;}
.lx-love .dir {font-size:10dp; padding:0 5dp; color:#ffc2dd; border:1dp #ffc2dd80;}
.lx-love .dir.both {color:#2a1426; background-color:#ffc2dd; border-color:#ffc2dd;}
.lx-stats {display:flex; flex-wrap:wrap; row-gap:5dp;}
.lx-stat {width:25%; box-sizing:border-box; padding-right:12dp;}
.lx-stats.three .lx-stat {width:33.3%;}
.lx-stat .k {display:block; font-size:12dp; color:#a4b0d2;}
.lx-stat .row {display:flex; align-items:baseline;}
.lx-stat .a {font-size:16dp; font-weight:bold;} .lx-stat .to {font-size:10dp; color:#5d6890; margin:0 3dp;} .lx-stat .b {font-size:14dp; font-weight:bold; color:#8fe4ff;}
.lx-stat.legend .k {font-size:9dp; line-height:1.2; white-space:normal; color:#8f9bbd;} .lx-stat.legend .a {font-size:12dp;} .lx-stat.legend .b {font-size:12dp;}
.lx-stat .bar {display:flex; height:5dp; margin-top:3dp; background-color:#1a2448;}
.lx-stat .bar .p1 {height:5dp; background-color:#e8eefc;} .lx-stat .bar .p2 {height:5dp; background-color:#3fd0ff;}
.lx-stats.unit .lx-stat .bar .p1 {background-color:#3fd0ff;}
.lx-left {flex-shrink:0; display:flex; flex-direction:column; gap:8dp;}
.lx-terrain {display:flex; align-items:center; gap:4dp;}
.lx-terrain .k {font-size:12dp; color:#a4b0d2; margin-right:4dp;}
.lx-terrain .t {width:32dp; height:32dp; display:flex; flex-direction:column; align-items:center; justify-content:center; background-color:#1a2448; border:1dp #3fd0ff59; font-size:9dp; color:#a4b0d2;}
.lx-terrain .t .r {font-size:14dp; font-weight:bold; color:#c8d4ee; line-height:1;}
.lx-terrain .t.a {background-color:#3fd0ff; border-color:#3fd0ff; color:#0b1230;} .lx-terrain .t.a .r {color:#0b1230;}
.lx-terrain .t.none {border-color:#2c3a66;} .lx-terrain .t.none .r {color:#5d6890;}
.lx-head {margin:12dp 0 5dp; padding-bottom:4dp; font-size:13dp; font-weight:bold; color:#3fd0ff; border-bottom:1dp #3fd0ff59;}
.lx-head span {margin-left:10dp; font-size:11dp; font-weight:normal; color:#8f9bbd;}
/* Map movies: the original's 4:3 picture on the left, the controls under it */
.mv-hero {display:flex; gap:14dp; pointer-events:auto;}   /* the details float in a document that takes no clicks */
.mv-left {flex-shrink:0; display:flex; flex-direction:column; gap:6dp;}
button.mv-stage {display:block; position:relative; overflow:hidden; clip:always; margin:0; padding:0; background-color:#000000; border:1dp #3fd0ff59; border-radius:0;}
button.mv-stage:focus, .pad button.mv-stage:focus {border-color:#ffd75e; background-color:#000000;}
button.mv-stage img, button.mv-stage div {position:absolute; margin:0;}
button.mv-stage div {background-color:#000000;}
button.mv-stage .mv-fail {position:absolute; left:0; top:45%; width:100%; text-align:center; font-size:12dp; color:#ffb0a6; background-color:transparent;}
.mv-ctl {display:flex; align-items:center; gap:5dp; font-size:12dp; color:#a4b0d2;}
.mv-ctl button {margin:0; padding:2dp 8dp; font-size:12dp; white-space:nowrap; color:#e8eefc; background-color:#0c122c; border:1dp #3fd0ff; border-radius:0;}
.mv-ctl button.on {color:#0b1230; background-color:#3fd0ff;}
.mv-ctl button:focus, .pad .mv-ctl button:focus {color:#ffd75e; border-color:#ffd75e;}
.mv-bar {flex:1 1 0; min-width:20dp; height:5dp; background-color:#1a2448;}
.mv-bar div {height:5dp; background-color:#3fd0ff;}
.mv-time {white-space:nowrap; font-size:11dp;}
.mv-side p {font-size:12dp; color:#c8d4ee; margin:0;}
/* Units: the weapon table */
.lib-wrow {display:flex; align-items:center; padding:4dp 0; font-size:13dp; border-bottom:1dp #3fd0ff1f;}
.lib-wrow.head {color:#a4b0d2; font-size:11dp; padding:0 0 5dp;}
.lib-wrow .n {flex:1 1 0; min-width:0; overflow:hidden; line-height:1.5;}
.lib-wrow .n .name {white-space:nowrap;}
.lib-wrow .c {width:40dp; flex-shrink:0; text-align:right; white-space:nowrap;}
.lib-wrow .c.big {width:48dp; font-size:15dp; font-weight:bold;}
.lib-wrow .c.wide {width:48dp;}
.lib-wrow .c.full {color:#8fe4ff;} .lib-wrow .c.ty {width:34dp;}
.lu-flag {display:inline-block; white-space:nowrap; margin-left:2dp; padding:0 5dp; font-size:10dp; font-weight:bold; color:#e8eefc; background-color:#2c3a66;}
.lu-flag.unlock {color:#0b1230; background-color:#ffd75e;}
.lu-note {white-space:nowrap; margin-left:4dp; font-size:11dp; color:#a4b0d2;}
.lu-type {display:inline-block; width:22dp; height:16dp; line-height:16dp; text-align:center; font-size:11dp; font-weight:bold; color:#0b1230;}
.lu-type.t1 {background-color:#3fd0ff;} .lu-type.t2 {background-color:#5fd08a;} .lu-type.t3 {background-color:#c49bff;} .lu-type.t4 {background-color:#ffb46b;}
.lu-legend {display:flex; flex-wrap:wrap; align-items:center; gap:4dp 14dp; margin-top:7dp; font-size:11dp; color:#a4b0d2;}
.lu-legend .item {display:flex; align-items:center; gap:5dp;}
/* Characters: spirit cards and skill tracks */
.lx-spirits {display:flex; gap:6dp;}
.lx-spirits .card {flex:1 1 0; min-width:0; padding:3dp 8dp; background-color:#152436; border:1dp #3fd0ff59;}
.lx-spirits .n {font-size:14dp; font-weight:bold; white-space:nowrap; overflow:hidden;}
.lx-spirits .row {display:flex; font-size:11dp;} .lx-spirits .lv {flex:1 1 0; color:#ffd75e;} .lx-spirits .cost {color:#8f9bbd;}
.lx-track {display:flex; align-items:center; gap:12dp; height:28dp;}
.lx-track .k {width:120dp; flex-shrink:0; font-size:12dp; font-weight:bold; white-space:nowrap; overflow:hidden;}
.lx-track .line {flex:1 1 0; position:relative; height:28dp; margin-right:10dp;}
.lx-track .rail {position:absolute; left:0; right:0; top:7dp; height:2dp; background-color:#2c3a66;}
.lx-track .mark {position:absolute; top:0; width:0; height:28dp;}
.lx-track .tick {position:absolute; left:-1dp; top:2dp; width:3dp; height:12dp; background-color:#ffd75e;}
.lx-track .lv {position:absolute; left:-14dp; top:15dp; width:28dp; text-align:center; font-size:10dp; color:#ffd75e;}

.bp-dim {position:absolute; left:0; top:0; width:100%; height:100%; background-color:#070a1655;}
.bp-tint {position:absolute; top:0; width:35%; height:100%;}
.bp-tint.left {left:0; decorator:horizontal-gradient(#78144659 #080c1e00);}
.bp-tint.right {right:0; decorator:horizontal-gradient(#080c1e00 #0a3c6e59);}
.battle-page {position:relative; display:flex; flex-direction:column; width:100%; max-width:1500dp; height:100%; margin:0 auto; box-sizing:border-box; padding:12dp 18dp 8dp; gap:7dp; color:#e8eefc; font-size:11dp;}
.bp-row {display:flex; width:100%; justify-content:space-between; align-items:stretch;}
.bp-mid {flex:1 1 0; min-height:0; align-items:center;}
.bp-side {width:31%; box-sizing:border-box;} .bp-center {width:35.5%; box-sizing:border-box;}
.battle-page.touch .bp-bottom .bp-side {width:37.5%;} .battle-page.touch .bp-bottom .bp-center {width:24%;}
.battle-page.touch .bp-pilot-head img {width:64dp; height:64dp;} .battle-page.touch .bp-stat {padding:3dp 5dp;}
.battle-page.touch .bp-segment div {white-space:nowrap;} .battle-page.touch .bp-segment button {margin:0; padding:5dp 7dp; font-size:12dp;}
.battle-page.touch .bp-banner {height:110dp;} .battle-page.touch .bp-detail {margin-top:3dp; padding:2dp 12dp;}
.bp-banner {height:124dp; overflow:hidden; padding:6dp 22dp 6dp 12dp; decorator:slant(#0c122ceb #ff6fa8 2dp 0dp 0dp 0dp 0dp 16dp);}
.bp-banner.right {padding:6dp 12dp 6dp 22dp; decorator:slant(#0c122ceb #3fd0ff 2dp 0dp 16dp 0dp 0dp 0dp);}
.bp-phase {display:flex; justify-content:center; align-items:flex-start; padding-top:2dp;}
.bp-phase div {width:104dp; height:26dp; line-height:26dp; text-align:center; font-size:12dp; font-weight:bold; color:#a4b0d2; decorator:slant(#0c122ceb #3fd0ff 1dp 0dp 0dp 10dp 0dp 0dp);}
.bp-phase div.enemy {decorator:slant(#0c122ceb #3fd0ff 1dp 0dp 10dp 0dp 0dp 0dp);}
.bp-phase div.enemy.on {color:#0b1230; decorator:slant(#ff6fa8 #ff6fa8 1dp 0dp 10dp 0dp 0dp 0dp);}
.bp-phase div.player.on {color:#0b1230; decorator:slant(#3fd0ff #3fd0ff 1dp 0dp 0dp 10dp 0dp 0dp);}
.bp-title {display:flex; align-items:center; gap:8dp; height:24dp;}
.bp-name {font-size:17dp; font-weight:bold; white-space:nowrap; overflow:hidden;}
.bp-tag {font-size:9dp; font-weight:bold; padding:1dp 5dp; white-space:nowrap; color:#ff6fa8; border:1dp #ff6fa8;}
.right .bp-tag {color:#3fd0ff; border-color:#3fd0ff;} .bp-tag.first {color:#0b1230; background-color:#ffd75e; border-color:#ffd75e;}
.bp-weapon {font-size:12dp; height:17dp; overflow:hidden; white-space:nowrap; color:#ff6fa8;} .right .bp-weapon {color:#3fd0ff;}
.battle-resource {display:flex; align-items:center; gap:7dp; margin:3dp 0; font-size:12dp;}
.battle-resource .resource-key {width:20dp; color:#ffd75e; font-weight:bold;}
.battle-resource .resource-value {width:84dp; text-align:right;}
.battle-track {height:6dp; background-color:#d03040; flex:1;}
.battle-track div {height:6dp; background-color:#34d05a;}
.weapon-cost {font-size:10dp; line-height:12dp; color:#a4b0d2; margin-top:3dp; height:24dp; overflow:hidden;}
.right .bp-title,.right .battle-resource,.right .bp-pilot-head,.right .bp-pilot-name,.right .bp-stat {flex-direction:row-reverse;}
.right .resource-value {text-align:left;} .right .resource-key {text-align:right;}
.right .battle-track {display:flex; justify-content:flex-end;}
.bp-banner.right,.bp-pilot.right {text-align:right;}
.battle-unit {display:flex; align-items:center; justify-content:center;}
.battle-unit img {margin:0; image-color:#fff;} .battle-unit img.face-right {transform:scaleX(-1);}
.bp-clash {display:flex; align-items:flex-end; padding:9dp 22dp 9dp; decorator:slant(#0c122cf0 #3fd0ff 0dp 3dp 0dp 0dp 19dp 19dp);}
.bp-clash-side {flex:1; min-width:0;} .bp-clash-side.left {text-align:right;}
.bp-damage {font-size:46dp; line-height:48dp; font-weight:bold; color:#ffd75e;}
.bp-damage.d5 {font-size:42dp;} .narrow .bp-damage.d4 {font-size:42dp;} .narrow .bp-damage.d5 {font-size:36dp;}
.bp-damage.d6 {font-size:36dp;} .narrow .bp-damage.d6 {font-size:30dp;}
.narrow .bp-clash {padding:9dp 14dp;}
.bp-caption {font-size:10dp; color:#a4b0d2;}
.bp-arrow {width:62dp; text-align:center; padding-bottom:16dp; font-size:8dp; line-height:10dp; color:#ffd75e;}
.bp-arrow div {font-size:13dp;}
.bp-versus {display:flex; align-items:center; margin-top:5dp; padding:3dp 20dp; decorator:slant(#0c122ceb #0c122ceb 0dp 0dp 10dp 0dp 0dp 10dp); font-size:20dp;}
.bp-versus span {flex:1; color:#3fd0ff;} .bp-versus span.left {text-align:right; color:#ff6fa8;}
.bp-versus b {width:100dp; margin:0 10dp; padding:2dp 0; text-align:center; font-size:11dp; color:#0b1230; decorator:slant(#3fd0ff #3fd0ff 0dp 0dp 5dp 5dp 0dp 0dp);}
.bp-detail {margin-top:5dp; padding:4dp 12dp; background-color:#0c122ce0; font-size:10dp; color:#d6ddf2;}
.bp-detail div {display:flex; align-items:center; margin:2dp 0;}
.bp-detail span {flex:1;} .bp-detail span.left {text-align:right;} .bp-detail span.good {color:#57e389;}
.bp-detail b {width:124dp; text-align:center; color:#a4b0d2; font-weight:normal;}
.battle-response {margin:6dp auto 0; text-align:center; font-size:11dp;}
.battle-response span {display:inline-block; padding:3dp 11dp; background-color:#3fd0ff29; border:1dp #3fd0ff;} .battle-response b {color:#3fd0ff;}
.bp-pilot {padding:7dp 9dp; background-color:#0c122ceb; border:2dp #ff6fa8;} .bp-pilot.right {border-color:#3fd0ff;}
.bp-pilot-head {display:flex; gap:8dp;}
.bp-pilot-head img {width:96dp; height:96dp; margin:0; border:2dp #ff6fa8;} .right .bp-pilot-head img {border-color:#3fd0ff;}
.narrow .bp-pilot-head img {width:64dp; height:64dp;} .narrow .bp-stat {padding:3dp 5dp;} .narrow .battle-actions button {margin:2dp; padding:5dp 7dp;}
.narrow .bp-tag {font-size:10dp;} .narrow .weapon-cost {font-size:11dp; line-height:13dp; height:26dp;} .narrow .bp-caption,.narrow .bp-detail {font-size:11dp;}
.narrow .bp-arrow {font-size:10dp; line-height:12dp;}
.bp-pilot-info {flex:1; min-width:0;}
.bp-pilot-name {display:flex; justify-content:space-between; align-items:flex-end; font-size:17dp; font-weight:bold; height:24dp;}
.bp-pilot-name .level {font-size:12dp; font-weight:normal; color:#a4b0d2;}
.bp-stats {display:flex; gap:4dp; margin-top:3dp;}
.bp-stat {flex:1 1 auto; display:flex; justify-content:space-between; gap:6dp; padding:3dp 7dp; font-size:13dp; white-space:nowrap; background-color:#ff6fa81f;} .right .bp-stat {background-color:#3fd0ff1f;}
.bp-stat span {color:#a4b0d2;} .bp-stat b.spent {color:#ffd75e;}
.battle-spirits {display:flex; flex-wrap:wrap; align-content:flex-start; margin-top:5dp; height:46dp; overflow-y:auto; font-size:12dp; gap:3dp;}
.right .battle-spirits {justify-content:flex-end;}
.battle-spirits span {display:inline-block; padding:1dp 5dp; height:16dp; color:#ffd75e; border:1dp #ffd75e; background-color:#ffd75e2e; font-weight:bold;}
.battle-spirits span.debuff {color:#ff5c6c; border-color:#ff5c6c; background-color:#ff5c6c2e;}
.battle-defenses {border-top:1dp #ff6fa859; margin-top:6dp; padding-top:4dp; height:18dp; font-size:13dp; color:#57e389;} .right .battle-defenses {border-color:#3fd0ff59;}
.battle-defense-note {font-size:11dp; white-space:normal; color:#a4b0d2; margin-top:2dp;}
.battle-defense-conditions {height:14dp; overflow:hidden; white-space:nowrap;}
.battle-effects {height:44dp; overflow-y:auto; font-size:12dp; line-height:1.3;}
.battle-effects b {color:#a4b0d2; font-weight:normal;}
.battle-effect {margin:2dp 0; color:#d6ddf2;} .battle-effect strong {color:#57e389;} .battle-effect strong.off {color:#a4b0d2;}
.battle-actions {text-align:center; display:flex; flex-direction:column; justify-content:center;}
.battle-actions button {margin:3dp; padding:5dp 11dp; font-size:12dp; background-color:#0c122ceb; border:2dp #3fd0ff; border-radius:0; color:#e8eefc;}
.battle-actions button:hover,.battle-actions button:focus {background-color:#3fd0ff40; border-color:#ffd75e;}
.battle-actions #battle-confirm {display:block; width:220dp; margin:0 auto 5dp; padding:8dp 0; border:0; background-color:transparent; decorator:slant(#12a53c #12a53c 2dp 0dp 11dp 11dp 0dp 0dp); color:#fff; font-size:19dp; font-weight:bold; letter-spacing:3dp;}
.battle-actions #battle-confirm:hover,.battle-actions #battle-confirm:focus {background-color:transparent; decorator:slant(#16bf46 #ffd75e 2dp 0dp 11dp 11dp 0dp 0dp);}
.bp-segment {margin:2dp 0 4dp;} .bp-segment div {display:inline-block; border:2dp #3fd0ff; background-color:#0c122ceb;}
.battle-actions .bp-segment button {margin:0; border:0; padding:5dp 17dp; font-size:12dp; font-weight:bold; background-color:transparent;}
.battle-actions .bp-segment button.on {background-color:#3fd0ff; color:#0b1230;}
.battle-actions .bp-segment button:hover,.battle-actions .bp-segment button:focus {background-color:#ffd75e; color:#0b1230;}
.bp-original {position:absolute; bottom:14dp; left:0; width:100%; text-align:center; font-size:15dp; color:#a4b0d2;}
.bp-original div {display:inline-block; padding:5dp 16dp; background-color:#0c122ceb; border:1dp #3fd0ff;}
.bp-original .key {color:#ffd75e;} .bp-original b {color:#e8eefc;}
.bh-frame {position:absolute; box-sizing:border-box; border-color:#3162c5;}
.bh-fill {position:absolute; left:0; top:0; width:100%; height:100%; box-sizing:border-box; border-color:#101020; background-color:#000020c0;}
.bh-rule {position:absolute;} .bh-rule.blue {background-color:#3162c5;} .bh-rule.dark {background-color:#101020;}
.bh-text {position:absolute; white-space:nowrap;}
.bh-num {position:absolute; white-space:nowrap; text-align:right; font-weight:normal; color:#ffffff;} .bh-num.key {text-align:left; color:#ffff00;} .bh-num.slash {text-align:center;}
.bh-bar {position:absolute; background-color:#ff0000;} .bh-bar div {height:100%; background-color:#00ff00;}
.bh-item {position:absolute; display:block; box-sizing:border-box; margin:0; border:0; border-radius:0; background-color:transparent; color:#ffffff; font-weight:bold; text-align:left; white-space:nowrap; overflow:hidden;}
.bh-item:hover {border:0;} body.pointer .bh-item:hover {background-color:#00ff0040;} .bh-item:focus,body.pointer .bh-item:focus {border:0; background-color:#00ff0080;}
.home-entry {position:absolute; left:14dp; top:12dp; margin:0; padding:5dp 14dp; font-size:13dp; pointer-events:auto; background-color:#0c122cd0; border-color:#3fd0ff;}
/* Library and MOD lettered like the title ring's items (sprite_text menu_style; size,
   outline and shadow are set in game pixels by home_sync): the dim grey-blue of an
   unchosen item, no box; light blue when pointed at or chosen, as the ring's current item is. */
.home-corner {position:absolute; right:6vw; bottom:6vh; display:flex; align-items:baseline; pointer-events:none;}
button.home-mod {margin:0 0 0 2vw; padding:0 1vh; line-height:1.2;
    background-color:transparent; border-width:0; border-radius:0; color:#6c768d; pointer-events:auto;}
button.home-mod:hover, button.home-mod:focus, .pad button.home-mod:focus {color:#c4dcff; background-color:transparent; border-width:0;}
/* The title's corners: settings top left, the frame-rate readout top right, the version
   bottom left, Library and MOD bottom right. */
.home-version {position:absolute; left:14dp; bottom:10dp; font-size:13dp; color:#ffffffb0; pointer-events:none; font-effect:outline(1dp #000000c0);}
.home-update {position:absolute; left:14dp; bottom:32dp; margin:0; padding:4dp 12dp; font-size:13dp; font-weight:bold; pointer-events:auto; color:#0b1230; background-color:#ffd75e; border-color:#ffd75e; border-radius:0;}
.home-update:hover, .home-update:focus {color:#0b1230; background-color:#fff0b0; border-color:#fff0b0;}
.dlc-meta {color:#a4b0d2; font-size:13dp; margin-top:2dp;}
.bp-hints {text-align:center; font-size:15dp; color:#a4b0d2; height:21dp; white-space:nowrap; overflow:hidden;}
.narrow .bp-hints {font-size:16dp; height:22dp;}
.bp-hints span {margin:0 10dp;} .bp-hints b {color:#ffd75e; font-weight:normal;}
.spirit-shade {position:absolute; left:0; top:0; width:100%; height:100%; background-color:#04071299;}
.spirit-overlay {position:absolute; left:18%; top:5%; width:64%; /* the width and left are set per window, battle_sync */ max-height:92%; box-sizing:border-box; padding:10dp 22dp 11dp; color:#e8eefc; background-color:#0c122cfa; border-top:3dp #3fd0ff; border-bottom:3dp #3fd0ff;}
.spirit-head {display:flex; width:100%; align-items:flex-end;} .spirit-head h2 {flex:1 1 0; margin:0; font-size:16dp;} .spirit-head .count {font-size:12dp; color:#a4b0d2;}
.spirit-overlay p {margin:2dp 0 6dp; font-size:10dp; color:#a4b0d2;}
.spirit-tabs {display:flex; width:100%; gap:4dp; margin-bottom:6dp;}
.spirit-tabs button {display:block; margin:0; padding:3dp 4dp; height:48dp; box-sizing:border-box; border-radius:0; border:0; border-bottom:3dp #3fd0ff33; background-color:#152436; color:#a4b0d2; text-align:left;}
.spirit-tabs button.tab {flex:1 1 0; min-width:0;} .spirit-tabs button.pager {width:30dp; text-align:center; font-size:13dp; line-height:39dp; color:#ffd75e;}
.spirit-tabs button:hover {background-color:#3fd0ff29;}
.spirit-tabs button.on {border-bottom:3dp #3fd0ff; background-color:#3fd0ff33; color:#e8eefc;}
.spirit-tab {display:flex; width:100%; height:26dp; align-items:center; gap:5dp;} .spirit-tab img {width:26dp; height:26dp; opacity:0.6;} .on .spirit-tab img {opacity:1;}
.spirit-tab .sp {flex:1 1 0; font-size:10dp; white-space:nowrap; color:#ffd75e; text-align:right;} .spirit-tabs .n {width:100%; font-size:11dp; line-height:15dp; font-weight:bold; white-space:nowrap; overflow:hidden;}
.spirit-tab .who {flex:1 1 0; min-width:0;} .spirit-tab .n {font-size:12dp; line-height:16dp; font-weight:bold; white-space:nowrap; overflow:hidden;} .spirit-tab .sp {font-size:9dp; line-height:12dp; white-space:nowrap;}
.spirit-card {display:flex; width:100%; align-items:center; gap:12dp; margin-bottom:6dp;}
.spirit-card img {width:64dp; height:64dp; border:2dp #3fd0ff;} .spirit-card .info {flex:1 1 0; min-width:0;}
.spirit-card .who {display:flex; width:100%; align-items:flex-end;} .spirit-card .n {flex:1 1 0; font-size:18dp; font-weight:bold; white-space:nowrap; overflow:hidden;}
.spirit-card .level {font-size:12dp; color:#a4b0d2; margin-right:14dp;} .spirit-card .sp {font-size:14dp; color:#ffd75e; font-weight:bold;}
.spirit-card .bar {margin-top:5dp; height:5dp; background-color:#1d2a4a;} .spirit-card .bar div {height:5dp; background-color:#3fd0ff;}
.spirit-options {max-height:204dp; overflow-y:auto;}
.spirit-options button {display:block; width:98%; box-sizing:border-box; margin:2dp 0; padding:6dp 8dp; font-size:14dp; text-align:left; border-radius:0; border:0; border-left:4dp #3fd0ff40; background-color:transparent; color:#e8eefc;}
.spirit-options button:hover,.spirit-options button:focus {background-color:#3fd0ff29; border-left:4dp #3fd0ff;}
.spirit-options button.off {color:#6f7a9c;} .spirit-options button.off .cost {color:#8a7a45;}
.spirit-options button.on {border-left:4dp #ffd75e; background-color:#ffd75e1f; color:#ffd75e;}
.spirit-options .spirit-row {display:flex; width:100%; align-items:center; gap:8dp;}
.spirit-options .name {width:110dp; white-space:nowrap;} .spirit-options .cost {width:48dp; font-size:11dp; color:#ffd75e; text-align:right;}
.spirit-options .status {flex:1 1 0; font-size:10dp;}
.spirit-detail {box-sizing:border-box; width:100%; height:64dp; margin-top:6dp; padding:4dp 8dp; background-color:#152436; overflow:hidden;}
.spirit-detail .top {display:flex; width:100%; align-items:flex-end;} .spirit-detail .name {flex:1 1 0; font-size:14dp; font-weight:bold; color:#3fd0ff; white-space:nowrap; overflow:hidden;}
.spirit-detail .text {width:100%; font-size:10dp; line-height:12.5dp; color:#d6ddf2;} .spirit-detail .sp {font-size:11dp; color:#ffd75e; white-space:nowrap;}
.spirit-footer {display:flex; width:100%; align-items:center; margin-top:7dp;} .spirit-footer .hint {flex:1 1 0; font-size:11dp; color:#a4b0d2;} .spirit-footer .hint b {color:#ffd75e; font-weight:normal;}
.spirit-footer button {margin:0; padding:4dp 12dp; font-size:11dp; font-weight:bold; border-radius:0; color:#0b1230; background-color:#3fd0ff; border:2dp #3fd0ff;}
.spirit-footer button:hover,.spirit-footer button:focus {background-color:#8fe4ff; border-color:#ffd75e;}
/* A page 640 dp high or more (not the Deck at its largest size): larger type in a narrower panel. */
.spirit-overlay.big h2 {font-size:19dp;} .spirit-overlay.big p {font-size:11dp;} .big .spirit-head .count {font-size:14dp;}
.big .spirit-tabs button {height:52dp;} .big .spirit-tabs button.pager {width:28dp; line-height:43dp;} .slim .spirit-tab {gap:2dp;} .slim .spirit-tab img {width:20dp; height:20dp;} .big .spirit-tab .sp {font-size:11dp;} .big .spirit-tabs .n {font-size:13dp; line-height:17dp;}
.big .spirit-card .n {font-size:22dp;} .big .spirit-card .level {font-size:14dp;} .big .spirit-card .sp {font-size:17dp;}
.big .spirit-options {max-height:240dp;} .big .spirit-options button {font-size:18dp;} .big .spirit-options .name {width:130dp;} .big .spirit-options .cost {width:62dp; font-size:14dp;} .big .spirit-options .status {font-size:12dp;}
.big .spirit-detail {height:82dp;} .big .spirit-detail .name {font-size:17dp;} .big .spirit-detail .text {font-size:12.5dp; line-height:16dp;} .big .spirit-detail .sp {font-size:14dp;}
.big .spirit-footer .hint {font-size:13dp;} .big .spirit-footer button {font-size:14dp;}

.im-root {position:absolute; color:#ffffff; font-weight:bold;}
.im-panel {position:absolute; box-sizing:border-box; overflow:hidden; background-color:#0a0e3cc8; border-color:#3a78e0; white-space:nowrap;}
.im-panel button {display:block; width:100%; box-sizing:border-box; margin:0; border:0; border-radius:0; background-color:transparent; color:#ffffff; font-weight:bold; text-align:left; white-space:nowrap; overflow:hidden;}
body.pointer .im-panel button:hover {background-color:#00c80055;} .im-panel button:focus {border:0;}
.im-panel button.on,.im-panel button.on:hover {background-color:#00c800;} .im-panel button:disabled {opacity:1;} .im-panel button.tp-playing {color:#8fe8ff;} .im-panel button.on.tp-playing {color:#ffffff;}
.im-line {display:flex; justify-content:space-between;} .im-line span {display:inline-block;}
.im-hint {position:absolute; text-align:center; font-weight:normal; color:#d6e2efb0; white-space:nowrap;}
.im-refused {color:#ffd75e;}
.im-funds {display:inline-block; text-align:right; color:#ffffff; font-weight:bold; background-color:transparent; border:0; border-radius:0; margin:0; padding:0;}
body.pointer .im-funds:hover,.im-funds:focus {background-color:#00c80055; border:0;}
.im-funds-input {display:inline-block; text-align:right; color:#ffffff; font-weight:bold; background-color:#122131; border:0; border-radius:0; margin:0; padding:0 2dp; tab-index:auto;}
.im-funds-input selection {color:#0b1421; background-color:#9be4f7;}
.im-row {display:flex; align-items:center;} .im-row span {display:inline-block; white-space:nowrap; overflow:hidden;}
.im-right {text-align:right;} .im-center {text-align:center;} .im-dim {color:#9eafc3;} .im-later {color:#6f7d8f;} .im-level {color:#ffd75e;}
.im-gauge {font-family: srw64-ui; letter-spacing:0;} .im-gauge b {font-weight:normal; color:#ff6fa8;} .im-gauge i {font-style:normal; color:#ffd75e;}
.im-gauge em {font-style:normal; color:#7ff0a0;} .im-plan {color:#7ff0a0;}
.im-panel button.on .im-plan,.im-panel button.on .im-gauge em {color:#06205a;} .im-poor {color:#ff8d8d;}
.im-up {color:#7dff8a;} .im-down {color:#ff8d8d;}
.im-panel button.im-step {display:inline-block; width:auto; text-align:center; color:#9eafc3;}
.im-badge {display:inline-block; text-align:center; vertical-align:middle; border-radius:6dp; border-width:1dp; border-color:#e8f0ff; color:#ffffff; font-weight:bold; margin-right:1dp; overflow:hidden;}
.im-mark {color:#ffffff; vertical-align:middle;} .im-mark.map {color:#de416a;} .im-mark.crown {color:#ffbd31;}
.im-badge.melee {background-color:#c8501e;} .im-badge.ranged {background-color:#2d6fd8;} .im-badge.post {background-color:#2a9a4a;} .im-badge.beam {background-color:#a04fd0;} .im-badge.map {background-color:#c09a1a; border-radius:3dp;} .im-bar {position:absolute; height:2dp; background-color:#00c800;} .im-bar-back {position:absolute; height:2dp; background-color:#123a2a;} .im-panel button.dim {background-color:#00c80055;}
.im-shade {position:absolute; left:0; top:0; width:100%; height:100%; background-color:#04071266;}
.im-panel img {display:block;}


)";
// The RML each document was built from, for refresh() below.
std::unordered_map<Rml::ElementDocument*,std::string> document_sources;
void document_close(Rml::ElementDocument*& doc) {
    if(doc){document_sources.erase(doc);doc->Close();doc=nullptr;}
}
bool held();
void choose(const std::string& id);
void touch_edit_size(unsigned percent,Rml::Element* slider);
bool touch_edit_on();
// A small tag in the top left for a moment (speed_sync; user: the banner was too big): the
// game speed after the Speed button, the pause after the Pause key. KEY: its UI text.
bool speed_toast_pending=false;
std::string speed_toast_key;
void corner_toast(std::string key){speed_toast_key=std::move(key);speed_toast_pending=true;}
// The next game speed (game_speed.hpp): the Speed button, the phone's speed button step
// 1x, 2x (3x, 4x with the 120 Hz scheduler) and back to 1x.
void toggle_speed() {
    const unsigned next=settings::game_speed_level()+1;
    const unsigned level=next>settings::game_speed_top()?1:next;
    settings::set_game_speed_level(level);
    corner_toast("speed_notice_"+std::to_string(level)+"x");
}
// The game stands still and goes on (game_pause.hpp, issue #35). Its tag goes after 1.5 s,
// so a screenshot of the still picture has nothing over it.
void toggle_pause() {
    const bool on=!game_pause::on();
    game_pause::set(on);
    corner_toast(on?"pause_notice_on":"pause_notice_off");
}
void battle_buttons(uint32_t pressed,bool tab=false);
struct Actions : Rml::EventListener {
    void ProcessEvent(Rml::Event& event) override {
        if(event.GetType()=="change") {
            if(event.GetTargetElement()->GetId()=="touch-opacity") {
                const auto value=unsigned(std::clamp(int(std::lround(event.GetParameter<float>("value",100))),0,100));
                settings::set_touch_opacity(value);
                if(auto* doc=event.GetTargetElement()->GetOwnerDocument()) {
                    if(auto* label=doc->GetElementById("touch-opacity-value"))label->SetInnerRML(std::to_string(value)+"%");
                    if(auto* warn=doc->GetElementById("touch-opacity-hidden"))warn->SetProperty("display",value==0?"block":"none");
                }
            }
            if(event.GetTargetElement()->GetId()=="touch-edit-size")
                touch_edit_size(unsigned(std::lround(event.GetParameter<float>("value",100))),event.GetTargetElement());
            return;
        }
        for(auto* el=event.GetTargetElement();el;el=el->GetParentNode())
            if(el->GetTagName()=="button"){choose(el->GetId());break;}
    }
} actions;
void unfit(Rml::Element* e,bool descendants);
// One-line text marked 'fit' that runs past its box after layout gets a smaller face,
// in proportion, down to 60 % (or its data-fit-min): names and notes whose length the page cannot know.
// Text that also has the class fit-group shares one face with the rest of its group on the
// page (data-fit-group): the smallest any of them needs, so a page's weapon names are one
// size, not a long one smaller than the others (user, 2026-11-24). The group starts again
// from its own faces each time, so a part patched in place cannot keep an old page's size.
void fit_lines(Rml::ElementDocument* doc) {
    // A window's tabs are equally wide; where one's name does not fit, they share the row by
    // the length of their names instead (Russian «Обратная связь» beside «Читы»).
    Rml::ElementList tabs;doc->QuerySelectorAll(tabs,".set-tabs button");
    if(std::any_of(tabs.begin(),tabs.end(),[](auto* e){return e->GetClientWidth()>0 && e->GetScrollWidth()>e->GetClientWidth()+.5f;})) {
        for(auto* e:tabs)e->SetProperty("flex","1 1 auto");
        doc->UpdateDocument();
    }
    Rml::ElementList grouped;doc->QuerySelectorAll(grouped,".fit-group");
    if(!grouped.empty()) {
        bool reset=false;
        for(auto* e:grouped)if(e->GetAttribute("data-fit-from")){unfit(e,false);reset=true;}
        if(reset)doc->UpdateDocument();
    }
    Rml::ElementList lines;doc->QuerySelectorAll(lines,".fit");
    // A flex row gives a shrinking item back some room, so a second look settles it.
    for(int pass=0;pass<3;++pass) {
        bool changed=false;
        for(auto* line:lines) {
            const float room=line->GetClientWidth(),need=line->GetScrollWidth();
            if(room<=0 || need<=room+.5f)continue;
            // data-fit-from keeps the face it started with, for the layout audit's shrink report and for a
            // later call on the same page (a redrawn part), whose floor stays relative to that face.
            const float size=line->GetComputedValues().font_size(),from=line->GetAttribute<float>("data-fit-from",size),floor=from*line->GetAttribute<float>("data-fit-min",.6f);
            if(size<=floor+.01f)continue;
            // 2 % under the ratio: the row then gives a little back, and three passes left 1-2 dp over (4:3 audit).
            line->SetProperty("font-size",std::to_string(std::max(floor,size*room/need*.98f))+"px");line->SetAttribute("data-fit-from",from);changed=true;
        }
        if(!changed)break;
        doc->UpdateDocument();
    }
    if(grouped.empty())return;
    std::map<std::string,float> smallest;
    for(auto* e:grouped) {
        const auto group=e->GetAttribute<Rml::String>("data-fit-group","");
        const float size=e->GetComputedValues().font_size();
        if(const auto at=smallest.find(group);at==smallest.end() || size<at->second)smallest[group]=size;
    }
    bool changed=false;
    for(auto* e:grouped) {
        const float size=e->GetComputedValues().font_size(),to=smallest[e->GetAttribute<Rml::String>("data-fit-group","")];
        if(to>=size-.01f)continue;
        e->SetProperty("font-size",std::to_string(to)+"px");e->SetAttribute("data-fit-from",e->GetAttribute<float>("data-fit-from",size));changed=true;
    }
    if(changed)doc->UpdateDocument();
}
// chrome: drawn over a RetroArch filter instead of under it (LayerMark above).
// A page (not chrome) keeps to page_area() by a transparent border on its body: the body's
// background stays inside it (RmlUi paints backgrounds in the padding box). The body is the
// containing block of what a page places absolutely, so those positions are inside the
// border: a page in the original's 320x240 coordinates puts its root at the frame's offset
// less page_area()'s (with 4:3 kept in a wider window the root sat twice the offset to the
// right, a player 2026-10-18).
// Every page shares one parsed style sheet, made again only when the locale's font rules
// change it: a <style> head made each page parse the whole sheet on every rebuild, about
// 1.4 ms on an M-series Mac and several times that on a phone, once per cursor step on the
// intermission pages. The plugin hands it to a page as it loads, before its first layout.
std::string sheet_text;
Rml::SharedPtr<Rml::StyleSheetContainer> sheet,sheet_pending;
struct SheetPlugin:Rml::Plugin {
    int GetEventClasses() override {return EVT_DOCUMENT;}
    void OnDocumentLoad(Rml::ElementDocument* doc) override {if(sheet_pending)doc->SetStyleSheetContainer(sheet_pending);}
} sheet_plugin;
// A language package's text faces (text::locale_fonts), loaded the first time a page is
// made in its locale: the first is the locale's family, every one a fallback face.
void load_locale_fonts(const std::string& locale) {
    static std::map<std::string,std::vector<std::vector<Rml::byte>>> loaded;
    if(loaded.contains(locale))return;
    auto& faces=loaded[locale];
    for(const auto& path:text::locale_fonts(locale)) {
        std::ifstream input(path,std::ios::binary);
        faces.emplace_back(std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>());
        const auto family="srw64-ui-"+locale+(faces.size()>1?"-"+std::to_string(faces.size()):std::string());
        if(faces.back().empty() || !Rml::LoadFontFace(faces.back(),family,Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,true)) {
            std::fprintf(stderr,"SRW64_MOD_LANGUAGE_PROBLEM %s: the UI cannot load %s\n",locale.c_str(),path.string().c_str());
            continue;
        }
        package_font_families().try_emplace(locale,family);
    }
}
void update_sheet() {
    load_locale_fonts(localization::catalog().locale);
    if(auto text=std::string(css)+locale_font_css(localization::catalog().locale);!sheet || text!=sheet_text){sheet=Rml::Factory::InstanceStyleSheetString(text);sheet_text=std::move(text);}
}
std::string document_source(const std::string& body,bool modal,bool chrome) {
    std::string inset;
    if(!chrome){const auto a=page_area();if(a.x>=1 || a.y>=1)inset="box-sizing: border-box; border-width: "+std::to_string(a.y)+"px "+std::to_string(a.x)+"px; border-color: #00000000; ";}
    return "<rml><head></head><body style='"+inset+"pointer-events: "+std::string(modal?"auto":"none")+";' class='"+(modal?"modal":"")+(pointer_mode?" pointer":"")+"'>"+(chrome?"<layer-mark chrome='1'/>":"<layer-mark/>")+body+"<layer-mark class='layer-end'/></body></rml>";
}
Rml::ElementDocument* document(const std::string& body,bool modal,bool chrome=false) {
    update_sheet();
    auto source=document_source(body,modal,chrome);
    sheet_pending=sheet;
    auto* doc=context->LoadDocumentFromMemory(source);
    sheet_pending.reset();
    if(!doc)throw std::runtime_error("Cannot create shared UI document");
    if(chrome)doc->SetAttribute("data-chrome","1");
    doc->AddEventListener("click",&actions);doc->AddEventListener("change",&actions);doc->Show(Rml::ModalFlag::None,Rml::FocusFlag::None);
    doc->UpdateDocument();fit_lines(doc);
    document_sources[doc]=std::move(source);
    return doc;
}
// Pages that redraw on every cursor step (the pre-battle page, the intermission pages) keep
// their document and take only what changed between the RML it was built from and the new
// one: attributes and text set in place, a subtree whose shape changed built again, the
// rest untouched. A whole rebuild cost the parse, the elements and their styles again:
// 1.7 ms a step on the pre-battle page on an M-series Mac, 2.4 ms on an i7-8700K; in place
// 0.05 ms and 2.1 ms (2026-10-22). The rest there was RmlUi's layout of the whole page,
// which its shrink-to-fit widths dominated (prepare_frontend.py keeps them for one layout).
// Our RML is simple (no comments, no data bindings, every element closed), so a small
// parser reads it; anything else, or a DOM that does not match the old source, rebuilds.
struct RmlNode {
    std::string tag;                                         // empty: a text run
    std::vector<std::pair<std::string,std::string>> attributes;
    std::string text;
    std::vector<RmlNode> children;
    size_t begin=0,end=0,inner_begin=0,inner_end=0;          // outer and inner source
};
bool parse_rml(const std::string& s,size_t& at,RmlNode& node) {
    while(at<s.size()) {
        if(s[at]!='<') {
            const size_t next=s.find('<',at);const size_t stop=next==std::string::npos?s.size():next;
            std::string text=s.substr(at,stop-at);
            // RmlUi drops text that is only white space; braces would be a data expression.
            if(text.find('{')!=std::string::npos)return false;
            if(!std::all_of(text.begin(),text.end(),[](char c){return c==' ' || c=='\t' || c=='\n' || c=='\r';})) {
                RmlNode run;run.text=std::move(text);run.begin=at;run.end=stop;node.children.push_back(std::move(run));
            }
            at=stop;continue;
        }
        if(s.compare(at,2,"</")==0) {
            const size_t close=s.find('>',at);
            if(close==std::string::npos || s.compare(at+2,close-at-2,node.tag)!=0)return false;
            node.inner_end=at;node.end=close+1;at=close+1;return true;
        }
        if(s.compare(at,2,"<!")==0 || s.compare(at,2,"<?")==0)return false;
        RmlNode child;child.begin=at;++at;
        const size_t name_end=s.find_first_of(" \t\n/>",at);
        if(name_end==std::string::npos)return false;
        child.tag=s.substr(at,name_end-at);at=name_end;
        for(;;) {
            while(at<s.size() && (s[at]==' ' || s[at]=='\t' || s[at]=='\n'))++at;
            if(at>=s.size())return false;
            if(s[at]=='>'){++at;child.inner_begin=at;if(!parse_rml(s,at,child))return false;break;}
            if(s.compare(at,2,"/>")==0){at+=2;child.inner_begin=child.inner_end=child.end=at;break;}
            const size_t key_end=s.find_first_of(" \t\n=/>",at);
            if(key_end==std::string::npos)return false;
            std::string key=s.substr(at,key_end-at),value;at=key_end;
            if(at<s.size() && s[at]=='=') {
                ++at;
                if(at>=s.size() || (s[at]!='\'' && s[at]!='"'))return false;
                const char quote=s[at];const size_t value_end=s.find(quote,at+1);
                if(value_end==std::string::npos)return false;
                value=s.substr(at+1,value_end-at-1);at=value_end+1;
            }
            child.attributes.emplace_back(std::move(key),std::move(value));
        }
        node.children.push_back(std::move(child));
    }
    return node.tag.empty();  // the top level ends with the string
}
const RmlNode* find_rml(const RmlNode& node,const std::string& tag) {
    if(node.tag==tag)return &node;
    for(const auto& child:node.children)if(const auto* found=find_rml(child,tag))return found;
    return nullptr;
}
struct RmlPatch {
    const std::string& old_source;
    const std::string& source;  // the new RML
    std::vector<Rml::Element*> changed;
    bool same(const RmlNode& o,const RmlNode& n) const {return o.end-o.begin==n.end-n.begin && old_source.compare(o.begin,o.end-o.begin,source,n.begin,n.end-n.begin)==0;}
    // The element `old` again from the new source, in its place.
    bool replace(Rml::Element* parent,Rml::Element* old,const RmlNode& node) {
        // Built inside the page so its images find the render manager, then moved into place.
        auto* holder=parent->InsertBefore(parent->GetOwnerDocument()->CreateElement("div"),old);
        holder->SetInnerRML(source.substr(node.begin,node.end-node.begin));
        const bool one=holder->GetNumChildren()==1;
        if(one)changed.push_back(parent->InsertBefore(holder->RemoveChild(holder->GetChild(0)),old));
        parent->RemoveChild(holder);
        if(one)parent->RemoveChild(old);
        return one;
    }
    // false: the DOM is not the old source, rebuild the page.
    bool element(Rml::Element* e,const RmlNode& before,const RmlNode& after) {
        const auto attributes=[](const RmlNode& n){return std::map<std::string,std::string>(n.attributes.begin(),n.attributes.end());};
        const auto a=attributes(before),b=attributes(after);
        if(a!=b) {
            for(const auto& [key,value]:b)if(auto found=a.find(key);found==a.end() || found->second!=value)e->SetAttribute(key,Rml::StringUtilities::DecodeRml(value));
            for(const auto& [key,value]:a)if(!b.count(key))e->RemoveAttribute(key);
            changed.push_back(e);
        }
        if(e->GetNumChildren()!=int(before.children.size()))return false;
        bool same_shape=before.children.size()==after.children.size();
        for(size_t i=0;same_shape && i<before.children.size();++i)same_shape=before.children[i].tag==after.children[i].tag;
        if(!same_shape) {
            e->SetInnerRML(source.substr(after.inner_begin,after.inner_end-after.inner_begin));
            changed.push_back(e);return true;
        }
        for(size_t i=0;i<before.children.size();++i) {
            auto* child=e->GetChild(int(i));
            const auto& o=before.children[i];const auto& n=after.children[i];
            if(o.tag.empty()) {
                auto* text=dynamic_cast<Rml::ElementText*>(child);
                if(!text)return false;
                if(o.text!=n.text){text->SetText(Rml::StringUtilities::DecodeRml(n.text));changed.push_back(e);}
                continue;
            }
            if(child->GetTagName()!=o.tag)return false;
            if(same(o,n))continue;
            // A new inline style would keep the old one's properties (RmlUi only sets those it
            // reads), and form controls hold widgets of their own: those are built again.
            const auto style=[](const RmlNode& n){for(const auto& [k,v]:n.attributes)if(k=="style")return v;return std::string();};
            if(style(o)!=style(n) || o.tag=="input" || o.tag=="select" || o.tag=="textarea"){if(!replace(e,child,n))return false;continue;}
            if(!element(child,o,n))return false;
        }
        return true;
    }
};
// The fit class's smaller faces (fit_lines) come off what changed and what holds it, so they
// are measured again as on a new page.
void unfit(Rml::Element* e,bool descendants) {
    if(e->GetAttribute("data-fit-from")) {
        e->RemoveProperty("font-size");e->RemoveAttribute("data-fit-from");
        if(const auto* style=e->GetAttribute("style"))e->SetAttribute("style",style->Get<std::string>());
    }
    if(descendants)for(int i=0;i<e->GetNumChildren();++i)unfit(e->GetChild(i),true);
}
// `doc` again with `body`, in place where it can be (above), else a new document.
// SRW64_PAGE_REBUILD=1 builds every page again as before, to compare with.
// A page that took 15 ms or more to bring up to date says where (SRW64_UI_SLOW has only
// "pages"): which page (the first id or class in its RML), whether it was built again or
// patched and how many elements changed, and the parts: making and comparing the RML,
// RmlUi's update of the document (styles and layout), the fit class's second pass.
//   SRW64_PAGE_SLOW 31.2ms ability-top patched changed=14 rml=2.1 update=24.0 fit=5.1
struct PageCost {
    UiClock::time_point start=UiClock::now(),last=start;
    double rml=0,update=0,fit=0;
    void mark(double& part){const auto now=UiClock::now();part+=ui_ms(last,now);last=now;}
    void report(const std::string& source,const char* how,size_t changed) const {
        // SRW64_PAGE_SLOW_MS: another threshold, to see the lines on a fast machine.
        static const double limit=[]{const char* asked=std::getenv("SRW64_PAGE_SLOW_MS");return asked?std::atof(asked):15.0;}();
        const double total=ui_ms(start,UiClock::now());
        if(total<limit)return;
        std::string name="?";
        for(const char* key:{" id='"," class='"}) {
            const size_t body=source.find("<layer-mark"),at=source.find(key,body==std::string::npos?0:body+12);
            if(at==std::string::npos)continue;
            const size_t from=at+std::strlen(key),to=source.find('\'',from);
            if(to!=std::string::npos && to>from){name=source.substr(from,std::min<size_t>(to-from,40));break;}
        }
        std::fprintf(stderr,"SRW64_PAGE_SLOW %.1fms %s %s changed=%zu rml=%.1f update=%.1f fit=%.1f\n",total,name.c_str(),how,changed,rml,update,fit);
    }
};
// An intermission page's sync that took 8 ms or more (SRW64_PAGE_SLOW_MS sets it too), by
// part: reading the page's state and comparing it with the last (every UI frame, changed or
// not), making the RML, and refresh() (whose own parts PageCost gives). The pages took 20-30
// ms a change on a Switch with refresh() under 15 (2026-11-21); this says where the rest goes.
//   SRW64_SYNC_SLOW 24.0ms upgrade state=3.1 build=9.8 refresh=11.1
struct SyncCost {
    const char* page;
    UiClock::time_point start=UiClock::now(),last=start;
    double state=0,build=0,refreshed=0;
    void mark(double& part){const auto now=UiClock::now();part+=ui_ms(last,now);last=now;}
    ~SyncCost() {
        static const double limit=[]{const char* asked=std::getenv("SRW64_PAGE_SLOW_MS");return asked?std::atof(asked):8.0;}();
        const double total=ui_ms(start,UiClock::now());
        if(total>=limit)std::fprintf(stderr,"SRW64_SYNC_SLOW %.1fms %s state=%.1f build=%.1f refresh=%.1f\n",total,page,state,build,refreshed);
    }
};
Rml::ElementDocument* refresh(Rml::ElementDocument*& doc,const std::string& body,bool modal,bool chrome=false) {
    static const bool rebuild=[]{const char* v=std::getenv("SRW64_PAGE_REBUILD");return v && *v=='1';}();
    PageCost cost;
    update_sheet();
    const auto found=doc?document_sources.find(doc):document_sources.end();
    if(rebuild || found==document_sources.end() || doc->GetStyleSheetContainer()!=sheet.get() || !!doc->GetAttribute("data-chrome")!=chrome) {
        document_close(doc);doc=document(body,modal,chrome);
        cost.mark(cost.update);cost.report(document_sources[doc],"built",0);
        return doc;
    }
    auto source=document_source(body,modal,chrome);
    if(source==found->second)return doc;
    RmlNode before,after;size_t a=0,b=0;
    const RmlNode* old_body=parse_rml(found->second,a,before)?find_rml(before,"body"):nullptr;
    const RmlNode* new_body=parse_rml(source,b,after)?find_rml(after,"body"):nullptr;
    RmlPatch patch{found->second,source};
    const auto attributes=[](const RmlNode* n){return std::map<std::string,std::string>(n->attributes.begin(),n->attributes.end());};
    if(!old_body || !new_body || attributes(old_body).at("style")!=attributes(new_body).at("style") || !patch.element(doc,*old_body,*new_body)) {
        document_close(doc);doc=document(body,modal,chrome);
        cost.mark(cost.update);cost.report(document_sources[doc],"built again",0);
        return doc;
    }
    for(auto* e:patch.changed){unfit(e,true);for(auto* up=e->GetParentNode();up;up=up->GetParentNode())unfit(up,false);}
    cost.mark(cost.rml);
    doc->UpdateDocument();cost.mark(cost.update);
    fit_lines(doc);cost.mark(cost.fit);
    cost.report(source,"patched",patch.changed.size());
    found->second=std::move(source);
    return doc;
}
std::string button(const std::string& id,const std::string& text,bool on=false,bool disabled=false,const std::string& cls="") {
    return "<button id='"+escape(id)+"' class='"+cls+(on?" on":"")+"'"+(disabled?" disabled":"")+">"+text+"</button>";
}
std::string image(const std::string& path) {
    if(path.empty())return {};
    if(auto found=images.find(path);found!=images.end())return found->second;
    if(!presentation::alpha_beside(path).empty()) {
        // A released HD portrait: JPEG colour with its alpha beside it.
        auto rgba=presentation::load_rgba(path);
        const auto name="portrait-"+std::to_string(images.size());
        queue_rgba(name,std::vector<char>(rgba.pixels.begin(),rgba.pixels.end()),uint32_t(rgba.width),uint32_t(rgba.height));
        return images[path]=name;
    }
    // RmlUi normalizes leading slashes in URLs. Stable relative resource keys
    // avoid platform-specific filesystem paths leaking into its URL resolver.
    const auto name="portrait-"+std::to_string(images.size());
    queue_file(name,presentation::read_image_bytes(path));images[path]=name;return name;
}
// Page portraits: a MOD's picture, else the whole HD image while the applied image mode is
// HD and the asset carries one (docs/native/native-portraits-hd.md), else the ROM original.
bool hd_portraits() {return presentation::image_mode.current()==1;}
std::string portrait_path(const json& art) {
    // A MOD's picture for this pilot (native_portrait.hpp) in either image mode.
    if(auto modded=srw64::portraits::mod_picture(art.at("path").get<std::string>());!modded.empty())return modded;
    return hd_portraits() && art.contains("hd") ? art.at("hd").get<std::string>() : art.at("path").get<std::string>();
}
// The HD portraits are 768 px and the pages show them at 56-160 dp. RmlUi samples
// without mipmaps, so a straight minification aliases; resample once per displayed
// width with an area filter (premultiplied, so edges keep their colour). Images at or
// below the width, such as the 96 px originals, load unchanged.
// The area filter below, to `width` pixels across; straight RGBA bytes, `oh` rows.
std::vector<char> resample(const presentation::RgbaFile& file,int width,int& oh) {
    const int w=file.width,h=file.height;
    const uint8_t* data=file.pixels.data();
    const int ow=width;oh=std::max(1,int(float(h)*width/w+.5f));
    std::vector<float> row(size_t(ow)*h*4),out(size_t(ow)*oh*4);
    const float sx=float(w)/ow,sy=float(h)/oh;
    auto premultiplied=[&](int x,int y,int c){const uint8_t* p=data+(size_t(y)*w+x)*4;return c==3?p[3]/255.f:p[c]/255.f*p[3]/255.f;};
    for(int y=0;y<h;++y)for(int ox=0;ox<ow;++ox){
        const float x0=ox*sx,x1=x0+sx;
        for(int c=0;c<4;++c){
            float sum=0;
            for(int x=int(x0);x<w && x<x1;++x)sum+=premultiplied(x,y,c)*(std::min(x1,x+1.f)-std::max(x0,float(x)));
            row[(size_t(y)*ow+ox)*4+c]=sum/sx;
        }
    }
    for(int oy=0;oy<oh;++oy)for(int ox=0;ox<ow;++ox){
        const float y0=oy*sy,y1=y0+sy;
        for(int c=0;c<4;++c){
            float sum=0;
            for(int y=int(y0);y<h && y<y1;++y)sum+=row[(size_t(y)*ow+ox)*4+c]*(std::min(y1,y+1.f)-std::max(y0,float(y)));
            out[(size_t(oy)*ow+ox)*4+c]=sum/sy;
        }
    }
    std::vector<char> bytes(size_t(ow)*oh*4);
    for(size_t i=0;i<size_t(ow)*oh;++i){
        const float a=out[i*4+3];
        for(int c=0;c<3;++c)bytes[i*4+c]=char(std::clamp(int((a>0?out[i*4+c]/a:0)*255+.5f),0,255));
        bytes[i*4+3]=char(std::clamp(int(a*255+.5f),0,255));
    }
    return bytes;
}
std::string image(const std::string& path,int width) {
    if(path.empty() || width<=0)return image(path);
    const auto key=path+"@"+std::to_string(width);
    if(auto found=images.find(key);found!=images.end())return found->second;
    const auto file=presentation::load_rgba(path);
    if(width>=file.width)return images[key]=image(path);
    int oh=0;const auto bytes=resample(file,width,oh);
    const auto name="portrait-"+std::to_string(images.size());
    queue_rgba(name,bytes,uint32_t(width),uint32_t(oh));
    return images[key]=name;
}
// Opaque bounds of unit art and its file width: faint alpha (upscaler residue) does not count.
std::array<int,5> opaque_bounds(const presentation::RgbaFile& file) {
    int x0=file.width,y0=file.height,x1=0,y1=0;
    for(int y=0;y<file.height;++y)for(int x=0;x<file.width;++x)if(file.pixels[(size_t(y)*file.width+x)*4+3]>=16){x0=std::min(x0,x);y0=std::min(y0,y);x1=std::max(x1,x+1);y1=std::max(y1,y+1);}
    if(x1<=x0 || y1<=y0){x0=0;y0=0;x1=file.width;y1=file.height;}
    return {x0,y0,x1-x0,y1-y0,file.width};
}
// Page pictures decoded off the UI thread. The pre-battle and intermission pages ask with
// image_async and leave the picture out until a worker has read (and resampled) the file;
// image_drain (every sync) hands the pixels to the renderer and counts them in image_serial,
// which those pages keep in their stamps. On the map the art of every unit there is asked
// for ahead (prefetch_map_art), so the pre-battle page's first open finds it ready: it read
// two 768 px portraits and two poses, the poses twice, on the UI thread before, 52 ms of the
// opening frame on an i7-8700K, 13 ms now. SRW64_SYNC_PAGE_IMAGES=1 (the layout audit) reads
// them at once.
namespace pictures {
struct Job {std::string key,path;int width=0;};
struct Done {std::string key,path;std::vector<char> rgba;uint32_t width=0,height=0;std::array<int,5> bounds{};bool full=false,ok=false;};
std::mutex mutex;
std::condition_variable wake;
std::deque<Job> jobs;
std::deque<Done> done;
bool stopping=false;
std::thread worker;
std::set<std::string> asked;  // UI thread
uint64_t serial=0;            // pictures that arrived, for the page stamps
const bool at_once=[]{const char* v=std::getenv("SRW64_SYNC_PAGE_IMAGES");return v && *v=='1';}();
void run() {
#ifdef __SWITCH__
    srw64_switch_background_thread();
#endif
    // The last file read: a scene's picture is asked for in two sizes at once, and decoding it
    // takes half a second on the Switch.
    std::string read_path;
    std::optional<decltype(presentation::load_rgba(std::string{}))> read;
    for(;;) {
        Job job;
        {std::unique_lock lock(mutex);wake.wait(lock,[]{return stopping || !jobs.empty();});if(stopping)return;job=std::move(jobs.front());jobs.pop_front();}
        Done d{job.key,job.path};
        try {
            if(!read || job.path!=read_path){read.reset();read=presentation::load_rgba(job.path);read_path=job.path;}
            const auto& file=*read;
            if(job.width>0 && job.width<file.width){int oh=0;d.rgba=resample(file,job.width,oh);d.width=uint32_t(job.width);d.height=uint32_t(oh);}
            else {d.rgba.assign(file.pixels.begin(),file.pixels.end());d.width=uint32_t(file.width);d.height=uint32_t(file.height);d.full=job.width<=0;if(d.full)d.bounds=opaque_bounds(file);}
            d.ok=true;
        } catch(const std::exception& error) {
            fprintf(stderr,"SRW64_UI_PICTURE_FAILED %s\n",error.what());
        }
        std::lock_guard lock(mutex);done.push_back(std::move(d));
    }
}
// `first`: what the page is showing now, ahead of what a list asked for, even if it was
// asked for already. A scene's picture waited ten seconds behind the scene list's on the Switch.
void ask(const std::string& key,const std::string& path,int width,bool first=false) {
    const bool fresh=asked.insert(key).second;
    if(!fresh && !first)return;
    std::lock_guard lock(mutex);
    if(!worker.joinable()){stopping=false;worker=std::thread(run);}
    if(!fresh) {
        const auto queued=std::find_if(jobs.begin(),jobs.end(),[&](const Job& j){return j.key==key;});
        if(queued==jobs.end())return;   // read already, or being read
        jobs.erase(queued);
    }
    if(first)jobs.push_front({key,path,width});else jobs.push_back({key,path,width});
    wake.notify_one();
}
void stop() {
    {std::lock_guard lock(mutex);stopping=true;jobs.clear();done.clear();}
    wake.notify_all();
    if(worker.joinable())worker.join();
    asked.clear();
}
}
// "" until the picture has arrived (above). A full file when width is 0. A page asking for
// one that was not read ahead says so once in the log (SRW64_UI_PICTURE_LATE).
std::string image_async(const std::string& path,int width=0,bool ahead=false,bool first=false) {
    if(path.empty())return {};
    if(pictures::at_once)return width>0?image(path,width):image(path);
    const auto key=width>0?path+"@"+std::to_string(width):path;
    if(auto found=images.find(key);found!=images.end())return found->second;
    static std::set<std::string> late;
    if(!ahead && late.insert(key).second)fprintf(stderr,"SRW64_UI_PICTURE_LATE %s\n",key.c_str());
    pictures::ask(key,path,width,first);
    return {};
}
// An <img> of a picture image_async() gave, or while it is still being read an empty box
// of the same style: an <img> without a source draws white.
std::string picture_or_gap(const std::string& src,const std::string& style) {
    return src.empty()?"<div style='"+style+"'></div>":"<img src='"+escape(src)+"' style='"+style+"'/>";
}
// A unit picture's opaque bounds, or nullptr while its file is still being read.
const std::array<int,5>* art_bounds_async(const std::string& path,bool ahead=false) {
    if(auto found=art_bounds.find(path);found!=art_bounds.end())return &found->second;
    if(pictures::at_once)return &art_bounds.emplace(path,opaque_bounds(presentation::load_rgba(path))).first->second;
    // The picture itself may already be there from a synchronous image(): its bounds alone then.
    if(images.count(path))pictures::ask("#"+path,path,0);
    else image_async(path,0,ahead);
    return nullptr;
}
void image_drain() {
    std::deque<pictures::Done> ready;
    {std::lock_guard lock(pictures::mutex);ready.swap(pictures::done);}
    for(auto& d:ready) {
        if(!d.ok)continue;
        if(d.full)art_bounds.emplace(d.path,d.bounds);
        const auto key=d.key[0]=='#'?d.path:d.key;
        if(!images.count(key)) {
            const auto name="portrait-"+std::to_string(images.size());
            queue_rgba(name,d.rgba,d.width,d.height);
            images[key]=name;
        }
        ++pictures::serial;
    }
}
int dp_pixels(float dp){return int(dp*ui_density+.5f);}

// The settings window (docs/native/settings-window.md): an overlay panel over the game
// with one page per category. Pages in tab order; the id is what presentation.json
// keeps as settings_page, so the window reopens where it was left.
constexpr const char* settings_pages[]={"general","interface","rules","cheats","saves","controls","feedback","about"};
unsigned settings_page{};
int settings_built=-1;  // the page the open window shows; -1 once it closes
// The control to focus once the window is rebuilt: an id, "first" for the page's first
// setting, or empty to keep the focus it had.
std::string settings_focus;
#ifndef SRW64_VERSION
#define SRW64_VERSION "?"
#endif
// The Controls page (docs/native/controls-remapping.md): one row per function, with its key
// and its controller input; select one to rebind it on either.
struct Capture {
    std::vector<input::Action> queue;  // what the next press goes to
    std::string name;                  // the function being set, for the prompt
    uint64_t since=0;                  // SDL ticks when it began: it gives up after 6 s
    bool refused=false;                // a key kept for the shortcuts was pressed
    bool release=false;                // after a controller press: wait until the controller is let go
    std::array<bool,input::pad_axis::Count> axis_rest{};  // an axis must come back to rest between presses
} capture;
using input::Action;
// The functions, in list order; each row's name is controls_row_<id>. The stick moves as
// the D-pad does and is not listed (user, 2026-09-28).
struct ControlRow {const char* id;Action action;};
constexpr ControlRow control_rows[]={
    {"a",Action::A},{"b",Action::B},{"start",Action::Start},{"l",Action::L},{"r",Action::R},
    {"aux_left",Action::AuxLeft},{"aux_right",Action::AuxRight},{"c_left",Action::CLeft},{"c_up",Action::CUp},{"c_down",Action::CDown},{"c_right",Action::CRight},
    {"animation",Action::Animation},{"settings",Action::Settings},{"language",Action::Language},{"images",Action::Images},{"speed",Action::Speed},
    {"quick_load",Action::QuickLoad},{"title_return",Action::TitleReturn},{"screenshot",Action::Screenshot},{"pause",Action::Pause},{"d_up",Action::DUp},{"d_down",Action::DDown},{"d_left",Action::DLeft},{"d_right",Action::DRight},{"z",Action::Z}};
void start_capture(const std::string& id) {
    for(const auto& row:control_rows)if(id==row.id) {
        capture=Capture{};
        capture.queue={row.action};
        capture.name=label(std::string("controls_row_")+row.id);capture.since=SDL_GetTicks64();capture.axis_rest.fill(true);
        return;
    }
}
// While a capture waits, every key and controller input goes to it: Esc gives up, the
// shortcut keys are refused, anything else is bound to the function on the device it
// came from.
bool capture_event(const SDL_Event& event) {
    const auto bind=[&](auto assign) {
        auto bindings=input::live_bindings().get();
        assign(bindings,capture.queue.front());
        input::live_bindings().set(bindings);
        capture.queue.erase(capture.queue.begin());capture.refused=false;capture.since=SDL_GetTicks64();
    };
    switch(event.type) {
    case SDL_KEYDOWN: {
        if(event.key.repeat)return true;
        const auto key=event.key.keysym.scancode;
        if(key==SDL_SCANCODE_UNKNOWN)return true;
        if(key==SDL_SCANCODE_ESCAPE){capture.queue.clear();return true;}
        if(key==SDL_SCANCODE_F5 || key==SDL_SCANCODE_F6 || key==SDL_SCANCODE_F7 || key==SDL_SCANCODE_F8 ||
           key==SDL_SCANCODE_F11){capture.refused=true;return true;}
        bind([&](input::Bindings& b,input::Action a){input::assign_key(b,a,int(key));});
        return true;
    }
    case SDL_CONTROLLERBUTTONDOWN:
        bind([&](input::Bindings& b,input::Action a){input::assign_pad(b,a,input::button(uint8_t(event.cbutton.button)));});
        capture.release=true;
        return true;
    case SDL_CONTROLLERAXISMOTION: {
        const auto axis=event.caxis.axis;const int value=event.caxis.value;
        if(axis>=input::pad_axis::Count)return true;
        if(std::abs(value)<8000)capture.axis_rest[axis]=true;
        else if(std::abs(value)>24000 && capture.axis_rest[axis]) {
            capture.axis_rest[axis]=false;
            bind([&](input::Bindings& b,input::Action a){input::assign_pad(b,a,input::axis(uint8_t(axis),value<0?-1:1));});
            capture.release=true;
        }
        return true;
    }
    case SDL_KEYUP: case SDL_CONTROLLERBUTTONUP: case SDL_TEXTINPUT: case SDL_TEXTEDITING: return true;
    default: return false;
    }
}
std::string capture_prompt() {
    if(capture.queue.empty())return {};
    auto prompt=label("controls_capture");
    if(const auto at=prompt.find("{name}");at!=std::string::npos)prompt.replace(at,6,capture.name);
    return "<div class='ctl-capture'><div class='ctl-capture-box'><div class='ctl-capture-title'>"+prompt+"</div>"
        "<p>"+label(capture.refused?"controls_reserved":"controls_capture_note")+"</p>"+button("controls-cancel",label("controls_cancel"))+"</div></div>";
}
// The Controls page body: the controller found, the functions to rebind, the fixed
// shortcuts and restore.
bool touch_supported();
// settings_row's note for a row that needs no line under it.
constexpr const char* kNoNote="-";
std::string settings_row(const std::string& key,const std::string& choices,const std::string& more={},const std::string& note={});
std::string settings_choice(const std::string& key,const std::string& prefix,std::initializer_list<const char*> modes,const std::string& current,bool disabled=false,const std::string& more={});
// Under a row the running renderer cannot honour (settings::renderer_features).
std::string renderer_note(){return "<p class='set-note'>"+label("settings_renderer_unsupported")+"</p>";}
std::string controls_page() {
    std::string body;
    if(touch_supported()) {
        body+=settings_row("settings_touch_opacity",
            "<input id='touch-opacity' type='range' min='0' max='100' step='1' value='"+std::to_string(settings::touch_opacity())+"'/>"
            "<span id='touch-opacity-value'>"+std::to_string(settings::touch_opacity())+"%</span>",
            // At 0% the controls still work but nothing shows where they are.
            "<p id='touch-opacity-hidden' class='set-warn' style='display:"+std::string(settings::touch_opacity()==0?"block":"none")+";'>"+
                label("settings_touch_opacity_hidden")+"</p>","settings_touch_opacity_note");
        body+=settings_row("settings_touch_layout",button("touch-layout-open",label("settings_touch_layout_open")));
    }
#if !defined(__ANDROID__) && !defined(__SWITCH__) && !defined(__vita__)
    // The mouse on the original's screens (mouse.hpp); our pages take it either way.
    body+=settings_choice("settings_mouse","mouse",{"on","off"},settings::mouse_controls()?"on":"off");
#endif
    const auto pad_name=srw64_pad_name();
    auto found=pad_name.empty()?label("controls_no_pad"):label("controls_detected");
    if(const auto at=found.find("{name}");at!=std::string::npos)found.replace(at,6,escape(pad_name));
    body+="<p class='ctl-found'>"+found+"</p><p>"+label("controls_keyboard_note")+"</p>";
    body+="<p>"+label("controls_list_note")+"</p><div class='ctl-head'><span class='n'></span><span class='k'>"+label("controls_keyboard")+"</span><span class='k'>"+label("controls_controller")+"</span></div>";
    const auto keys=prompt_context(false),pads=prompt_context(true);
    for(const auto& row:control_rows) {
        // The row's own action, as a token the prompts know.
        const std::string token=std::string("{")+[&]{for(const auto& t:text::action_tokens)if(t.count==1 && t.members[0]==row.action)return std::string(t.token);return std::string();}()+"}";
        body+="<button id='controls-bind:"+std::string(row.id)+"' class='nav ctl-row'><span class='n'>"+label(std::string("controls_row_")+row.id)+"</span>"
            "<span class='k'>"+escape(text::expand_prompts(token,keys))+"</span><span class='k'>"+escape(text::expand_prompts(token,pads))+"</span></button>";
    }
    body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label("controls_fixed")+"</div><div class='set-seg'>"+
        button("controls-reset",label("controls_reset"))+"</div></div><p>"+escape(text::expand_prompts(localization::catalog().ui("controls_fixed_list"),prompt_context(false)))+"</p></div>";
    return body;
}
// The セーブ page (save_store.hpp): autosave choices, the card written for every emulator,
// and the slots of the emulator files in saves/import to take in as extended slots. The
// folder is read when the page is first built and on 再読み込み; a slot whose checksum
// differs needs a second press, which imports it with the sum redone.
nlohmann::json save_candidates;
bool save_candidates_read{};
std::string save_message,save_message_seen,save_force;
#ifdef __ANDROID__
bool android_export_saves(const std::string& folder);
int android_export_status(const char* method);
std::string android_export_location(const char* method);
bool android_call(const char* method);
// The player's folder (PlayerFolder.java), as the settings show it: Documents/Marchwind64,
// or empty while the player has not chosen one.
std::string android_player_folder(){return android_export_location("playerFolder");}
bool save_export_pending=false;
bool hd_import_confirm=false;   // the About page's Import HD Pack, pressed once
void save_export_poll() {
    if(!save_export_pending)return;
    const int status=android_export_status("saveExportStatus");
    if(status==1)return;
    save_export_pending=false;
    save_message=localization::catalog().ui(status==2?"settings_save_export_saved":status==3?"settings_save_export_cancelled":"settings_save_export_failed");
    if(status==2)if(const auto at=save_message.find("{path}");at!=std::string::npos)
        save_message.replace(at,6,android_export_location("saveExportLocation"));
}
#endif
std::string with_number(const std::string& key,unsigned n) {
    auto text=localization::catalog().ui(key);
    if(const auto at=text.find("{n}");at!=std::string::npos)text.replace(at,3,std::to_string(n));
    return escape(text);
}
std::string saves_page() {
    if(!save_store::enabled())return "<p>"+label("settings_saves_off")+"</p>";
    const auto choices=save_store::settings();
    std::string body=settings_choice("settings_autosave","autosave",{"on","off"},choices.autosave?"on":"off",false);
    std::string intermission,turn;
    for(const unsigned n:{1u,3u,5u,10u}) {
        intermission+=button("autosave-intermission:"+std::to_string(n),std::to_string(n),n==choices.intermission,!choices.autosave);
        turn+=button("autosave-turn:"+std::to_string(n),std::to_string(n),n==choices.turn,!choices.autosave);
    }
    body+=settings_row("settings_autosave_intermission",intermission)+settings_row("settings_autosave_turn",turn);
    const auto folder=save_store::library_directory();
#ifdef __ANDROID__
    // Saves, import/export and reports live in the player's folder once there is one; the
    // game's own copy stays private (PlayerFolder.java).
    const auto shown=android_player_folder();
    body+=settings_row("settings_save_folder",shown.empty()?button("save-folder-choose",label("settings_save_folder_choose")):
        button("save-folder-open",label("settings_browse_open"))+button("save-folder-choose",label("settings_save_folder_change")),
        "<p class='set-path'>"+(shown.empty()?label("settings_save_folder_none"):escape(shown))+"</p>");
    body+=settings_row("settings_save_export",button("save-export",label("settings_save_export_button"),false,save_export_pending),
        shown.empty()?std::string():"<p class='set-path'>"+escape(shown+"/export")+"</p>",shown.empty()?"settings_save_export_note_android":"settings_save_export_note");
#else
    body+=settings_row("settings_save_export",button("save-export",label("settings_save_export_button")),"<p class='set-path'>"+escape((folder/"export").string())+"</p>");
#endif
    if(!save_candidates_read){save_candidates=save_store::import_candidates();save_candidates_read=true;}
#ifdef __ANDROID__
    const auto import_shown=shown.empty()?label("settings_save_import_no_folder"):escape(shown+"/import");
#else
    const auto import_shown=escape((folder/"import").string());
#endif
    body+=settings_row("settings_save_import",button("save-import-refresh",label("settings_save_import_refresh")),"<p class='set-path'>"+import_shown+"</p>");
    for(const auto& file:save_candidates) {
        const auto name=file.value("file",std::string());
        std::string slots;
        if(file.value("unknown",false))slots="<span class='set-note'>"+label("settings_save_import_unknown")+"</span>";
        else for(unsigned i=0;i<file.at("slots").size();++i) {
            const auto& slot=file.at("slots")[i];
            if(!slot.value("used",false))continue;
            const auto id="save-import:"+std::to_string(i)+":"+name;
            const auto key=slot.value("intact",false)?"settings_save_import_slot":save_force==id?"settings_save_import_confirm":"settings_save_import_damaged";
            slots+=button(id,with_number(key,i+1));
        }
        body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+escape(name)+" <span class='set-note'>"+escape(file.value("format",std::string()))+"</span></div><div class='set-seg'>"+slots+"</div></div></div>";
    }
    if(!save_message.empty())body+="<p id='save-message' class='set-message'>"+escape(save_message)+"</p>";
    return body;
}
// The Cheats page (docs/gameplay/cheats.md): the switches, three rows of choices, then
// each pilot's level behind a row that opens the list; levels change only while the インターミッション
// menu is up.
bool cheat_levels_open=false;
std::string cheats_page() {
    std::string body="<p>"+label("cheats_note")+"</p>";
    for(const auto& entry:cheats::catalog)if(cheats::toggle(entry.bit))
        body+=button("cheat:"+std::string(entry.id),"<span class='set-name'>"+label("cheat_"+std::string(entry.id))+"</span><span class='switch'><span></span></span>",settings::cheats()&entry.bit,false,"set-toggle nav");
    // Enemies' and recruits' base level: three choices (docs/gameplay/cheats.md §6).
    const unsigned on=settings::cheats();
    body+=settings_choice("cheat_level_base","cheat-level-base",{"original","party","curve"},on&cheats::level_curve?"curve":on&cheats::level_party?"party":"original");
    // A battle's EXP and kill money, each its own multiplier (issue #14), and the player's
    // morale cap (§8, §9). Choices are halves: 3 is ×1.5.
    const auto times=[](unsigned halves){return halves==3?std::string("x1.5"):"x"+std::to_string(halves/2);};
    body+=settings_choice("cheat_exp","cheat-exp",{"x1","x1.5","x2","x3","x5","x10"},times(cheats::exp_halves(on)));
    body+=settings_choice("cheat_money","cheat-money",{"x1","x1.5","x2","x3","x5","x10"},times(cheats::money_halves(on)));
    body+=settings_choice("cheat_morale_cap","cheat-morale-cap",{"150","200","300","999"},std::to_string(cheats::morale_cap(on)));
    body+=settings_row("cheat_levels",button("cheat-levels",label(cheat_levels_open?"cheat_levels_close":"cheat_levels_open"),cheat_levels_open));
    if(!cheat_levels_open)return body;
    const auto pilots=cheats::pilots();
    if(pilots.empty())return body+"<p>"+label("cheat_levels_away")+"</p>";
    for(const auto& pilot:pilots) {
        std::string steps;
        unsigned slot=0;   // ids stay unique where two steps reach the same level
        const auto step=[&](int to,const std::string& text){
            const unsigned level=unsigned(std::clamp(to,1,99));
            steps+=button("cheat-level:"+std::to_string(pilot.index)+":"+std::to_string(level)+":"+std::to_string(slot++),text,false,level==pilot.level);
        };
        step(1,"1");step(int(pilot.level)-10,"-10");step(int(pilot.level)-1,"-1");step(int(pilot.level)+1,"+1");step(int(pilot.level)+10,"+10");step(99,"99");
        body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+escape(pilot.name)+" <span class='set-note'>Lv "+std::to_string(pilot.level)+"</span></div><div class='set-seg'>"+steps+"</div></div></div>";
    }
    return body;
}
bool touch_active();
// The Steam Deck and Android: full screen, no window, no file manager to open a folder in.
bool handheld() {
#ifdef __ANDROID__
    return true;
#else
    return on_steam_deck();
#endif
}
#ifdef __ANDROID__
// Java publishes app-owned downloads (Android 10+) or uses SAF (Android 9).
bool android_export_file(const char* name,const std::string& folder) {
    auto* env=static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity=static_cast<jobject>(SDL_AndroidGetActivity());
    if(!env || !activity)return false;
    const jclass type=env->GetObjectClass(activity);
    const jmethodID method=env->GetMethodID(type,name,"(Ljava/lang/String;)Z");
    bool opened=false;
    if(method) {
        const jstring path=env->NewStringUTF(folder.c_str());
        opened=env->CallBooleanMethod(activity,method,path);
        env->DeleteLocalRef(path);
    }
    if(env->ExceptionCheck()){env->ExceptionClear();opened=false;}
    env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
    return opened;
}
bool android_export_saves(const std::string& folder) {return android_export_file("exportSaves",folder);}
int android_export_status(const char* name) {
    auto* env=static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity=static_cast<jobject>(SDL_AndroidGetActivity());
    if(!env || !activity)return 4;
    const jclass type=env->GetObjectClass(activity);
    const jmethodID method=env->GetMethodID(type,name,"()I");
    int status=method?env->CallIntMethod(activity,method):4;
    if(env->ExceptionCheck()){env->ExceptionClear();status=4;}
    env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
    return status;
}
bool android_call(const char* name) {
    auto* env=static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity=static_cast<jobject>(SDL_AndroidGetActivity());
    if(!env || !activity)return false;
    const jclass type=env->GetObjectClass(activity);
    const jmethodID method=env->GetMethodID(type,name,"()Z");
    bool done=method && env->CallBooleanMethod(activity,method);
    if(env->ExceptionCheck()){env->ExceptionClear();done=false;}
    env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
    return done;
}
std::string android_export_location(const char* name) {
    auto* env=static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity=static_cast<jobject>(SDL_AndroidGetActivity());
    if(!env || !activity)return {};
    const jclass type=env->GetObjectClass(activity);
    const jmethodID method=env->GetMethodID(type,name,"()Ljava/lang/String;");
    auto value=method?static_cast<jstring>(env->CallObjectMethod(activity,method)):nullptr;
    std::string location;
    if(env->ExceptionCheck())env->ExceptionClear();
    else if(value) {
        if(const char* text=env->GetStringUTFChars(value,nullptr)) {
            location=text;env->ReleaseStringUTFChars(value,text);
        }
    }
    if(value)env->DeleteLocalRef(value);
    env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
    return location;
}
// SRW64Activity.openUserFolder: the Files app at a folder of the data folder.
bool open_folder(const std::string& path) {
    auto* env=static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity=static_cast<jobject>(SDL_AndroidGetActivity());
    if(!env || !activity)return false;
    const jclass type=env->GetObjectClass(activity);
    const jmethodID method=env->GetMethodID(type,"openUserFolder","(Ljava/lang/String;)Z");
    bool opened=false;
    if(method) {
        const jstring text=env->NewStringUTF(path.c_str());
        opened=env->CallBooleanMethod(activity,method,text);
        env->DeleteLocalRef(text);
    }
    if(env->ExceptionCheck()){env->ExceptionClear();opened=false;}
    env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
    return opened;
}
bool can_open_folder(){return true;}
#else
bool open_folder(const std::string& path){return SDL_OpenURL(("file://"+path).c_str())==0;}
bool can_open_folder(){return !handheld() && !touch_active();}
#endif
// Bezel and filter (docs/native/bezels-and-filters.md): a picker inside the General page
// that walks the player's folder and RetroArch's, one level at a time.
std::string browse_kind;            // "bezel", "filter" or empty while closed
std::filesystem::path browse_dir;   // empty: the list of starting folders
std::string browser() {
    const bool bezels=browse_kind=="bezel";
    const auto roots=bezels?settings::bezel_roots():settings::filter_roots();
    const auto current=bezels?settings::bezel():settings::filter();
    const auto row=[](const std::string& id,const std::string& text,bool on=false){return button(id,"<span class='set-name'>"+text+"</span>",on,false,"set-toggle nav");};
    std::string out;
    if(browse_dir.empty()) {
        for(const auto& root:roots) {
            const char* key=root.kind==settings::LookFolder::builtin?"settings_browse_builtin":root.kind==settings::LookFolder::mine?
                (bezels?"settings_bezel_mine":"settings_filter_mine"):"settings_browse_retroarch";
            auto shown=root.path.string();
#ifdef __ANDROID__
            // The player's own: the player's folder's copy (PlayerFolder.java mirrors it in).
            if(root.kind==settings::LookFolder::mine)if(const auto mine=android_player_folder();!mine.empty())shown=mine+"/"+root.path.filename().string();
#endif
            out+=row("browse-dir:"+root.path.string(),label(key)+" <span class='set-note'>"+escape(shown)+"</span>");
            // The player's folder opens in the file manager, where there is one to open: on
            // Android the Files app, through the app's UserFilesProvider.
            if(root.kind==settings::LookFolder::mine && can_open_folder())
                out+=row("open-folder:"+root.path.string(),label("settings_browse_open"));
        }
        return out;
    }
    out+=row("browse-up",label("settings_browse_up")+" <span class='set-note'>"+escape(browse_dir.string())+"</span>");
    std::vector<std::filesystem::path> folders,files;
    std::error_code error;
    for(std::filesystem::directory_iterator entry(browse_dir,error),end;!error && entry!=end;entry.increment(error)) {
        const auto& path=entry->path();
        auto extension=path.extension().string();
        std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
        if(entry->is_directory(error))folders.push_back(path);
        else if(bezels?(extension==".png" || extension==".cfg"):extension==".slangp")files.push_back(path);
    }
    std::sort(folders.begin(),folders.end());std::sort(files.begin(),files.end());
    for(const auto& folder:folders)out+=row("browse-dir:"+folder.string(),escape(folder.filename().string())+"/");
    for(const auto& file:files)out+=row("browse-pick:"+file.string(),escape(file.stem().string()),file.string()==current);
    if(folders.empty() && files.empty())out+="<p>"+label("settings_browse_empty")+"</p>";
    return out;
}
// The General page's bezel and filter rows.
std::string look_rows() {
    std::string body;
    const bool square=!settings::wide_picture();
    const auto bezel=settings::bezel();
    body+=settings_row("settings_bezel",button("bezel-off",label("settings_look_off"),bezel.empty(),!square)+
        button("browse:bezel",bezel.empty()?label("settings_look_choose"):escape(std::filesystem::path(bezel).stem().string()),!bezel.empty(),!square),
        square && browse_kind=="bezel"?browser():std::string());
    const auto status=post_filter::status();
    const auto filter=settings::filter();
    std::string more;
    if(!settings::renderer_features().filters)more+=renderer_note();
    else if(!status.available)more+="<p class='set-note'>"+label("settings_filter_unavailable")+"</p>";
    else if(status.loading)more+="<p class='set-note'>"+label("settings_filter_loading")+"</p>";
    else if(!status.error.empty())more+="<p class='set-note'>"+label("settings_filter_error")+" "+escape(status.error.substr(0,status.error.find('\n')).substr(0,200))+"</p>";
    if(status.available && browse_kind=="filter")more+=browser();
    body+=settings_row("settings_filter",button("filter-off",label("settings_look_off"),filter.empty(),!status.available)+
        button("browse:filter",filter.empty()?label("settings_look_choose"):escape(std::filesystem::path(filter).stem().string()),!filter.empty(),!status.available),more);
    std::string scales;
    for(const unsigned n:{1u,2u,4u,0u})
        scales+=button("filter-scale:"+std::to_string(n),label("settings_filter_scale_"+std::to_string(n)),settings::filter_scale()==n,!status.available || filter.empty());
    body+=settings_row("settings_filter_scale",scales);
    return body;
}
std::string look_stamp() {
    const auto status=post_filter::status();
    return settings::bezel()+"|"+settings::filter()+"|"+std::to_string(settings::filter_scale())+"|"+browse_kind+"|"+browse_dir.string()+"|"+
        std::to_string(status.available)+std::to_string(status.loading)+status.preset+status.error;
}
// The bezel under every other document while the picture is 4:3 and one is chosen.
Rml::ElementDocument* bezel_doc=nullptr;
std::string bezel_shown;
void bezel_sync() {
    const auto chosen=settings::bezel();
    const bool on=!chosen.empty() && !settings::wide_picture();
    const auto next=on?chosen+"|"+frame_stamp():std::string();
    if(next!=bezel_shown) {
        bezel_shown=next;
        if(bezel_doc){bezel_doc->Close();bezel_doc=nullptr;}
        if(on)try {
            struct Seen {std::string file;int w,h;bezel::Hole hole;};
            static std::map<std::string,Seen> seen;
            auto found=seen.find(chosen);
            if(found==seen.end()) {
                const auto file=bezel::image_of(chosen);
                if(file.empty())throw std::runtime_error("no overlay image in "+chosen);
                const auto rgba=presentation::load_rgba(file);
                found=seen.emplace(chosen,Seen{file.string(),rgba.width,rgba.height,bezel::find_hole(rgba.pixels.data(),rgba.width,rgba.height)}).first;
            }
            const auto& b=found->second;
            const float u=frame::scale(float(pixels_w),float(pixels_h)),pw=frame::width(float(pixels_w),float(pixels_h))*u,ph=frame::kHeight*u;
            const auto r=bezel::place(b.w,b.h,b.hole,{(pixels_w-pw)/2,(pixels_h-ph)/2,pw,ph},float(pixels_w),float(pixels_h));
            const auto px=[](float v){return std::to_string(int(std::lround(v)))+"px";};
            bezel_doc=document("<img src='"+escape(image(b.file))+"' style='position:absolute; left:"+px(r.x)+"; top:"+px(r.y)+"; width:"+px(r.w)+"; height:"+px(r.h)+";'/>",false,true);
        } catch(const std::exception& error) {
            fprintf(stderr,"SRW64_BEZEL error=%s\n",error.what());
        }
    }
    if(bezel_doc)bezel_doc->PushToBack();
}
std::string cheats_stamp() {
    std::string stamp=std::to_string(settings::cheats())+(cheat_levels_open?"+":"-");
    if(!cheat_levels_open)return stamp;
    for(const auto& pilot:cheats::pilots())stamp+=","+std::to_string(pilot.index)+":"+std::to_string(pilot.level)+pilot.name;
    return stamp;
}
// One setting: its name with its choices beside it, and its note on a line of its own.
// RmlUi breaks lines only at spaces, so a Chinese or Japanese note needs the whole
// width (test_settings_window.py checks that each fits the smallest window).
// note: another key for the line under the name than key_note.
std::string settings_row(const std::string& key,const std::string& choices,const std::string& more,const std::string& note) {
    const std::string line=note==kNoNote?std::string():"<p>"+label(note.empty()?key+"_note":note)+"</p>";
    return "<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label(key)+"</div><div class='set-seg'>"+choices+"</div></div>"+line+more+"</div>";
}
// A setting with one button per mode: ids prefix:mode, labels key_mode.
std::string settings_choice(const std::string& key,const std::string& prefix,std::initializer_list<const char*> modes,const std::string& current,bool disabled,const std::string& more) {
    std::string choices;
    for(const std::string mode:modes)choices+=button(prefix+":"+mode,label(key+"_"+mode),mode==current,disabled);
    return settings_row(key,choices,more);
}
// The button a row offers first: its selected one, else its first enabled one.
Rml::Element* settings_choice_of(Rml::Element* row) {
    if(row->GetTagName()=="button" || row->GetTagName()=="input")return row->HasAttribute("disabled")?nullptr:row;
    Rml::ElementList buttons;row->QuerySelectorAll(buttons,"button, input[type=range]");
    for(auto* b:buttons)if(b->IsClassSet("on") && !b->HasAttribute("disabled"))return b;
    for(auto* b:buttons)if(!b->HasAttribute("disabled"))return b;
    return nullptr;
}
// The rows keys and the controller move between: the tab bar, then every setting.
Rml::ElementList settings_rows() {
    Rml::ElementList rows;settings_doc->QuerySelectorAll(rows,".nav");
    std::erase_if(rows,[](Rml::Element* row){return !settings_choice_of(row);});
    return rows;
}
void settings_focus_row(Rml::Element* row,int direction) {
    auto* choice=settings_choice_of(row);if(!choice)return;
    choice->Focus();
    // Moving up onto a group's first row brings its heading into view too.
    if(auto* heading=row->GetPreviousSibling();direction<0 && heading && heading->GetTagName()=="h2")
        heading->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
    row->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
}
// The page's first setting, or the tab bar on a page with nothing to choose.
void settings_focus_first() {
    const auto rows=settings_rows();
    // Row 0 is the tab bar, except in the DLC view, which has none.
    if(!rows.empty())settings_focus_row(rows[rows.size()>1 && rows[1]->GetId()!="quit-ask"?1:0],0);
}
// Installed campaigns, read once: they do not change while the game runs.
const std::vector<srw64::mods::Package>& installed_mods();
// The campaigns offered: the one in each active package's campaign/campaign.json (played
// under the package's id and version), then the legacy campaigns folders for ids no
// package holds. Read again whenever the packages change.
const std::vector<campaign_library::Entry>& installed_campaigns() {
    static std::vector<campaign_library::Entry> entries;
    static unsigned read_at{};
    if(const unsigned now=mod_revision.load();now!=read_at) {
        entries.clear();
        std::set<std::string> seen;
        for(const auto& p:installed_mods()) {
            if(!p.active || !p.contents.campaign || !p.manifest)continue;
            auto entry=campaign_library::read(p.folder/"campaign"/"campaign.json");
            if(!entry)continue;
            entry->id=p.id();
            entry->version=srw64::mods::version_text(p.manifest->version);
            if(entry->author.empty())for(const auto& author:p.manifest->authors)entry->author+=(entry->author.empty()?"":", ")+author;
            if(seen.insert(entry->id).second)entries.push_back(std::move(*entry));
        }
        for(auto& entry:campaign_library::list())if(seen.insert(entry.id).second)entries.push_back(std::move(entry));
        read_at=now;
    }
    return entries;
}
// A campaign is entered or left on the title's ring menu only, where nothing unsaved is
// lost and a stage can be loaded (mini_stage::load_file).
bool on_title(){return intro::title_major()==3;}
// The title waiting for START or on its ring: where a viewer battle starts and comes back to.
bool viewer_title(){const auto major=intro::title_major();return major==2 || major==3;}
// The MOD manager (docs/design/custom-campaign.md §8): additional scenarios, art, dialogue
// and languages, music and voices, one page each, in the settings window's frame.
std::string mod_campaigns_page() {
    const auto locale=localization::catalog().locale;
    const bool switchable=campaign_switch::available() && on_title();
    std::string body=wrap_label("dlc_note");
    const auto current=campaign::info();
    if(current)
        body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label("mod_playing")+" "+escape(campaign_library::text(current->name,locale))+
            "</div><div class='set-seg'>"+button("dlc-leave",label("dlc_leave"),false,!switchable)+"</div></div></div>";
    const auto& entries=installed_campaigns();
    if(entries.empty())body+=wrap_label("dlc_empty");
    for(size_t i=0;i<entries.size();++i) {
        const auto& entry=entries[i];
        const bool playing=current && current->id==entry.id;
        std::string meta=with_number("dlc_stages",unsigned(entry.stages));
        if(!entry.version.empty())meta+="  ·  v"+escape(entry.version);
        if(!entry.author.empty())meta+="  ·  "+escape(entry.author);
        // Asked each time the page is drawn: the list is read when the packages change, and
        // a campaign gets its first save while it is played.
        meta+="  ·  "+label(campaign_library::has_saves(entry.id)?"dlc_saves":"dlc_new");
        body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+escape(campaign_library::text(entry.name,locale))+"</div><div class='set-seg'>"+
            button("dlc-enter:"+std::to_string(i),label(playing?"mod_current":"dlc_enter"),false,playing || !switchable)+"</div></div>";
        if(const auto description=campaign_library::text(entry.description,locale);!description.empty())body+=wrap_paragraph(description);
        body+="<p class='dlc-meta'>"+meta+"</p></div>";
    }
    if(!switchable && campaign_switch::available())body+=wrap_label("mod_title_only","dlc-meta");
    return body;
}
std::string mod_art_page() {
    std::string body=settings_choice("settings_images","images",{"original","hd"},presentation::image_mode.requested()?"hd":"original",!presentation::image_mode.enabled());
    const std::string place=srw64::hd_pack::source().place;
    if(!place.empty())body+=wrap_label("mod_art_installed")+"<p class='set-path'>"+escape(place)+"</p>";
    else body+=wrap_label("mod_art_missing");
    return body+wrap_label("mod_art_note","dlc-meta");
}
// The game's own version, for the packages' "game" requirement.
srw64::mods::Version game_version() {
    static const auto v=[]{
        const auto parsed=srw64::mods::leading_version(SRW64_VERSION).value_or(srw64::mods::Version{});
        srw64::mods::set_game_version(parsed);   // for the game thread's readers (music.cpp)
        return parsed;
    }();
    return v;
}
const std::vector<srw64::mods::Package>& installed_mods() {
    if(const unsigned now=mod_revision.load();now!=mod_list_revision){mod_list=srw64::mods::installed(game_version());mod_list_revision=now;}
    return mod_list;
}
// A label with {name}-style marks filled in.
std::string filled(const char* key,std::initializer_list<std::pair<const char*,std::string>> values) {
    auto text=localization::catalog().ui(key);
    for(const auto& [mark,value]:values)
        for(auto at=text.find(mark);at!=std::string::npos;at=text.find(mark,at+value.size()))text.replace(at,std::strlen(mark),value);
    return text;
}
std::string mod_problem_text(const srw64::mods::Problem& p) {
    static const std::set<std::string> manifest_codes{"manifest","field","schema","id","version","name","description","authors","license","requires","optional","conflicts"};
    static const std::set<std::string> archive_codes{"open","archive","archive_size","archive_path"};
    const std::string code=manifest_codes.contains(p.code)?"manifest":archive_codes.contains(p.code)?"archive":p.code;
    const auto key="mod_error_"+code;
    if(!localization::catalog().ui_labels().contains(key))return filled("mod_error_other",{{"{detail}",p.code+" "+p.detail}});
    return filled(key.c_str(),{{"{detail}",p.detail.empty()?p.code:p.detail}});
}
std::string mod_contents_text(const srw64::mods::Contents& c) {
    std::vector<std::string> parts;
    const auto add=[&](unsigned n,const char* key){if(n)parts.push_back(filled(key,{{"{n}",std::to_string(n)}}));};
    add(c.music,"mod_has_music");add(c.voices,"mod_has_voices");add(c.art,"mod_has_art");add(c.dialogue,"mod_has_dialogue");add(c.data,"mod_has_data");
    if(!c.languages.empty()) {
        std::string list;
        for(const auto& locale:c.languages)list+=(list.empty()?"":", ")+locale;
        parts.push_back(filled("mod_has_languages",{{"{list}",list}}));
    }
    for(const auto& [flag,key]:{std::pair{c.campaign,"mod_has_campaign"},std::pair{c.challenge,"mod_has_challenge"},std::pair{c.story,"mod_has_story"},std::pair{c.rules,"mod_has_rules"},std::pair{c.names,"mod_has_names"}})
        if(flag)parts.push_back(localization::catalog().ui(key));
    std::string out;
    for(const auto& part:parts)out+=(out.empty()?"":"  ·  ")+part;
    return out.empty()?localization::catalog().ui("mod_has_nothing"):out;
}
// The installed packages, the one that wins on top (docs/design/mod-packages.md §3).
#ifdef __ANDROID__
// The MOD page's "Install from file" (SRW64Activity.pickMod): the picker is open, or the
// file is still being copied into the private mods/.
bool mod_pick_pending=false;
void mod_inbox_sync();
#endif
std::string mod_installed_page() {
    const auto locale=localization::catalog().locale;
#ifdef __ANDROID__
    // No drag and drop: the package comes through the system picker, or through the
    // player's folder's mods/ (PlayerFolder.java mods), read again on opening this page
    // and on the refresh button.
    const auto shown=android_player_folder();
    std::string body="<p>"+escape(shown.empty()?localization::catalog().ui("mod_install_note_android_none"):filled("mod_install_note_android",{{"{folder}",shown+"/mods"}}))+"</p>";
    body+=settings_row("mod_pick_row",button("mod-pick",label("mod_pick"),false,mod_pick_pending)+(shown.empty()?std::string():button("mod-refresh",label("mod_refresh"))+button("mod-inbox-open",label("mod_folder_open"))),
        shown.empty()?std::string():"<p class='set-path'>"+escape(shown+"/mods")+"</p>",shown.empty()?"mod_pick_row_note_none":"mod_pick_row_note");
#elif defined(__SWITCH__)
    // No drag and drop and no file manager: the package goes on the SD card (a card reader
    // or FTP), and opening this page installs it.
    std::string body="<p>"+escape(filled("mod_install_note_switch",{{"{folder}",srw64::mods::directory().string()}}))+"</p>";
#else
    std::string body=wrap_label("mod_install_note");
    if(!srw64::mods::directory().empty())body+=settings_row("mod_folder_row",button("mod-folder",label("mod_folder_open")),"<p class='set-path'>"+escape(srw64::mods::directory().string())+"</p>");
#endif
    if(mod_installing)body+="<p class='dlc-meta'>"+label("mod_installing")+"</p>";
    const auto& list=installed_mods();
    // Package files placed in the folder that did not install (still there, tried again), each
    // with a removal asked twice: on a phone the inbox moved it into the private folder, which
    // only the system's file manager reaches (Seeker, 2026-11-20).
    unsigned failed=0;
    for(const auto& r:srw64::mods::loose_results())if(!r.result.ok) {
        const auto file=r.file.filename().string();
        body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+escape(file)+"</div><div class='set-seg'>"+
            button("mod-remove-file:"+std::to_string(failed++),label(mod_remove_pending=="file:"+file?"mod_remove_confirm":"mod_remove"))+"</div></div><p class='dlc-meta'>"+
            escape(filled("mod_install_failed",{{"{reason}",mod_problem_text(r.result.problem)}}))+"</p></div>";
    }
    if(list.empty())body+="<p>"+label("mod_none")+"</p>";
    for(auto it=list.rbegin();it!=list.rend();++it) {
        const auto& p=*it;
        const auto id=p.id();
        std::string name=p.manifest?campaign_library::text(p.manifest->name,locale):id;
        std::string meta;
        if(p.manifest) {
            meta="v"+srw64::mods::version_text(p.manifest->version);
            for(const auto& author:p.manifest->authors)meta+="  ·  "+author;
            if(!p.manifest->license.empty())meta+="  ·  "+p.manifest->license;
        }
        const bool usable=p.manifest.has_value();
        const std::string status=!p.problem.code.empty()?filled("mod_status_problem",{{"{reason}",mod_problem_text(p.problem)}}):
            localization::catalog().ui(p.active?"mod_status_on":"mod_status_off");
        body+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+escape(name)+"</div><div class='set-seg'>"+
            button("mod-toggle:"+id,label(p.enabled?"mod_turn_off":"mod_turn_on"),false,!usable)+
            button("mod-remove:"+id,label(mod_remove_pending==id?"mod_remove_confirm":"mod_remove"))+"</div></div>";
        if(p.manifest)if(const auto description=campaign_library::text(p.manifest->description,locale);!description.empty())body+=wrap_paragraph(description);
        body+="<p class='dlc-meta'>"+escape(meta.empty()?id:meta+"  ·  "+id)+"</p>";
        body+="<p class='dlc-meta'>"+escape(mod_contents_text(p.contents))+"</p>";
        body+="<p class='dlc-meta'>"+escape(status)+"</p>";
        // The seed of the game being played, to pass on or play again.
        if(const auto game=randomizer::game();game && p.active && p.contents.rules) {
            char seed[16];std::snprintf(seed,sizeof seed,"%08u",game->seed);
            body+="<p class='dlc-meta'>"+escape(filled("random_current",{{"{seed}",seed}}))+"</p>";
        }
        body+="</div>";
    }
    // What of a package takes effect in this version, and what is only installed and kept.
    if(!list.empty())body+=wrap_label("mod_not_applied","dlc-meta");
    return body;
}
// A package dropped on the window or chosen: installed on its own thread, then announced.
bool mod_package_path(const std::filesystem::path& path) {
    std::error_code error;
    if(std::filesystem::is_directory(path,error))return std::filesystem::is_regular_file(path/"mod.json",error);
    auto ext=path.extension().string();
    std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return char(std::tolower(c));});
    return ext==srw64::mods::package_extension || ext==".zip";
}
void mod_install(const std::filesystem::path& path) {
    if(mod_installing.exchange(true)){notices::post("mod",localization::catalog().ui("mod_install_busy"));return;}
    ++mod_revision;
    std::thread([path]{
        const auto result=srw64::mods::install(path);
        std::string text;
        if(!result.ok)text=filled("mod_install_failed",{{"{reason}",mod_problem_text(result.problem)}});
        else if(result.replaced)text=filled("mod_updated",{{"{id}",result.id},{"{old}",srw64::mods::version_text(*result.replaced)},{"{version}",srw64::mods::version_text(result.version)}});
        else text=filled("mod_installed",{{"{id}",result.id},{"{version}",srw64::mods::version_text(result.version)}});
        // The reading languages are set at start-up (docs/design/mod-language-packs.md).
        const auto kept=[&]{std::error_code e;const auto folder=srw64::mods::directory()/result.id;
            return std::filesystem::is_directory(folder,e)?folder:srw64::mods::directory()/(result.id+srw64::mods::package_extension);};
        if(result.ok && !srw64::mods::summarize(*srw64::mods::open_files(kept())).languages.empty())
            text+=" "+localization::catalog().ui("mod_language_restart");
        notices::post("mod",text);
        mod_installing=false;
        ++mod_revision;
    }).detach();
}
#ifdef __ANDROID__
// The player's folder's mods/ into the private one (SRW64Activity.syncMods), then the
// listing installs what arrived (mod_library place_loose); a notice per package that
// installed. The window thread, on opening the page and on its refresh button.
void mod_inbox_sync() {
    android_call("syncMods");
    ++mod_revision;
    installed_mods();
    for(const auto& r:srw64::mods::loose_results())if(r.result.ok) {
        const auto& result=r.result;
        notices::post("mod",result.replaced?filled("mod_updated",{{"{id}",result.id},{"{old}",srw64::mods::version_text(*result.replaced)},{"{version}",srw64::mods::version_text(result.version)}}):
            filled("mod_installed",{{"{id}",result.id},{"{version}",srw64::mods::version_text(result.version)}}));
    }
}
// Every frame while a pick is pending: once the file is in the private mods/, the listing
// installs it as a loose package.
void mod_pick_poll() {
    if(!mod_pick_pending)return;
    const int status=android_export_status("modPickStatus");
    if(status==1)return;
    mod_pick_pending=false;
    if(status==4)notices::post("mod",localization::catalog().ui("mod_pick_failed"));
    if(status==2)mod_inbox_sync();
    else ++mod_revision;   // the button comes back
}
#endif
void open_page(const std::string& url);
// The packages folder in the system's file manager, created first.
void mod_open_folder() {
    const auto folder=srw64::mods::directory();
    if(folder.empty())return;
    std::error_code error;
    std::filesystem::create_directories(folder,error);
    std::string url="file://";
    auto text=folder.generic_string();
    if(!text.starts_with("/"))url+="/";
    static const char* hex="0123456789ABCDEF";
    for(const unsigned char c:text) {
        if(std::isalnum(c) || c=='/' || c=='-' || c=='_' || c=='.' || c=='~' || c==':')url+=char(c);
        else{url+='%';url+=hex[c>>4];url+=hex[c&15];}
    }
    open_page(url);
}
std::string mod_dialogue_page() {
    const auto folder=dialogue::text_overrides_dir();
    std::string body=settings_row("mod_dialogue_reload",button("mod-dialogue-reload",label("dialogue_reload")),
        folder.empty()?std::string():"<p class='set-path'>"+escape(folder.string())+"</p>");
    const auto summary=dialogue::text_summary();
    if(summary.contains("locales"))for(const auto& [locale,row]:summary.at("locales").items()) {
        auto line=localization::catalog().ui("mod_dialogue_locale");
        for(const auto& [token,value]:{std::pair{"{l}",localization::display_name(locale)},std::pair{"{n}",std::to_string(row.value("entries",0u))},
                                       std::pair{"{f}",std::to_string(row.value("files",0u))},std::pair{"{k}",std::to_string(row.value("problems",0u))}})
            if(const auto at=line.find(token);at!=std::string::npos)line.replace(at,std::string_view(token).size(),value);
        body+="<p class='dlc-meta'>"+escape(line)+"</p>";
    }
    return body+wrap_label("mod_dialogue_note","dlc-meta");
}
// The update check's words (update_check.hpp) with {version}, {date} and {error} filled in.
std::string update_words(const std::string& key,const update::Status& s) {
    auto text=localization::catalog().ui(key);
    for(const auto& [mark,value]:{std::pair<std::string,std::string>{"{version}",s.latest.version},{"{date}",s.latest.date},{"{error}",s.error}})
        if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),value);
    for(const char* empty:{"（）"," ()"})if(const auto at=text.find(empty);at!=std::string::npos)text.erase(at,std::string(empty).size());
    return escape(text);
}
// The HD pack's words, with {version} (the website's) and {installed}.
std::string update_hd_words(const std::string& key,const update::Status& s) {
    auto text=localization::catalog().ui(key);
    for(const auto& [mark,value]:{std::pair<std::string,std::string>{"{version}",s.hd.latest},{"{installed}",s.hd.version},{"{count}",std::to_string(s.hd.missing)}})
        if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),value);
    return escape(text);
}
// A text update's words (text_update.hpp), with {revision}, {date}, {note} and {error}.
std::string text_update_words(const std::string& key,const text_update::Status& t) {
    auto text=localization::catalog().ui(key);
    const auto style=localization::style(localization::catalog().locale);
    const auto language=style=="zh-Hant"?std::string("tw"):update::site_language(style);
    for(const auto& [mark,value]:{std::pair<std::string,std::string>{"{revision}",t.pack?std::to_string(t.pack->revision):""},
            {"{date}",t.pack?t.pack->date:""},{"{note}",t.pack?text_update::note(*t.pack,language):""},{"{error}",t.error}})
        if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),value);
    for(const char* empty:{"（）"," ()"})if(const auto at=text.find(empty);at!=std::string::npos)text.erase(at,std::string(empty).size());
    return escape(text);
}
// A path to show in a row: the home folder as ~, and a long one by its end (the button
// beside it copies the whole), so a folder with no spaces cannot run off the page.
std::string short_path(std::string path) {
#ifdef _WIN32
    const char* home=std::getenv("USERPROFILE");
#else
    const char* home=std::getenv("HOME");
#endif
    if(home && *home && path.starts_with(home))path="~"+path.substr(std::strlen(home));
    constexpr size_t keep=56;
    if(path.size()>keep+4) {
        size_t from=path.size()-keep;
        while(from<path.size() && (static_cast<unsigned char>(path[from])&0xC0)==0x80)++from;  // not inside a UTF-8 character
        path="…"+path.substr(from);
    }
    return path;
}
// The web maker link (settings web_link, web_link.hpp): its switch, and while on where it
// listens or why it could not.
std::string web_link_row() {
    const bool on=settings::web_link();
    std::string choices;
    for(const std::string mode:{"on","off"})choices+=button("web-link-switch:"+mode,label("settings_web_link_"+mode),(mode=="on")==on);
    std::string more;
    if(on) {
        auto text=localization::catalog().ui(web_link::listening()?"settings_web_link_status":"settings_web_link_failed");
        for(const auto& [mark,value]:{std::pair<std::string,std::string>{"{address}","127.0.0.1:"+std::to_string(web_link::port)},{"{why}",web_link::failure()}})
            if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),value);
        more+="<p class='set-path'>"+escape(text)+"</p>";
    }
    return settings_row("settings_web_link",choices,more);
}
// The debug interface for AI agents (settings debug_interface): its switch, and while on
// where it listens and the run directory a client attaches to, with a button to copy it.
// --debug turns it on for the run; the switch then shows on and cannot turn it off.
std::string debug_row() {
    const bool forced=settings::debug_interface_forced(),on=forced || settings::debug_interface();
    std::string choices;
    for(const std::string mode:{"on","off"})choices+=button("debug:"+mode,label("settings_debug_"+mode),(mode=="on")==on,forced);
    std::string more;
    if(forced)more+="<p>"+label("settings_debug_forced")+"</p>";
    if(const auto endpoint=settings::debug_endpoint();on && !endpoint.address.empty()) {
        for(const auto& [key,mark,value]:{std::tuple<const char*,std::string,std::string>{"settings_debug_status","{address}",endpoint.address},
                                          {"settings_debug_run","{run}",short_path(endpoint.run)}}) {
            auto text=localization::catalog().ui(key);
            if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),value);
            more+="<p class='set-path'>"+escape(text)+"</p>";
        }
        more+="<div class='set-seg'>"+button("debug-copy-run",label("settings_debug_copy"))+"</div>";
    }
#ifdef __ANDROID__
    // The phone listens on an abstract socket that adb forwards, with no token (debug_transport.cpp).
    return settings_row("settings_debug",choices,more,"settings_debug_note_android");
#else
    return settings_row("settings_debug",choices,more);
#endif
}
// A bug report for an issue (bug_report.hpp, docs/native/bug-report.md). The game's side
// of report.json: what it is set to now. bug_report adds the system, the settings files
// and the logs.
std::filesystem::path report_zip;
std::string report_message;
#ifdef __ANDROID__
bool report_export_pending=false;
void report_export_poll() {
    if(!report_export_pending)return;
    const int status=android_export_status("reportExportStatus");
    if(status==1)return;
    report_export_pending=false;
    report_zip=status==2?android_export_location("reportExportLocation"):std::string();
    report_message=localization::catalog().ui(status==2?"settings_report_done":status==3?"settings_save_export_cancelled":"settings_report_failed");
    if(status==2) {
        if(const auto at=report_message.find("{path}");at!=std::string::npos)report_message.replace(at,6,report_zip.string());
    } else if(status!=3) {
        if(const auto at=report_message.find("{error}");at!=std::string::npos)report_message.replace(at,7,localization::catalog().ui("settings_save_export_failed"));
    }
}
#endif
nlohmann::json report_facts() {
    nlohmann::json rules=nlohmann::json::array(),cheats_on=nlohmann::json::array();
    for(const auto& entry:rules::catalog)if(rules::active_fixes()&entry.fix)rules.push_back(entry.id);
    for(const auto& entry:cheats::catalog)if(settings::cheats()&entry.bit)cheats_on.push_back(entry.id);
    const auto hd=update::status(update::site_language(localization::catalog().locale)).hd;
    const auto name=[](const std::string& path){return path.empty()?std::string():std::filesystem::path(path).filename().string();};
    return {{"version",SRW64_VERSION},{"locale",localization::catalog().locale},{"ui_size",settings::ui_size_name(settings::ui_size())},
        {"text_update",text_update::status().pack?nlohmann::json(text_update::status().pack->revision):nlohmann::json()},
        {"text_update_bypassed",text_update::status().bypassed},
        {"images",presentation::image_mode.current()==1?"hd":"original"},{"map_unit_icons",settings::hd_map_unit_icons()?"hd":"original"},{"msaa",settings::msaa_at_start()},{"hd_pack",{{"installed",hd.installed},{"version",hd.version},{"missing",hd.missing}}},
        {"wide",settings::wide_picture()},{"filter",name(settings::filter())},{"bezel",name(settings::bezel())},
        {"rules",rules},{"cheats",cheats_on},{"controller",srw64_pad_name()},{"touch",touch_active()},{"handheld",handheld()},
        {"debug_interface",settings::debug_interface_forced() || settings::debug_interface()},
        {"window",srw64_window_status()},{"graphics",srw64_graphics_info()}};
}
// The Feedback page (docs/native/bug-report.md): the platform summary to paste into an
// issue, the report zip to attach, and where each kind of feedback goes.
std::string info_message;
std::string feedback_page() {
    std::string info;
    for(size_t at=0;at<info_message.size();) {
        const auto end=std::min(info_message.find('\n',at),info_message.size());
        info+="<p class='set-path'>"+escape(info_message.substr(at,end-at))+"</p>";
        at=end+1;
    }
    std::string report;
    if(!report_message.empty())report+="<p class='set-path'>"+escape(report_message)+"</p>";
    if(!report_zip.empty())report+="<div class='set-seg'>"+(can_open_folder()?button("report-open",label("settings_report_open")):
        button("report-copy",label("settings_report_copy")))+"</div>";
    return settings_row("settings_info",button("info-copy",label("settings_info_copy")),info)+
        settings_row("settings_report",button("report-export",label("settings_report_export")),report)+
        settings_row("settings_feedback_links",button("report-issue",label("settings_report_issue"))+button("feedback-text",label("settings_feedback_text")));
}
// The About page's rows: the project's pages, then the update check and its switch, then
// the debug interface.
std::string about_rows() {
    std::string rows=settings_row("settings_about_links",button("about-link:site",label("about_link_site"))+
        button("about-link:source",label("about_link_source"))+button("about-link:issues",label("about_link_issues")));
#ifdef __ANDROID__
    // The HD pack, which the launcher installs (SetupActivity.importHd) while the game is
    // closed: asked twice, then the game quits and the launcher's picker opens.
    {
        // A newer pack found by the update check: its download page beside the import.
        const auto s=update::status(update::site_language(localization::catalog().locale));
        std::string hd=update_hd_words(!s.hd.installed?"update_hd_missing":s.hd.version.empty()?"update_hd_unknown":"update_hd_installed",s);
        if(s.hd.missing)hd+=" "+update_hd_words("update_hd_incomplete",s);
        if(s.hd.available)hd+=" "+update_hd_words("update_hd_available",s);
        hd+=" "+label(hd_import_confirm?"update_hd_import_warning":"update_hd_import_note");
        rows+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label("settings_update_hd")+"</div><div class='set-seg'>"+
            (s.hd.available?button("update-hd-download",label("update_hd_download"),true):std::string())+
            button("update-hd-import",label(hd_import_confirm?"update_hd_import_confirm":"update_hd_import"))+"</div></div><p>"+hd+"</p></div>";
    }
#endif
    if(!update::supported())return rows+web_link_row()+debug_row();
    const auto s=update::status(update::site_language(localization::catalog().locale));
    using update::State;
    const char* key=s.state==State::Checking?"update_status_checking":s.state==State::Current?"update_status_current":
        s.state==State::Available?"update_status_available":s.state==State::Failed?"update_status_failed":"update_status_unchecked";
    std::string actions=button("update-check",label("update_check"),false,s.state==State::Checking);
    if(s.state==State::Available) {
        actions+=button("update-download",label("update_download"),true);
        if(!s.latest.notes.empty())actions+=button("update-notes",label("update_notes"));
    }
    rows+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label("settings_update")+"</div><div class='set-seg'>"+actions+
        "</div></div><p>"+update_words(key,s)+"</p></div>";
#ifndef __ANDROID__   // Android's row is above, with the import
    // The HD pack, with versions of its own: the one installed, and the website's when newer.
    std::string hd=update_hd_words(!s.hd.installed?"update_hd_missing":s.hd.version.empty()?"update_hd_unknown":"update_hd_installed",s);
    if(s.hd.missing)hd+=" "+update_hd_words("update_hd_incomplete",s);
    if(s.hd.available)hd+=" "+update_hd_words("update_hd_available",s);
#if !defined(__SWITCH__) && !defined(__vita__)
    if(s.hd.missing || (s.hd.available && s.hd.installed))hd+=" "+label("update_hd_manual");
#endif
    rows+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label("settings_update_hd")+"</div><div class='set-seg'>"+
        button("update-hd-download",label("update_hd_download"),s.hd.available)+"</div></div><p>"+hd+"</p></div>";
#endif
    {
        // Text updates (text_update.hpp): this release's text fixes from the website, which
        // the check downloads; the switch goes back to the text the program shipped with.
        const auto t=text_update::status();
        using text_update::State;
        std::string words=t.pack?text_update_words(t.bypassed?"update_text_bypassed":"update_text_installed",t):std::string();
        const char* more=t.state==State::Downloading?"update_text_downloading":t.state==State::Failed?"update_text_failed":t.pack?nullptr:"update_text_none";
        if(more)words+=(words.empty()?"":" ")+text_update_words(more,t);
        const auto choices=t.pack?button("text-update:on",label("update_text_use_update"),!t.bypassed)+
            button("text-update:off",label("update_text_use_bundled"),t.bypassed):std::string();
        rows+="<div class='set-row nav'><div class='set-line'><div class='set-name'>"+label("settings_update_text")+"</div>"+
            (choices.empty()?std::string():"<div class='set-seg'>"+choices+"</div>")+"</div><p>"+words+"</p></div>";
    }
    const auto automatic=update::automatic();
    rows+=settings_choice("settings_update_auto","update-auto",{"on","off"},automatic?(*automatic?"on":"off"):"");
    return rows+web_link_row()+debug_row();
}
// Asked once on the title: whether to check on start-up. Closing it is a no.
std::string update_ask_panel() {
    return "<div class='set-shade'><div class='set-panel set-ask'><h1>"+label("update_check")+"</h1><div id='set-body' class='set-body'>"
        "<div class='set-row nav'><div class='set-name'>"+label("update_ask_text")+"</div><p>"+label("update_ask_note")+"</p><div class='set-seg'>"+
        button("update-ask:on",label("update_ask_on"),true)+button("update-ask:off",label("update_ask_off"))+"</div></div></div>"
        "<div class='set-foot'><div class='set-hint'></div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
}
// A game closed by the system in the background: whether to go back to where it was left.
std::string resume_ask_panel() {
    const auto offer=autosave::offer();
    auto text=localization::catalog().ui(offer && offer->map?"resume_text_map":"resume_text_intermission");
    for(const auto& [key,value]:{std::pair<std::string,std::string>{"{n}",std::to_string(offer?offer->turn:0)},{"{funds}",std::to_string(offer?offer->funds:0)}})
        if(const auto at=text.find(key);at!=std::string::npos)text.replace(at,key.size(),value);
    return "<div class='set-shade'><div class='set-panel set-ask'><h1>"+label("resume_title")+"</h1><div id='set-body' class='set-body'>"
        "<div class='set-row nav'><div class='set-name'>"+escape(text)+"</div><p>"+label("resume_note")+"</p><div class='set-seg'>"+
        button("resume:yes",label("resume_yes"),true)+button("resume:no",label("resume_no"))+"</div></div></div>"
        "<div class='set-foot'><div class='set-hint'></div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
}
// Whether to go back to the suspend save: its turn and funds, and that the map as it is now is lost.
std::string quick_load_ask_panel() {
    const auto saved=quick_load::saved();
    auto text=localization::catalog().ui("quick_load_text");
    for(const auto& [key,value]:{std::pair<std::string,std::string>{"{n}",std::to_string(saved.turn)},{"{funds}",std::to_string(saved.funds)}})
        if(const auto at=text.find(key);at!=std::string::npos)text.replace(at,key.size(),value);
    return "<div class='set-shade'><div class='set-panel set-ask'><h1>"+label("quick_load_title")+"</h1><div id='set-body' class='set-body'>"
        "<div class='set-row nav'><div class='set-name'>"+escape(text)+"</div><p>"+label("quick_load_note")+"</p><div class='set-seg'>"+
        button("quick-load:yes",label("quick_load_yes"),true)+button("quick-load:no",label("quick_load_no"))+"</div></div></div>"
        "<div class='set-foot'><div class='set-hint'></div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
}
// Whether to close the game: the way out with only a controller in hand. Cancel comes selected,
// as in Zelda64Recomp and DuckStation: a press too many must not end the session.
std::string quit_ask_panel() {
    return "<div class='set-shade'><div class='set-panel set-ask'><h1>"+label("quit_title")+"</h1><div id='set-body' class='set-body'>"
        "<div class='set-row nav'><div class='set-name'>"+label("quit_text")+"</div><p>"+label("title_return_note")+"</p><div class='set-seg'>"+
        button("quit:yes",label("quit_yes"))+button("quit:no",label("title_return_no"),true)+"</div></div></div>"
        "<div class='set-foot'><div class='set-hint'></div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
}
// Whether a page of the site may link to the game: refuse comes selected, as quitting.
std::string web_link_ask_panel() {
    auto text=localization::catalog().ui("web_link_ask_text");
    if(const auto at=text.find("{origin}");at!=std::string::npos)text.replace(at,8,web_link_ask_origin);
    return "<div class='set-shade'><div class='set-panel set-ask'><h1>"+label("web_link_ask_title")+"</h1><div id='set-body' class='set-body'>"
        "<div class='set-row nav'><div class='set-name'>"+escape(text)+"</div><p>"+label("web_link_ask_note")+"</p><div class='set-seg'>"+
        button("web-link:yes",label("web_link_ask_yes"))+button("web-link:no",label("web_link_ask_no"),true)+"</div></div></div>"
        "<div class='set-foot'><div class='set-hint'></div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
}
// Whether to go back to the title screen: what is not saved is lost.
std::string title_return_ask_panel() {
    return "<div class='set-shade'><div class='set-panel set-ask'><h1>"+label("title_return_title")+"</h1><div id='set-body' class='set-body'>"
        "<div class='set-row nav'><div class='set-name'>"+label("title_return_text")+"</div><p>"+label("title_return_note")+"</p><div class='set-seg'>"+
        button("title-return:yes",label("title_return_yes"),true)+button("title-return:no",label("title_return_no"))+"</div></div></div>"
        "<div class='set-foot'><div class='set-hint'></div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
}
// A page in the system browser; a notice with the address when there is none.
void open_page(const std::string& url) {
    if(url.empty() || update::open_url(url))return;
    auto text=localization::catalog().ui("update_open_failed");
    if(const auto at=text.find("{url}");at!=std::string::npos)text.replace(at,5,url);
    notices::post("update",text);
}
std::string mod_panel() {
    wrap_texts.clear();
    std::string body="<div class='set-shade'><div class='set-panel'><h1>"+label("mod_title")+"</h1><div class='set-tabs nav'>";
    for(unsigned i=0;i<std::size(mod_pages);++i)body+=button("mod-page:"+std::string(mod_pages[i]),label("mod_page_"+std::string(mod_pages[i])),i==mod_page,false,"set-tab");
    body+="</div><div id='set-body' class='set-body'>";
    const std::string page=mod_pages[mod_page];
    if(page=="installed")body+=mod_installed_page();
    else if(page=="campaigns")body+=mod_campaigns_page();
    else if(page=="art")body+=mod_art_page();
    else if(page=="dialogue")body+=mod_dialogue_page();
    else body+=wrap_label("mod_audio_note");
    body+="</div><div class='set-foot'><div class='set-hint'>"+label("mod_hint")+"</div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
    return body;
}

// The Library (library.hpp): units or characters grouped by work on the left, the chosen
// entry on the right. Up and down choose, left and right jump between works, C-up and
// C-down scroll the details, L / R switch between units and characters.
const char* marker_glyph(const std::string& token);
void library_turn(int step);
const nlohmann::json& library_movie_entries();
const nlohmann::json& library_entries(){return library_tab==2?library_movie_entries():library::contents().at(library_tab?"pilots":"units");}
std::string library_number(const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("-");}
std::string library_signed(const json& v){const int n=v.is_number()?v.get<int>():0;return n>0?"+"+std::to_string(n):std::to_string(n);}
// A label with a number filled in for "{n}".
// A label naming several units or pilots: "{names}" / "{forms}" in the catalog's text,
// joined with the locale's separator; a name may already be HTML (a partner marked missing).
std::string combo_note(const char* key,const std::vector<std::string>& names_html) {
    const auto& C=localization::catalog();
    std::string joined;
    for(const auto& n:names_html){if(!joined.empty())joined+=escape(C.ui("ability_combo_sep"));joined+=n;}
    std::string text=escape(C.ui(key));
    for(const char* token:{"{names}","{forms}"})if(const auto at=text.find(token);at!=std::string::npos)text.replace(at,std::strlen(token),joined);
    return text;
}
std::string combo_note(const char* key,const json& names) {
    std::vector<std::string> html;
    for(const auto& n:names)html.push_back(escape(n.get<std::string>()));
    return combo_note(key,html);
}
std::string library_with(const char* key,const std::string& n) {
    auto text=localization::catalog().ui(key);
    if(const auto at=text.find("{n}");at!=std::string::npos)text.replace(at,3,n);
    return escape(text);
}
// The battle pose or portrait, as large as the box allows.
std::string library_art(const json& entry,float box) {
    if(!entry.contains("art") || !entry.at("art").contains("path"))return {};
    const auto& art=entry.at("art");
    const float w=art.value("width",96.f),h=art.value("height",96.f),scale=std::min(box/w,box/h);
    // Read on the picture thread, not here under the UI lock: a unit's art decoded and resampled
    // as the cursor moved held the screen and the sound up on the Switch. The page shows it
    // when it arrives (library_pictures; the viewer's stamp).
    const std::string path=portrait_path(art);const int px=int(w*scale*ui_density+.5f);
    const std::string size="width:"+std::to_string(w*scale)+"dp; height:"+std::to_string(h*scale)+"dp;";
    const auto src=image_async(path,px,true);
    // Still being read: a place of its size that library_pictures fills when it comes.
    if(src.empty())return "<div class='lib-pending' data-key='"+escape(path+"@"+std::to_string(px))+"' style='"+size+"'></div>";
    return "<img src='"+escape(src)+"' style='"+size+"'/>";
}
// 格／射 before a weapon's name and P／B／MAP after it, as the weapon pages draw them.
std::string library_marker(const std::string& token,const json& icons) {
    const char* glyph=marker_glyph(token);
    if(glyph && !symbol_font.empty() && (hd_portraits() || icons.empty()))
        return "<span class='im-mark"+std::string(token=="MAP"?" map":"")+"' style='font-size:15dp; margin:0 1dp;'>"+glyph+"</span>";
    if(const auto found=icons.find(token);found!=icons.end() && found->contains("path")) {
        const float w=found->value("width",8.f),h=found->value("height",10.f),scale=1.3f;
        return "<img src='"+escape(image(found->at("path").get<std::string>(),int(w*scale*ui_density+.5f)))+"' style='display:inline-block; width:"+std::to_string(w*scale)+
            "dp; height:"+std::to_string(h*scale)+"dp; vertical-align:middle; margin:0 1dp;'/>";
    }
    const char* cls=token=="格"?"melee":token=="射"?"ranged":token=="P"?"post":token=="B"?"beam":"map";
    return "<span class='im-badge "+std::string(cls)+"' style='width:"+(token=="MAP"?"26":"13")+"dp; height:13dp; line-height:13dp; font-size:8dp;'>"+escape(token)+"</span>";
}
// The four terrain ranks, A lit.
std::string library_tiles(const json& L,const std::string& letters) {
    const char* keys[]={"air","land","sea","space"};
    std::string out="<div class='lx-terrain'><span class='k'>"+escape(L.value("terrain",std::string()))+"</span>";  // tiles
    for(unsigned n=0;n<4 && n<letters.size();++n) {
        const auto rank=letters.substr(n,1);
        out+="<div class='t"+std::string(rank=="A"?" a":rank=="-"?" none":"")+"'><span>"+escape(L.value(keys[n],std::string()))+"</span><span class='r'>"+escape(rank=="-"?"–":rank)+"</span></div>";
    }
    return out+"</div>";
}
// The work, and a unit's model number, above the name.
std::string library_work(const json& entry) {
    std::string line=entry.contains("work_name")?entry.at("work_name").get<std::string>():localization::catalog().ui("library_work_other");
    // A package's addition (the MOD group): the package, and the work it goes with.
    if(entry.contains("package")) {
        line=entry.at("package").get<std::string>();
        if(entry.contains("work_title"))line+="  ·  "+entry.at("work_title").get<std::string>();
    }
    if(entry.contains("model"))line+="  ·  "+entry.at("model").get<std::string>();
    return escape(line);
}
const char* library_type_names[]={"","Ⅰ","Ⅱ","Ⅲ","Ⅳ"};
std::string library_type_tag(unsigned type){return "<span class='lu-type t"+std::to_string(type)+"'>"+library_type_names[type]+"</span>";}
// The two pages share one layout (docs/native/library.md): the art in a large square on
// the left with the terrain under it; beside it the work (and a unit's model), the name
// (and a character's full name) with a gold tag at its right (a unit's upgrade cap, a
// character's two-action level), the tags and the stats as bars; then the page's own sections.
std::string library_hero(const json& entry,const std::string& sub,const std::string& badge,const json& L,const std::string& tags,const std::string& stats,const std::string& name_tags="") {
    // The square takes about 30 % of the details' width, 150-220 dp: 164 on a Steam Deck at
    // the Largest size (865 dp across), 220 on a larger screen. The panel is 96 % of the
    // window up to 1180 dp less its padding; the list 210 dp and the gaps take 246.
    const float window=float(pixels_w)/std::max(.1f,ui_density),panel=std::min(window*.96f,1180.f)-36;
    const float side=std::clamp((panel-246)*.30f,150.f,220.f);
    const auto box=std::to_string(int(side));
    // The terrain sits under the square, which leaves the side shorter.
    return "<div class='lx-hero'><div class='lx-left' style='width:"+box+"dp;'><div class='lib-art lx-art' style='width:"+box+"dp; height:"+box+"dp;'>"+library_art(entry,side-12)+"</div>"+
        library_tiles(L,entry.value("terrain",std::string()))+"</div><div class='lx-side'><div class='lib-sub'>"+library_work(entry)+"</div>"
        "<div class='lx-name'><span class='lib-name fit'>"+escape(entry.value("name",std::string()))+"</span>"+(sub.empty()?std::string():"<span class='sub'>"+escape(sub)+"</span>")+
        name_tags+"<span class='gold'>"+badge+"</span></div>"+(tags.empty()?std::string():"<div class='lx-tags'>"+tags+"</div>")+stats+"</div></div>";
}
// A stat tile: the value, an optional level-99 value, and a bar (one or two parts).
std::string library_tile(const std::string& key,const std::string& value,const std::string& high,float first,float second) {
    return "<div class='lx-stat'><span class='k'>"+key+"</span><div class='row'><span class='a"+std::string(value=="–"?" none":"")+"'>"+value+"</span>"+
        (high.empty()?std::string():"<span class='to'>→</span><span class='b'>"+high+"</span>")+"</div><div class='bar'><div class='p1' style='width:"+std::to_string(std::clamp(first,0.f,100.f))+
        "%;'></div><div class='p2' style='width:"+std::to_string(std::clamp(second,0.f,100.f-std::clamp(first,0.f,100.f)))+"%;'></div></div></div>";
}
std::string library_section(const std::string& title,const std::string& note){return "<div class='lx-head'>"+title+(note.empty()?std::string():"<span>"+note+"</span>")+"</div>";}
// The unit page: the stats against about the top tenth of all units (HP 22000, armor
// 2300...), so ordinary machines do not vanish beside the 65000-HP bosses; the weapon
// table with each weapon's power at the unit's cap and its upgrade type.
std::string library_unit(const json& u,const json& L,const json& W,const json& types) {
    const auto l=[&](const char* key){return escape(L.value(key,std::string()));};
    const auto& C=localization::catalog();
    const unsigned cap=u.value("cap",0u);
    std::string kinds;
    for(const auto& t:u.at("types"))kinds+=(kinds.empty()?"":"・")+t.get<std::string>();
    std::string tags="<span>"+escape(kinds)+"</span><span>"+l("size")+" "+escape(u.value("size",std::string()))+"</span>";
    for(const auto& a:u.at("abilities"))tags+="<span class='on'>"+escape(a.get<std::string>())+"</span>";
    if(u.contains("shield"))tags+="<span class='on'>"+escape(u.value("shield",std::string()))+"</span>";
    tags+="<span>"+label("library_slots")+" "+std::to_string(u.value("slots",0u))+"</span><span>"+l("repair")+" "+library_number(u["repair"])+"</span>";
    const auto stat=[&](const char* key,const char* field,float scale){return library_tile(l(key),library_number(u[field]),"",u.value(field,0.f)/scale*100,0);};
    const std::string badge=label("library_cap")+" "+library_with("library_cap_value",std::to_string(cap));
    std::string body=library_hero(u,"",badge,L,tags,
        "<div class='lx-stats three unit'>"+stat("hp","hp",22000)+stat("en","en",300)+stat("move","move",10)+stat("mobility","mobility",130)+stat("armor","armor",2300)+stat("limit","limit",380)+"</div>");
    const auto w=[&](const char* key){return escape(W.value(key,std::string()));};
    const json icons=W.value("icons",json::object());
    const auto& weapons=u.at("weapons");
    // The power and full-upgrade headings as wide as their columns' numbers (.big): at 40dp
    // the Japanese フル改造 ran into 攻撃力 (Steam Deck, Largest, 2026-11-24).
    body+=library_section(w("weapon"),"")+"<div class='lib-wrow head'><span class='n'></span><span class='c wide'>"+w("power")+"</span><span class='c wide full fit'>"+label("library_full")+
        "</span><span class='c ty'>"+label("library_type")+"</span><span class='c'>"+w("range")+"</span><span class='c'>"+w("hit")+"</span><span class='c fit'>"+label("library_critical")+
        "</span><span class='c'>"+w("ammo")+"</span><span class='c'>EN</span><span class='c'>"+label("library_morale")+"</span></div>";
    if(weapons.empty())body+="<p class='lib-note'>"+label("library_no_weapons")+"</p>";
    std::set<unsigned> present;
    const auto none="<span class='none'>–</span>";
    const auto dash=[&](const json& v){return v.is_number() && v.get<int>()?std::to_string(v.get<int>()):std::string(none);};
    for(const auto& r:weapons) {
        std::string before,after;
        for(const auto& m:r.value("markers",json::array()))(m=="格" || m=="射"?before:after)+=library_marker(m.get<std::string>(),icons);
        // The tags may wrap under the name in a narrow table (a Steam Deck at the Largest size).
        std::string flags;
        if(r.contains("unlock"))flags+=" <span class='lu-flag unlock'>"+label("library_unlock")+"</span>";
        if(r.value("combo",false)) {
            flags+=" <span class='lu-flag'>"+label("library_combo")+"</span>";
            const char* key=r.contains("combo_with")?"combo_with":r.contains("combo_forms")?"combo_forms":nullptr;
            if(key)flags+=" <span class='lu-note'>"+combo_note(key[6]=='w'?"ability_combo_with":"ability_combo_forms",r.at(key))+"</span>";
        }
        const unsigned a=r.value("range_min",0u),b=r.value("range_max",0u),type=r.value("type",0u);
        if(type)present.insert(type);
        body+="<div class='lib-wrow'><span class='n'><span class='name'>"+before+escape(r.value("display_name",r.value("name",std::string())))+after+"</span>"+flags+"</span>"
            "<span class='c big'>"+library_number(r["power"])+"</span><span class='c big full'>"+(type?library_number(r["full"]):std::string(none))+"</span>"
            "<span class='c ty'>"+(type?library_type_tag(type):std::string(none))+"</span>"
            "<span class='c'>"+(a==b?std::to_string(a):std::to_string(a)+"–"+std::to_string(b))+"</span><span class='c'>"+library_signed(r["hit"])+"</span><span class='c'>"+library_signed(r["critical"])+"</span>"
            "<span class='c'>"+(r.contains("ammo")?library_number(r["ammo"]):std::string(none))+"</span><span class='c'>"+dash(r.value("en",json()))+"</span><span class='c'>"+dash(r.value("morale",json()))+"</span></div>";
    }
    // Each type on this machine: what its steps up to the cap add, and cost.
    if(!present.empty()) {
        body+="<div class='lu-legend'><span>"+library_with("library_full_note",std::to_string(cap))+"</span>";
        for(const unsigned type:present) {
            unsigned power=0,price=0;
            for(unsigned n=0;n<cap && n<15;++n){power+=types[type-1]["power"][n].get<unsigned>();price+=types[type-1]["price"][n].get<unsigned>();}
            auto line=C.ui("library_type_line");
            for(const auto& [token,value]:{std::pair{"{p}",std::to_string(power)},std::pair{"{c}",std::to_string(price)}})
                if(const auto at=line.find(token);at!=std::string::npos)line.replace(at,3,value);
            // Text straight inside a flex box is dropped (RmlUi); it gets its own span.
            body+="<span class='item'>"+library_type_tag(type)+"<span>"+escape(line)+"</span></span>";
        }
        body+="</div>";
    }
    return body;
}
// The character page: the side, role and 恋爱補正 partners as tags; stats at level 1
// and 99; spirit commands as cards; each skill's levels on a 1-99 track.
std::string library_pilot(const json& p,const json& L) {
    const auto l=[&](const char* key){return escape(L.value(key,std::string()));};
    const std::string name=p.value("name",std::string()),full=p.value("full_name",std::string());
    // Sub-pilots and fairies: the original's pilot page prints their stats as --- (pilot +4
    // & 0xC0); so does this one, with no two-action level. SP and spirits still count.
    const bool role=p.contains("role"),stats=p.contains("stats");
    // The side and role sit on the name's row; the 恋爱補正 partners take the tags' row.
    std::string side;
    if(p.contains("enemy"))side+="<span class='tag "+std::string(p.value("enemy",false)?"enemy":"ally")+"'>"+label(p.value("enemy",false)?"library_enemy":"library_ally")+"</span>";
    if(role)side+="<span class='tag role'>"+label(p.value("role",std::string())=="fairy"?"library_fairy":"library_sub_pilot")+"</span>";
    std::string love;
    if(p.contains("love")) {
        love+="<div class='lx-love'><span class='k'>"+label("library_love")+"</span>";
        for(const auto& partner:p.at("love"))
            love+="<div class='who'><div class='face'>"+library_art(partner,28)+"</div><span>"+escape(partner.value("name",std::string()))+"</span><span class='dir"+
                std::string(partner.value("mutual",false)?" both":"")+"'>"+label(partner.value("mutual",false)?"library_love_mutual":"library_love_one_way")+"</span></div>";
        love+="</div>";
    }
    std::string extra;
    if(!stats)extra+="<p class='lib-note'>"+label("library_no_stats")+"</p>";
    else {
        // Level 1 and level 99: every pilot gains the same each level (800A6238, rerun by the
        // level-up at 801FC4EC): +1 melee, ranged, skill and reaction, +2 hit, evade and SP.
        const auto& s=p.at("stats");
        const auto stat=[&](const char* key,unsigned gain){
            const unsigned v=s.value(key,0u);
            if(role && std::string_view(key)!="sp")return library_tile(l(key),"–","",0,0);
            return library_tile(l(key),std::to_string(v),std::to_string(v+98*gain),v/3.4f,98*gain/3.4f);
        };
        // Four to a row; the eighth cell says which figure is which level.
        extra+="<div class='lx-stats'>"+stat("melee",1)+stat("ranged",1)+stat("skill",1)+stat("reaction",1)+stat("hit",2)+stat("evade",2)+stat("sp",2)+
            "<div class='lx-stat legend'><span class='k'>"+label("library_growth_note")+"</span><div class='row'><span class='a'>Lv1</span><span class='to'>→</span><span class='b'>Lv99</span></div></div></div>";
    }
    const std::string badge=label("library_double_move")+" "+(p.contains("double_move") && !role?"Lv"+library_number(p["double_move"]):std::string("–"));
    std::string body=library_hero(p,full!=name?full:std::string(),badge,L,love,extra,side);
    if(!stats)return body;
    body+=library_section(l("spirits"),label("library_spirit_note"))+"<div class='lx-spirits'>";
    for(const auto& sp:p.value("spirits",json::array()))
        body+="<div class='card'><div class='n'>"+escape(sp.value("name",std::string()))+"</div><div class='row'><span class='lv'>Lv"+std::to_string(sp.value("level",0u))+
            "</span><span class='cost'>"+library_with("library_spirit_cost",std::to_string(sp.value("cost",0u)))+"</span></div></div>";
    if(p.value("spirits",json::array()).empty())body+="<p class='lib-note'>-</p>";
    body+="</div>";
    const auto& skills=p.value("skills",json::array());
    if(!skills.empty()) {
        body+=library_section(l("skills"),label("library_skill_note"));
        for(const auto& skill:skills) {
            const auto& steps=skill.at("levels");
            const auto first=steps.front().value("name",std::string()),last=steps.back().value("name",std::string());
            // "NT L4 – L9": the last level's own "L9" after the first's full name.
            const auto at_level=last.rfind('L');
            const auto range=steps.size()>1?" – "+(at_level==std::string::npos?last:last.substr(at_level)):std::string();
            body+="<div class='lx-track'><span class='k'>"+escape(first+range)+"</span><div class='line'><div class='rail'></div>";
            for(const auto& step:steps) {
                const float at=(step.value("level",1.f)-1)/98.f*100;
                body+="<div class='mark' style='left:"+std::to_string(at)+"%;'><div class='tick'></div><div class='lv'>"+std::to_string(step.value("level",0u))+"</div></div>";
            }
            body+="</div></div>";
        }
    }
    return body;
}
// The map movies (map_movie.hpp): grouped under the work of the unit each shows, in the
// order the units list has the works; a movie's entry keeps its number.
const nlohmann::json& library_movie_entries() {
    static json cached;
    static std::string made_for;
    const auto& all=library::contents();
    const auto key=localization::catalog().locale+"/"+std::to_string(reinterpret_cast<uintptr_t>(&all))+"/"+std::to_string(all.at("units").size());
    if(key==made_for && cached.is_array())return cached;
    made_for=key;
    const auto& units=all.at("units");
    std::map<int,size_t> work_first;   // a work -> its first unit's place
    for(size_t i=0;i<units.size();++i)work_first.emplace(units[i].value("work",-1),i);
    struct Row{size_t order;unsigned movie;json entry;};
    std::vector<Row> rows;
    for(unsigned m=0;m<map_movie::count;++m) {
        const auto& in=map_movie::info(m);
        json e={{"movie",m},{"name",label_text("library_movie_title_"+std::to_string(m))},{"work",-1}};
        if(!in.used)e["model"]=label_text("library_movie_unused");
        size_t order=units.size();
        for(const auto& u:units)
            if(u.value("id",-1)==in.unit) {
                e["work"]=u.value("work",-1);
                if(u.contains("work_name"))e["work_name"]=u.at("work_name");
                order=work_first[e["work"].get<int>()];
                break;
            }
        rows.push_back({order,m,std::move(e)});
    }
    std::stable_sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){return a.order<b.order;});
    cached=json::array();
    for(auto& r:rows)cached.push_back(std::move(r.entry));
    return cached;
}
// The picture's sprites and bars over the black 4:3 stage, placed in percent of it. A frame's
// image is the art pack's HD one in HD image mode, else the ROM's pixels (made once).
bool movie_hd(){return movie_images<0?hd_portraits():movie_images==1;}
std::string movie_image(const map_movie::Draw& d) {
    if(movie_hd())
        if(const auto path=srw64::sprites::frame_file(d.scene,d.atlas,d.palette,d.frame);!path.empty())
            if(auto src=image_async(path,0,true,true);!src.empty())return src;
    const auto key="movie:"+std::to_string(d.scene)+"-"+std::to_string(d.atlas)+"-"+std::to_string(d.palette)+"-"+std::to_string(d.frame);
    if(const auto found=images.find(key);found!=images.end())return found->second;
    const auto image=map_movie::frame_image(d.scene,d.atlas,d.palette,d.frame);
    if(!image)return images[key]=std::string();
    const auto name="portrait-"+std::to_string(images.size());
    queue_rgba(name,std::vector<char>(image->rgba.begin(),image->rgba.end()),uint32_t(image->width),uint32_t(image->height));
    return images[key]=name;
}
// The stage is the window the movies play in, 112 x 96 in the middle of the map (every
// movie's backdrop fills it); the wipe's bars cover the rows above and below it, so they are
// not drawn. Parts reaching past its sides (over the map in the original) are cut.
std::string movie_stage(const map_movie::Picture& pic) {
    const auto pc=[](float v,float whole){char b[32];std::snprintf(b,sizeof b,"%.3f%%",v/whole*100);return std::string(b);};
    const auto& W=map_movie::window;
    const auto place=[&](const float* r){return "left:"+pc(r[0]-W[0],W[2]-W[0])+"; top:"+pc(r[1]-W[1],W[3]-W[1])+"; width:"+pc(r[2]-r[0],W[2]-W[0])+"; height:"+pc(r[3]-r[1],W[3]-W[1])+";";};
    std::string body;
    for(const auto& d:pic.draws) {
        const auto src=movie_image(d);
        if(src.empty())continue;
        std::string style=place(d.rect);
        if(d.alpha<.999f)style+=" opacity:"+std::to_string(std::max(0.f,d.alpha))+";";
        std::string transform;
        if(d.rotation!=0)transform+=" rotate("+std::to_string(d.rotation)+"deg)";
        if(d.flip_x || d.flip_y)transform+=std::string(" scale(")+(d.flip_x?"-1":"1")+","+(d.flip_y?"-1":"1")+")";
        if(!transform.empty()) {
            if(d.rotation!=0)style+=" transform-origin:"+pc(d.pivot[0]-d.rect[0],std::max(1.f,d.rect[2]-d.rect[0]))+" "+pc(d.pivot[1]-d.rect[1],std::max(1.f,d.rect[3]-d.rect[1]))+";";
            style+=" transform:"+transform+";";
        }
        body+="<img src='"+escape(src)+"' style='"+style+"'/>";
    }
    if(pic.failed)body+="<span class='mv-fail'>"+label("library_movie_failed")+"</span>";
    return body;
}
std::string movie_clock(unsigned ticks){const unsigned s=(ticks+15)/30;return std::to_string(s/60)+":"+(s%60<10?"0":"")+std::to_string(s%60);}
// The stage as large as the page allows (the HD pack has every frame of the movies): up to
// 68 % of the details' width (the panel less its list and gaps, as library_hero reckons it)
// and the panel's height less its title row, footer and the controls under the stage; its
// height keeps the window's 7:6. About 370 x 320 dp on a Steam Deck at the Largest size.
float movie_stage_width() {
    const float window=float(pixels_w)/std::max(.1f,ui_density),panel=std::min(window*.96f,1180.f)-36;
    const float tall=std::min(float(pixels_h)/std::max(.1f,ui_density)*.94f,760.f)-18-38-36-34;
    const auto& W=map_movie::window;
    return std::max(200.f,std::min((panel-246)*.68f,tall*(W[2]-W[0])/(W[3]-W[1])));
}
std::string library_movie(const json& e) {
    const unsigned movie=e.value("movie",0u);
    const auto& in=map_movie::info(movie);
    const unsigned length=map_movie::length(movie);
    const auto& W=map_movie::window;
    const float w=movie_stage_width(),h=w*(W[3]-W[1])/(W[2]-W[0]);
    // Before it plays: a still from a little before its middle.
    const auto still=map_movie::preview(movie,length*9/20);
    const char* kinds[]={"library_movie_kind_combine","library_movie_kind_aura_road","library_movie_kind_change"};
    std::string tags="<span>"+library_with("library_movie_scenes",std::to_string(map_movie::scenes(movie)))+"</span>";
    if(length)tags+="<span>"+library_with("library_movie_seconds",std::to_string((length+15)/30))+"</span>";
    if(!in.used)tags+="<span class='on'>"+label("library_movie_unused")+"</span>";
    const char* when=movie==0?"library_movie_when_combattler":movie==11?"library_movie_when_godmars":!in.used?"library_movie_when_unused":
                     in.kind==map_movie::Kind::aura_road?"library_movie_when_aura_road":"library_movie_when_change";
    std::string units;
    for(const int id:in.units) {
        if(id<0)continue;
        for(const auto& u:library::contents().at("units"))
            if(u.value("id",-1)==id){units+="<span>"+escape(u.value("name",std::string()))+"</span>";break;}
    }
    const auto ws=std::to_string(int(w)),hs=std::to_string(int(h));
    // Original / HD on this page alone, when the art pack has the movie's frames.
    bool hd_frames=false;
    for(const auto& d:still.draws)hd_frames=hd_frames || !srw64::sprites::frame_file(d.scene,d.atlas,d.palette,d.frame).empty();
    const std::string images=hd_frames?button("mv-img:0",label("library_movie_original"),!movie_hd())+button("mv-img:1",label("library_movie_hd"),movie_hd()):std::string();
    wrap_texts.clear();   // the paragraphs below, broken into lines by wrap_paragraphs(library_detail_doc)
    return "<div class='mv-hero'><div class='mv-left' style='width:"+ws+"dp;'>"
        "<button id='mv-stage' class='mv-stage' style='width:"+ws+"dp; height:"+hs+"dp;'>"+movie_stage(still)+"</button>"
        "<div class='mv-ctl'>"+button("mv-play",label("library_movie_play"))+button("mv-back","◀")+button("mv-fwd","▶")+button("mv-replay",label("library_movie_replay"))+
        button("mv-loop",label("library_movie_loop"),map_movie::picture().looping)+images+
        "<div class='mv-bar'><div id='mv-fill' style='width:0%;'></div></div><span id='mv-time' class='mv-time'>0:00 / "+movie_clock(length)+"</span></div></div>"
        "<div class='lx-side mv-side'><div class='lib-sub'>"+library_work(e)+"</div>"
        "<div class='lx-name'><span class='lib-name fit'>"+escape(e.value("name",std::string()))+"</span><span class='gold'>"+label(kinds[int(in.kind)])+"</span></div>"
        "<div class='lx-tags'>"+tags+"</div>"+library_section(label("library_movie_when"),"")+wrap_label(when)+
        (units.empty()?std::string():library_section(label("library_movie_units"),"")+"<div class='lx-tags'>"+units+"</div>")+
        wrap_label("library_movie_note","lib-note")+"</div></div>";
}
std::string library_detail() {
    const auto& entries=library_entries();
    if(entries.empty())return {};
    const auto& entry=entries[std::min<size_t>(library_index[library_tab],entries.size()-1)];
    const auto& all=library::contents();
    if(library_tab==2)return library_movie(entry);
    return library_tab?library_pilot(entry,all.at("labels")):library_unit(entry,all.at("labels"),all.at("weapon_labels"),all.at("upgrade_types"));
}
std::string library_panel() {
    // Laid out for a Steam Deck at the Largest size (865 x 540 dp): nearly the whole window,
    // the title and tabs on one row, a fixed-width list.
    std::string body="<div class='set-shade solid'><div class='set-panel lib-panel'><div class='lib-top'><h1>"+label("library_title")+"</h1><div class='set-tabs nav'>";
    const char* tabs[]={"units","pilots","movies"};
    for(unsigned i=0;i<3;++i)
        body+=button("lib-tab:"+std::to_string(i),label("library_tab_"+std::string(tabs[i]))+"  ("+std::to_string(i<2?library::contents().at(tabs[i]).size():size_t(map_movie::count))+")",i==library_tab,false,"set-tab");
    body+="</div></div><div class='lib-main'><div id='lib-list' class='lib-list'>";
    const auto& entries=library_entries();
    // A heading over each work's entries.
    int work=-2;
    for(size_t i=0;i<entries.size();++i) {
        if(const int next=entries[i].value("work",-1);next!=work) {
            body+="<div class='lib-group"+std::string(work==-2?" first":"")+"'>"+escape(next<0?localization::catalog().ui("library_work_other"):entries[i].value("work_name",std::string()))+"</div>";
            work=next;
        }
        // Units carry their model number; characters who first appear as enemies a red dot.
        const auto& e=entries[i];
        std::string text=library_tab==1?"<span class='dot"+std::string(e.value("enemy",false)?" enemy":"")+"'></span><span class='n fit'>"+escape(e.value("name",std::string()))+"</span>"
                                    :"<span class='n fit'>"+escape(e.value("name",std::string()))+"</span>"+(e.contains("model")?"<span class='m'>"+escape(e.at("model").get<std::string>())+"</span>":std::string());
        body+=button("lib-item:"+std::to_string(i),text,i==library_index[library_tab],false,"lib-item");
    }
    body+="</div><div id='lib-detail' class='lib-detail'></div></div>"
        "<div class='set-foot'><div class='set-hint'>"+label(library_tab==2?"library_movie_hint":"library_hint")+"</div>"+button("settings-close",label("settings_close"))+"</div></div></div>";
    return body;
}
// Pictures that arrived since a page was made: only their places are filled. Making the page
// again for each one cost the Battle Viewer's unit list five rebuilds a step on the Switch.
void fill_pending(Rml::ElementDocument* doc) {
    Rml::ElementList pending;if(doc)doc->QuerySelectorAll(pending,".lib-pending");
    for(auto* place:pending) {
        const auto key=place->GetAttribute<Rml::String>("data-key","");
        const auto found=images.find(key);
        if(found==images.end())continue;
        place->SetClass("lib-pending",false);
        place->SetInnerRML("<img src='"+escape(found->second)+"' style='width:100%; height:100%;'/>");
    }
}
// Chooses entry `index` of the tab: the list marks and shows it, the details are redrawn.
uint64_t library_pictures=0;   // pictures::serial when the Library's details were last made
// The details float over #lib-detail in a document of their own: RmlUi lays a document out
// whole when anything in it changes, and with the list of every unit and pilot beside them a
// step took two layouts of 130-160 ms each on the Switch (SRW64_LIBRARY_STEP). Their own
// document lays out the details alone.
Rml::ElementDocument* library_detail_doc{};
Rml::Element* library_detail_element(){return library_detail_doc?library_detail_doc->GetElementById("lib-detail-float"):nullptr;}
void wrap_paragraphs(Rml::ElementDocument* doc);
void library_detail_open() {
    document_close(library_detail_doc);
    auto* place=settings_doc?settings_doc->GetElementById("lib-detail"):nullptr;
    if(!place)return;
    const auto at=place->GetAbsoluteOffset();const auto size=place->GetBox().GetSize();
    const auto px=[](float v){return std::to_string(int(v+.5f))+"px";};
    library_detail_doc=document("<div id='lib-detail-float' class='lib-detail' style='position:absolute; flex:none; left:"+px(at.x)+"; top:"+px(at.y)+
        "; width:"+px(size.x)+"; height:"+px(size.y)+";'>"+library_detail()+"</div>",false,true);
    if(library_tab==2)wrap_paragraphs(library_detail_doc);
    library_detail_doc->PullToFront();
}
void library_select(unsigned index,bool focus=true) {
    if(!settings_doc)return;
    const auto& entries=library_entries();
    if(entries.empty())return;
    index=std::min<unsigned>(index,unsigned(entries.size()-1));
    if(auto* old=settings_doc->GetElementById("lib-item:"+std::to_string(library_index[library_tab])))old->SetClass("on",false);
    const bool changed=index!=library_index[library_tab];
    library_index[library_tab]=index;
    if(changed && library_tab==2 && movie_active){map_movie::stop();movie_active=false;}
    if(auto* item=settings_doc->GetElementById("lib-item:"+std::to_string(index))) {
        item->SetClass("on",true);
        if(focus) {
            item->Focus();
            // A work's first entry brings its heading into view too.
            if(auto* heading=item->GetPreviousSibling();heading && heading->IsClassSet("lib-group"))heading->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
            item->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
        }
    }
    if(!changed)return;
    // Where the time goes on a slow device (SRW64_UI_SLOW reported 140-160 ms a step on the Switch).
    using Clock=std::chrono::steady_clock;
    const auto t0=Clock::now();
    const auto rml=library_detail();
    const auto t1=Clock::now();
    if(auto* detail=library_detail_element()){detail->SetInnerRML(rml);detail->SetScrollTop(0);}
    const auto t2=Clock::now();
    if(library_detail_doc)library_detail_doc->UpdateDocument();
    const auto t3=Clock::now();
    if(library_detail_doc)fit_lines(library_detail_doc);
    if(library_tab==2)wrap_paragraphs(library_detail_doc);
    const auto t4=Clock::now();
    const auto ms=[](Clock::time_point a,Clock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();};
    if(ms(t0,t4)>20)std::fprintf(stderr,"SRW64_LIBRARY_STEP %.1fms build=%.1f parse=%.1f layout=%.1f fit=%.1f\n",ms(t0,t4),ms(t0,t1),ms(t1,t2),ms(t2,t3),ms(t3,t4));
}
// The playing map movie (map_movie.hpp): its pictures into the stage as they come, every
// frame of the window while the Library shows the animations page.
bool library_on_controls();
unsigned library_movie_selected(){const auto& e=library_movie_entries();return e.empty()?0:e[std::min<size_t>(library_index[2],e.size()-1)].value("movie",0u);}
void library_movie_sync() {
    if(!movie_active || !library_detail_doc)return;
    const auto pic=map_movie::picture();
    if(pic.serial==movie_serial || pic.movie!=int(library_movie_selected()))return;
    movie_serial=pic.serial;
    if(auto* stage=library_detail_doc->GetElementById("mv-stage"))stage->SetInnerRML(movie_stage(pic));
    const unsigned length=pic.length?pic.length:map_movie::length(unsigned(pic.movie));
    if(auto* fill=library_detail_doc->GetElementById("mv-fill"))
        fill->SetProperty("width",std::to_string(length?std::min(100.f,100.f*float(pic.tick)/float(length)):0.f)+"%");
    if(auto* time=library_detail_doc->GetElementById("mv-time"))time->SetInnerRML(movie_clock(pic.tick)+" / "+movie_clock(length));
    if(auto* play=library_detail_doc->GetElementById("mv-play"))
        play->SetInnerRML(label(pic.playing && !pic.paused?"library_movie_pause":"library_movie_play"));
    if(auto* loop=library_detail_doc->GetElementById("mv-loop"))loop->SetClass("on",pic.looping);
}
// Play from the start, or pause and go on.
void library_movie_toggle() {
    const unsigned movie=library_movie_selected();
    const auto pic=map_movie::picture();
    if(!movie_active || pic.movie!=int(movie) || pic.finished || pic.failed){map_movie::play(movie);movie_active=true;movie_serial=0;return;}
    map_movie::pause(!pic.paused);
}
void library_movie_control(const std::string& id) {
    if(id=="mv-stage" || id=="mv-play"){library_movie_toggle();return;}
    if(id=="mv-replay"){map_movie::play(library_movie_selected());movie_active=true;movie_serial=0;return;}
    if(id=="mv-loop"){map_movie::set_loop(!map_movie::picture().looping);return;}
    if(id.starts_with("mv-img:")) {
        movie_images=id.back()=='1';
        if(movie_active){
            movie_serial=0;   // the next sync draws the stage again
            if(library_detail_doc)for(const char* b:{"mv-img:0","mv-img:1"})if(auto* e=library_detail_doc->GetElementById(b))e->SetClass("on",(b[7]=='1')==movie_hd());
        } else if(auto* detail=library_detail_element()){
            const bool focused=library_on_controls();
            detail->SetInnerRML(library_detail());library_detail_doc->UpdateDocument();fit_lines(library_detail_doc);wrap_paragraphs(library_detail_doc);
            if(focused)if(auto* again=library_detail_doc->GetElementById(id))again->Focus();   // made again: the controller stays on it
        }
        return;
    }
    if(id=="mv-back" || id=="mv-fwd") {
        // A frame at a time holds the movie still first.
        if(!movie_active){map_movie::play(library_movie_selected());movie_active=true;movie_serial=0;}
        map_movie::pause(true);
        map_movie::step(id=="mv-fwd"?1:-1);
    }
}
// Scrolls the details by `dp` (C-up / C-down, held: a little every frame).
void library_scroll(float dp) {
    if(auto* detail=library_detail_element())detail->SetScrollTop(detail->GetScrollTop()+dp*context->GetDensityIndependentPixelRatio());
}
// Left and right jump between works: to the next work's first entry, or back to this
// work's first entry and from there to the previous work's.
unsigned library_work_step(int step) {
    const auto& entries=library_entries();
    const auto work=[&](size_t i){return entries[i].value("work",-1);};
    size_t i=std::min<size_t>(library_index[library_tab],entries.empty()?0:entries.size()-1);
    if(entries.empty())return 0;
    if(step>0) {
        size_t j=i;
        while(j<entries.size() && work(j)==work(i))++j;
        return unsigned(j<entries.size()?j:i);
    }
    size_t first=i;
    while(first>0 && work(first-1)==work(i))--first;
    if(first<i || first==0)return unsigned(first);
    size_t previous=first-1;
    while(previous>0 && work(previous-1)==work(first-1))--previous;
    return unsigned(previous);
}
// The animations page's controls under the stage (play, frame steps, replay, loop, Original /
// HD), reached from the list by right on a controller or the keys: left and right go along
// them, left from the first, up, down or B back to the list; A presses one.
std::vector<Rml::Element*> library_movie_buttons() {
    Rml::ElementList buttons;
    if(library_detail_doc)library_detail_doc->QuerySelectorAll(buttons,".mv-ctl button");
    return {buttons.begin(),buttons.end()};
}
bool library_on_controls() {
    auto* focus=context?context->GetFocusElement():nullptr;
    return library_open && library_tab==2 && focus && library_detail_doc && focus->GetOwnerDocument()==library_detail_doc;
}
void library_focus_list() {
    if(auto* item=settings_doc?settings_doc->GetElementById("lib-item:"+std::to_string(library_index[library_tab])):nullptr)item->Focus();
}
void library_move(int dy,int dx) {
    if(!settings_doc)return;
    auto* focus=context->GetFocusElement();
    const bool on_tab=focus && focus->IsClassSet("set-tab");
    if(library_on_controls()) {
        const auto buttons=library_movie_buttons();
        const auto at=std::find(buttons.begin(),buttons.end(),focus)-buttons.begin();
        const auto next=at+dx;
        if(dy || next<0 || at>=std::ssize(buttons))library_focus_list();
        else if(next<std::ssize(buttons))buttons[size_t(next)]->Focus();
        return;
    }
    if(dx>0 && library_tab==2 && !on_tab) {
        if(const auto buttons=library_movie_buttons();!buttons.empty())buttons.front()->Focus();
        return;
    }
    if(dx) {
        if(on_tab){library_turn(dx);return;}
        library_select(library_work_step(dx));
        return;
    }
    if(on_tab){if(dy>0)library_select(library_index[library_tab]);return;}
    const int next=int(library_index[library_tab])+dy;
    if(next<0) {
        if(auto* tab=settings_doc->GetElementById("lib-tab:"+std::to_string(library_tab))){tab->Focus();if(auto* list=settings_doc->GetElementById("lib-list"))list->SetScrollTop(0);}
        return;
    }
    library_select(unsigned(next));
}
// The stage info page (stage_info.hpp, docs/design/stage-info.md): this stage's hidden
// elements with how far each has got, beside its enemies' parts and retreats. It shares
// the settings window's frame like the Library. Two columns, each scrolling on its own;
// the text is broken into lines here (text_wrap.hpp), as RmlUi breaks only at spaces.
std::string stage_text(const char* key,std::initializer_list<std::pair<const char*,std::string>> values={}) {
    auto text=localization::catalog().ui(key);
    for(const auto& [name,value]:values)
        for(auto at=text.find(std::string("{")+name+"}");at!=std::string::npos;at=text.find(std::string("{")+name+"}"))text.replace(at,std::strlen(name)+2,value);
    return escape(text);
}
std::string stage_paragraph(const std::string& text,const std::string& cls){return wrap_paragraph(text,"si-wrap "+cls);}
std::string stage_status_chip(const json& s,const std::string& locale) {
    const auto state=s.value("state",std::string());
    std::string text;
    if(state=="done")text=stage_text(s.value("inherited",false)?"stage_info_done_inherited":"stage_info_done");
    else if(state=="step")text=stage_text("stage_info_step",{{"n",std::to_string(s.value("step",0)+1)},{"m",std::to_string(s.value("of",0))}});
    else if(state=="not_started")text=stage_text("stage_info_not_started");
    else if(state=="missed")text=stage_text("stage_info_missed");
    else if(state=="na")text=stage_text("stage_info_na");
    else if(state=="pending")text=stage_text("stage_info_pending");
    else if(state=="count")text=escape(std::to_string(s.value("value",0))+" / "+std::to_string(s.value("of",0)));
    else if(state=="chosen" && s.contains("label"))text=escape(s["label"].value(locale,s["label"].value("en",std::string())));
    return text.empty()?std::string():"<span class='si-chip "+state+"'>"+text+"</span>";
}
// A phone shows a dp at little more than half its size on the Steam Deck at Largest (the
// reference, about 0.17 mm; Seeker 0.11): the stage info page's text, short lines with room
// to spare, grows toward that, at most 1.6 times. Where the system's DPI is off (desktops
// report 96 or 72 a point) the dp comes out large and nothing changes.
float stage_text_scale() {
    float ddpi=0;
    if(SDL_GetDisplayDPI(0,&ddpi,nullptr,nullptr)!=0 || ddpi<=0)return 1;
    const float mm_per_dp=ui_density/(ddpi/25.4f);
    return std::clamp(.17f/mm_per_dp,1.f,1.6f);
}
std::string stage_panel(const json& snap) {
    wrap_texts.clear();
    const auto& locale=localization::catalog().locale;
    std::string body="<div class='set-shade solid'><div class='set-panel lib-panel si-panel' style='font-size:"+std::to_string(13*stage_text_scale())+"dp;'>";
    // On the map or in a battle, the way back to the suspend save (asked first, quick_load.hpp).
    const auto load=(quick_load::usable()?button("quick-load-ask",label("quick_load_open")):std::string())+
        (quick_load::usable_title()?button("title-return-ask",label("title_return_open")):std::string());
    const auto foot="<div class='set-foot'><div class='set-hint'>"+label("stage_info_hint")+"</div>"+load+button("settings-close",label("settings_close"))+"</div></div></div>";
    const auto message=[&](const char* key){return body+"<div class='lib-top'><h1>"+label("stage_info_title")+"</h1></div><div class='si-empty'>"+label(key)+"</div>"+foot;};
    if(!snap.value("available",false))return message("stage_info_unavailable");
    // The stage's metadata: the story's, or the custom campaign's (stage_info::meta).
    const auto meta=stage_info::meta(snap.value("scene",-1));
    if(!meta.is_object() || !meta.contains("cards") || meta["cards"].empty())return message("stage_info_missing");
    const auto T=[&](const json& v){return escape(stage_info::text(v,locale));};
    // Two cards share a side-branch stage, one per route.
    const auto route=snap.value("route",std::string()),protagonist=snap.value("protagonist",std::string());
    const auto& cards=meta["cards"];
    const json* card=&cards[0];
    for(const auto& c:cards)if(c.value("route","")==route)card=&c;
    const auto& status=snap["status"];
    const auto mine=[&](const json& item) {
        if(item.contains("protagonists") && !protagonist.empty()){bool found=false;for(const auto& p:item["protagonists"])found|=p==protagonist;if(!found)return false;}
        if(item.contains("routes") && !route.empty()){bool found=false;for(const auto& r:item["routes"])found|=r==route;if(!found)return false;}
        return true;
    };
    // A campaign's stage may have no episode number, lane or Japanese title.
    const auto episode=card->contains("episode")?stage_text("stage_info_episode",{{"n",card->value("episode",std::string())}}):std::string();
    const auto lane=T(card->value("lane",json()));
    const auto ja=meta.value("title_ja",std::string());
    const auto next=snap.value("map",true)?std::string():stage_text("stage_info_next");
    body+="<div class='lib-top si-top'>"+(next.empty() && episode.empty()?std::string():"<span class='si-ep'>"+next+(next.empty() || episode.empty()?"":" · ")+episode+"</span>")+
          "<h1>"+T(meta.value("title",json()))+"</h1>"+(locale=="ja" || ja.empty()?std::string():"<span class='si-ja'>"+escape(ja)+"</span>")+
          (lane.empty() && protagonist.empty()?std::string():"<span class='si-lane'>"+lane+(lane.empty() || protagonist.empty()?"":" · ")+(protagonist.empty()?std::string():label("stage_info_"+protagonist))+"</span>")+
          "</div><div class='si-cols'>";
    // Left: the hidden elements, each marked when any playthrough finished it (legacy.hpp).
    const auto& legacy=snap.contains("legacy")?snap["legacy"]:json::object();
    std::set<std::string> ever;
    for(const auto& id:legacy.value("ever",json::array()))ever.insert(id.get<std::string>());
    std::string secrets;unsigned shown=0,others=0;
    for(const auto& s:(*card)["secrets"]) {
        if(!mine(s)){++others;continue;}
        ++shown;
        const auto& st=status.contains(s.value("ref",""))?status[s.value("ref","")]:json::object();
        const auto mark=ever.contains(s.value("ref",""))?"<span class='si-tag ever'>"+label("stage_info_ever")+"</span>":std::string();
        secrets+="<div class='si-secret'><div class='si-line'><span class='si-name'>"+T(s.value("title",json()))+"</span>"+stage_status_chip(st,locale)+mark+"</div>"+
                 stage_paragraph(stage_info::text(s.value("text",json()),locale),"si-body");
        if(st.contains("counter") && st["counter"].is_object()) {
            const int value=st["counter"].value("value",0),of=st["counter"].value("of",1);
            const int percent=std::clamp(of>0?value*100/of:0,0,100);
            secrets+="<div class='si-meter'><span>"+stage_text("stage_info_kills")+"</span><div class='si-bar'><div style='width:"+std::to_string(percent)+"%;'></div></div><span>"+
                     std::to_string(value)+" / "+std::to_string(of)+"</span></div>";
        }
        secrets+="</div>";
    }
    if(!shown)secrets+="<div class='si-none'>"+label("stage_info_no_secrets")+"</div>";
    const auto finished=legacy.value("of",0)?"<span>"+stage_text("stage_info_legacy",{{"n",std::to_string(legacy.value("count",0))},{"m",std::to_string(legacy.value("of",0))}})+"</span>":std::string();
    body+="<div id='si-col:0' class='si-col'><div class='si-head'>"+label("stage_info_secrets")+
          (others?"<span>"+stage_text("stage_info_others",{{"n",std::to_string(others)}})+"</span>":std::string())+finished+"</div>"+secrets+"</div>";
    // Right: the enemies worth knowing about, their parts and retreats in one list.
    std::string enemies;shown=0;others=0;
    for(const auto& e:(*card)["enemies"]) {
        if(!mine(e)){++others;continue;}
        ++shown;
        std::string tags;
        if(e.value("third_party",false))tags+="<span class='si-tag third'>"+label("stage_info_third")+"</span>";
        if(e.value("retreat",false))tags+="<span class='si-tag retreat'>"+label("stage_info_retreat")+"</span>";
        const auto part=T(e.value("part",json()));
        enemies+="<div class='si-enemy'><div class='si-line'>"+(part.empty()?std::string():"<span class='si-part'>"+part+"</span>")+
                 "<span class='si-from'>"+T(e.value("from",json()))+"</span>"+tags+"</div>"+
                 (e.contains("note")?stage_paragraph(stage_info::text(e["note"],locale),"si-note"):std::string())+"</div>";
    }
    if(!shown)enemies+="<div class='si-none'>"+label("stage_info_no_enemies")+"</div>";
    body+="<div id='si-col:1' class='si-col'><div class='si-head'>"+label("stage_info_enemies")+
          (others?"<span>"+stage_text("stage_info_others",{{"n",std::to_string(others)}})+"</span>":std::string())+"</div>"+enemies+"</div></div>";
    return body+foot;
}
// An element's text broken into lines that fit it, in its own font (the caller lays out again).
void wrap_element(Rml::Element* e,const std::string& text) {
    auto* engine=Rml::GetFontEngineInterface();
    if(!e || !engine)return;
    const Rml::String language;
    const Rml::TextShapingContext shaping{language};
    const auto handle=e->GetFontFaceHandle();
    const float width=e->GetClientWidth();
    if(!handle || width<=0)return;
    std::string rml;
    for(const auto& line:text_wrap::lines(text,width,[&](const std::string& s){return float(engine->GetStringWidth(handle,Rml::StringView(s),shaping));}))
        rml+=(rml.empty()?"":"<br/>")+escape(line);
    e->SetInnerRML(rml);
}
// After layout: each paragraph broken into lines that fit its column.
void wrap_paragraphs(Rml::ElementDocument* doc) {
    if(!doc)return;
    for(size_t i=0;i<wrap_texts.size();++i)wrap_element(doc->GetElementById("wrap:"+std::to_string(i)),wrap_texts[i]);
    doc->UpdateDocument();
}
void wrap_paragraphs(){wrap_paragraphs(settings_doc);}
void stage_mark_column() {
    for(unsigned i=0;i<2;++i)if(auto* c=settings_doc?settings_doc->GetElementById("si-col:"+std::to_string(i)):nullptr)c->SetClass("focus",i==stage_column);
}
// Up and down scroll the chosen column; left, right, L and R choose the other one.
void stage_scroll_by(float dp) {
    if(auto* c=settings_doc?settings_doc->GetElementById("si-col:"+std::to_string(stage_column)):nullptr)c->SetScrollTop(c->GetScrollTop()+dp*context->GetDensityIndependentPixelRatio());
}
void stage_move(int dy,int dx) {
    if(dx){stage_column=dx<0?0:1;stage_mark_column();return;}
    if(dy)stage_scroll_by(dy*48.f);
}
void stage_turn(int){stage_column^=1;stage_mark_column();}
// The battle viewer (battle_viewer.hpp, docs/design/battle-viewer.md §9.4, the canvas design of
// 2026-10-04 after the Z special disc's): on the title beside Library and MOD. One page: 反
// (the defender, left, facing right) and 攻 (the attacker, right), each a card (its unit,
// pilot and scene) and a column of rows: unit, pilot, weapon, what happens when it is hit,
// scene; the song below. A row opens a box over the other half, so the side being chosen
// for stays in view and shows each choice as the keys reach it; 決定 keeps it, 戻る puts
// back what was there. As in the Z disc the unit comes first: its pilots are only those
// who may fly it, and a unit its pilot cannot fly brings its default pilot. A reaction the
// original could not show is greyed with the reason (battle-formulas.md: the shield and
// the sword are unit equipment and pilot skills, a parry needs a parryable weapon, a
// barrier its kind of weapon). Damage leaves 10 HP unless set. 戦闘開始 plays it through
// the title demo's own path; the page opens again when the battle is over.
std::atomic_bool viewer_open{};
// unit and weapon index the Library's lists; pilot is the actor itself, since the Library
// lists a repeated pilot record once and the battle plays that actor's own quotes.
struct ViewerSide{unsigned unit=0,pilot=0,weapon=0;};
std::array<ViewerSide,2> viewer_side{};   // 0 attacks (攻), 1 defends (反)
// What happens to each side when it is hit: side 1 by the attack, side 0 by the counter.
struct ViewerHit{unsigned reaction=0;int damage=-1;bool destroy=false;};   // damage -1: leave 10 HP
std::array<ViewerHit,2> viewer_hit{};
bool viewer_ready=false,viewer_counter=true;
std::array<unsigned,2> viewer_scene{12,12};   // harbor, both sides
int viewer_song=-1;                            // a サウンドセレクト row, -1 the attacker's
std::string viewer_picker,viewer_focus;        // the open box ("unit:0" etc.); the element to focus next
// What the page held when a box opened (戻る puts it back), the unit box's work page and the
// scene box's category.
struct ViewerState{std::array<ViewerSide,2> side;std::array<ViewerHit,2> hit;bool counter;std::array<unsigned,2> scene;int song;};
ViewerState viewer_saved{};
int viewer_page=0;
unsigned viewer_cat=0;
enum ViewerReaction:unsigned{hit,shield,barrier,dodge,bunshin,parry,reaction_count};
const char* viewer_reaction_keys[]={"hit","shield","barrier","dodge","bunshin","parry"};
// Who may fly each unit, and its default pilot (tools/content/battle_viewer_pilots.py: stage
// deployments, のりかえ categories, the unit's other forms; the default is the pair the
// stages deploy most), so every pairing has the quotes the game wrote for it.
struct ViewerCrew{unsigned unit,pilot;std::vector<unsigned> actors;};
const ViewerCrew viewer_crews[]={
#include "battle_viewer_pilots.inc"
};
const json& viewer_units();
// A MOD's new unit (its Library entry's copy_of) flies with the crew of the unit it copies:
// the table above is the ROM's, where that number may be some other unit's spare.
const ViewerCrew* viewer_crew(unsigned unit) {
    for(const auto& e:viewer_units())
        if(e.value("id",~0u)==unit){unit=e.value("copy_of",unit);break;}
    for(const auto& c:viewer_crews)if(c.unit==unit)return &c;
    return nullptr;
}
// A package's new character flies what the character it copies flies (its Library entry's copy_of).
const json& viewer_pilots();
unsigned viewer_as(unsigned actor) {
    if(actor<400)return actor;
    for(const auto& p:viewer_pilots())if(p.value("actor",~0u)==actor)return p.value("copy_of",actor);
    return actor;
}
bool viewer_flies(unsigned actor,unsigned unit) {
    const auto* crew=viewer_crew(unit);
    actor=viewer_as(actor);
    return crew && std::find(crew->actors.begin(),crew->actors.end(),actor)!=crew->actors.end();
}
bool viewer_flies_any(unsigned actor) {
    actor=viewer_as(actor);
    for(const auto& c:viewer_crews)if(std::find(c.actors.begin(),c.actors.end(),actor)!=c.actors.end())return true;
    return false;
}
const json& viewer_units(){return library::contents().at("units");}
const json& viewer_pilots(){return library::contents().at("pilots");}
const json& viewer_unit(unsigned s){return viewer_units()[std::min<size_t>(viewer_side[s].unit,viewer_units().size()-1)];}
// The Library entry an actor shows as: its own, or the one its record repeats ("twins").
const json* viewer_twin(const json& entry,unsigned actor) {
    const auto twins=entry.find("twins");
    if(twins==entry.end())return nullptr;
    for(const auto& t:*twins)if(t.value("actor",~0u)==actor)return &t;
    return nullptr;
}
int viewer_pilot_index(unsigned actor) {
    const auto& list=viewer_pilots();
    for(size_t i=0;i<list.size();++i)if(list[i].value("actor",~0u)==actor || viewer_twin(list[i],actor))return int(i);
    return -1;
}
// A repeated record shows as a copy of its entry with its own portrait (kept per language,
// as the Library rebuilds its contents).
const json& viewer_pilot_entry(unsigned actor) {
    static std::map<unsigned,json> copies;
    static std::string locale;
    const auto& entry=viewer_pilots()[size_t(std::max(viewer_pilot_index(actor),0))];
    const auto* twin=viewer_twin(entry,actor);
    if(!twin)return entry;
    if(locale!=localization::catalog().locale){copies.clear();locale=localization::catalog().locale;}
    auto [copy,added]=copies.try_emplace(actor);
    if(added) {
        copy->second=entry;copy->second["actor"]=actor;copy->second.erase("twins");copy->second.erase("art");
        if(twin->contains("art"))copy->second["art"]=twin->at("art");
    }
    return copy->second;
}
const json& viewer_pilot(unsigned s){return viewer_pilot_entry(viewer_side[s].pilot);}
// A unit's weapons without the map weapons (a map attack has no battle animation).
std::vector<const json*> viewer_weapons(unsigned s) {
    std::vector<const json*> list;
    for(const auto& w:viewer_unit(s).at("weapons")) {
        const auto& markers=w.value("markers",json::array());
        if(std::find(markers.begin(),markers.end(),"MAP")==markers.end())list.push_back(&w);
    }
    return list;
}
const json* viewer_weapon(unsigned s) {
    const auto list=viewer_weapons(s);
    return list.empty()?nullptr:list[std::min<size_t>(viewer_side[s].weapon,list.size()-1)];
}
// A new unit's weapon: the attacker's last (the finisher), the defender's strongest.
void viewer_default_weapon(unsigned s) {
    const auto list=viewer_weapons(s);
    viewer_side[s].weapon=0;
    if(list.empty())return;
    if(s==0){viewer_side[s].weapon=unsigned(list.size()-1);return;}
    for(size_t i=0;i<list.size();++i)if(list[i]->value("power",0u)>list[viewer_side[s].weapon]->value("power",0u))viewer_side[s].weapon=unsigned(i);
}
// A new unit keeps its pilot if they may fly it, else takes its default one.
void viewer_fit_pilot(unsigned s) {
    const unsigned unit=viewer_unit(s).value("id",0u);
    const auto* crew=viewer_crew(unit);
    if(crew && !viewer_flies(viewer_side[s].pilot,unit))viewer_side[s].pilot=crew->pilot;
}
// The first time: ゴッドガンダム and ドモン against マスターガンダム and 東方不敗.
void viewer_defaults() {
    if(viewer_ready || viewer_units().empty() || viewer_pilots().empty())return;
    viewer_ready=true;
    const auto find=[](const json& list,const char* field,unsigned id){
        for(size_t i=0;i<list.size();++i)if(list[i].value(field,~0u)==id)return unsigned(i);
        return 0u;
    };
    viewer_side[0]={find(viewer_units(),"id",1),4,0};
    viewer_side[1]={find(viewer_units(),"id",28),18,0};
    viewer_default_weapon(0);viewer_default_weapon(1);
}
// Side t hit by the other side's weapon: the locale key of why a reaction cannot be shown,
// empty when it can (docs/gameplay/battle-formulas.md, the defence order).
std::string viewer_gate(unsigned t,unsigned reaction) {
    const auto& unit=viewer_unit(t);
    const unsigned equipment=unit.value("equipment_bits",0u),abilities=unit.value("ability_bits",0u),skills=viewer_pilot(t).value("skill_bits",0u);
    const auto* weapon=viewer_weapon(t^1);
    const unsigned flags=weapon?weapon->value("flags",0u):0;
    switch(reaction) {
    case shield:return !(equipment&2)?"viewer_gate_no_shield":!(skills&2)?"viewer_gate_no_skill":"";
    case barrier:
        if((abilities&0x4000) && (skills&0x20))return "";               // aura barrier: any weapon
        if(!(abilities&(0x20|0x200|0x800)))return "viewer_gate_no_barrier";
        return flags&0x02?"":"viewer_gate_not_beam";                   // I-field, beam coat, planet defensor
    case bunshin:return abilities&0x163011?"":"viewer_gate_no_bunshin";
    case parry:return !(equipment&1)?"viewer_gate_no_sword":!(skills&1)?"viewer_gate_no_skill":!(flags&0x08)?"viewer_gate_unparryable":"";
    default:return "";
    }
}
unsigned viewer_reaction(unsigned t){return viewer_gate(t,viewer_hit[t].reaction).empty()?viewer_hit[t].reaction:unsigned(hit);}
bool viewer_unhurt(unsigned t){const auto r=viewer_reaction(t);return r==dodge || r==bunshin || r==parry || (t==0 && !viewer_counter);}
unsigned viewer_hp(unsigned t){return viewer_unit(t).value("hp",1u);}
unsigned viewer_damage(unsigned t) {
    if(viewer_unhurt(t))return 0;
    const unsigned hp=viewer_hp(t);
    if(viewer_hit[t].destroy)return hp;
    const int fallback=viewer_reaction(t)==barrier?0:int(hp)-10;
    return unsigned(std::clamp(viewer_hit[t].damage<0?fallback:viewer_hit[t].damage,0,int(hp)-1));
}
// The record's reaction code (§2.2): a barrier is held at 0 damage and broken above it.
int viewer_code(unsigned t) {
    const unsigned abilities=viewer_unit(t).value("ability_bits",0u),skills=viewer_pilot(t).value("skill_bits",0u);
    const bool broken=viewer_damage(t)>0;
    switch(viewer_reaction(t)) {
    case shield:return 0x11;
    case dodge:return 0x16;
    case parry:return 0x12;
    case bunshin:
        for(const auto [bit,code]:std::initializer_list<std::pair<unsigned,int>>{{0x20000,6},{0x1000,7},{0x2000,8},{0x1,9},{0x40000,0xA},{0x100000,0xB},{0x10,0xC}})
            if(abilities&bit)return code;
        return 0xC;
    case barrier:
        if((abilities&0x4000) && (skills&0x20))return broken?0xF:4;
        if(abilities&0x20)return broken?0xD:2;
        if(abilities&0x800)return broken?0x10:5;
        return broken?0xE:3;
    default:return -1;
    }
}
json viewer_choice() {
    json c;
    for(unsigned s=0;s<2;++s) {
        json side={{"unit",viewer_unit(s).at("id")},{"pilot",viewer_side[s].pilot}};
        if(const auto* w=viewer_weapon(s))side["weapon"]=w->at("number");
        c[s?"defender":"attacker"]=side;
    }
    c["reaction"]=viewer_code(1);c["damage"]=viewer_damage(1);c["destroy"]=viewer_damage(1)>=viewer_hp(1);
    c["counter"]=viewer_counter && viewer_weapon(1);
    c["counter_reaction"]=viewer_code(0);c["counter_damage"]=viewer_damage(0);c["counter_destroy"]=viewer_damage(0)>=viewer_hp(0);
    c["scene"]={viewer_scene[0],viewer_scene[1]};
    const auto songs=battle_viewer::songs();
    c["song"]=viewer_song>=0 && viewer_song<int(songs.size())?songs[size_t(viewer_song)].value("song",-1):-1;
    return c;
}
float viewer_card_height=150,viewer_col_width=380;
std::string viewer_kind(){return viewer_picker.substr(0,viewer_picker.find(':'));}
unsigned viewer_pick_side(){const auto colon=viewer_picker.find(':');return colon==std::string::npos?0u:unsigned(std::stoul(viewer_picker.substr(colon+1)));}
bool viewer_picking(const std::string& kind,unsigned s){return !viewer_picker.empty() && viewer_kind()==kind && viewer_pick_side()==s;}
std::string viewer_name(const json& e){return escape(e.value("name",std::string()));}
// A template's %1 and %2 (the template already escaped, the values too).
std::string viewer_fill(std::string text,const std::string& a,const std::string& b=std::string()) {
    if(const auto at=text.find("%1");at!=std::string::npos)text.replace(at,2,a);
    if(const auto at=text.find("%2");at!=std::string::npos)text.replace(at,2,b);
    return text;
}
std::string viewer_initial(const std::string& name) {
    if(name.empty())return {};
    const auto c=uint8_t(name[0]);
    return name.substr(0,c>=0xF0?4:c>=0xE0?3:c>=0xC0?2:1);
}
// A pilot's skills in a line: each one's first name.
std::string viewer_skills(const json& p) {
    std::string out;
    for(const auto& skill:p.value("skills",json::array())) {
        const auto& levels=skill.value("levels",json::array());
        if(levels.empty())continue;
        if(!out.empty())out+=" · ";
        out+=levels.front().value("name",std::string());
    }
    return out;
}
// The song the attacker brings (no song chosen), its row's text.
std::string viewer_attacker_song() {
    const int number=battle_viewer::default_song(viewer_unit(0).value("id",0u),viewer_side[0].pilot);
    for(const auto& row:battle_viewer::songs())if(row.value("song",-2)==number)return escape(row.value("text",std::string()));
    return label("viewer_song_keep");
}
int viewer_song_number(int row) {
    const auto songs=battle_viewer::songs();
    if(row>=0 && row<int(songs.size()))return songs[size_t(row)].value("song",-1);
    return battle_viewer::default_song(viewer_unit(0).value("id",0u),viewer_side[0].pilot);
}
std::string viewer_scene_key(unsigned i) {
    const auto scenes=battle_viewer::scenes();
    return scenes[std::min<size_t>(i,scenes.size()-1)].get<std::string>();
}
std::string viewer_scene_name(unsigned i){return label("viewer_scene_"+viewer_scene_key(i));}
// Ground, air or space: the scene box's tabs 1-3.
unsigned viewer_scene_cat(unsigned i) {
    const auto key=viewer_scene_key(i);
    return key=="space" || key=="moon" || key=="earth"?2:key=="sky" || key=="otherworld"?1:0;
}
const char* viewer_cat_keys[]={"viewer_cat_all","viewer_cat_ground","viewer_cat_air","viewer_cat_space"};
// A scene's thumbnail from the HD pack, w dp wide (16:9), empty without one. The
// thumbnails are 480-pixel JPEGs: always through the resampler, which decodes them (RmlUi's
// own loader does not).
std::string viewer_scene_img(unsigned i,float w,const std::string& style=std::string(),bool first=true) {
    const auto path=srw64::sprites::viewer_scene_image(viewer_scene_key(i));
    if(path.empty())return {};
    // On the picture thread (the page's stamp brings it in): read here, the two on the page held
    // the first opening up for a second on the Switch.
    const int px=std::min(dp_pixels(w),479);
    const auto src=image_async(path,px,true,first);
    const auto size="width:"+std::to_string(w)+"dp; height:"+std::to_string(w*9/16)+"dp;"+style;
    if(src.empty())return "<div class='lib-pending' data-key='"+escape(path+"@"+std::to_string(px))+"' style='"+size+"'></div>";
    return "<img src='"+escape(src)+"' style='"+size+"'/>";
}
// The unit box's pages: the works with a unit someone may fly, in the Library's order, and
// their units (one per id).
struct ViewerWork{int work;std::string name;std::vector<unsigned> units;};
const std::vector<ViewerWork>& viewer_works() {
    static std::vector<ViewerWork> cache;
    static std::string cached;
    const auto& list=viewer_units();
    const auto key=localization::catalog().locale+std::to_string(list.size());
    if(key==cached)return cache;
    cache.clear();
    std::set<unsigned> seen;
    for(size_t i=0;i<list.size();++i) {
        const auto& e=list[i];
        const unsigned id=e.value("id",~0u);
        if(!viewer_crew(id) || !seen.insert(id).second)continue;
        const int work=e.value("work",-1);
        auto w=std::find_if(cache.begin(),cache.end(),[&](const auto& x){return x.work==work;});
        if(w==cache.end())w=cache.insert(cache.end(),{work,work<0?localization::catalog().ui("library_work_other"):e.value("work_name",std::string()),{}});
        w->units.push_back(unsigned(i));
    }
    cached=key;
    return cache;
}
int viewer_work_of(unsigned unit) {
    const auto& works=viewer_works();
    for(size_t w=0;w<works.size();++w)
        if(std::find(works[w].units.begin(),works[w].units.end(),unit)!=works[w].units.end())return int(w);
    return 0;
}
// The BGM list by work: a song belongs to the work whose pilots and units play it (the
// pilots' table for those who fly, the units' table and the super modes' songs,
// battle_viewer.cpp). The songs no one brings to a battle are placed by hand: 愛の金字塔
// is ゴッドマーズ's, and the map and story music (30-49) is the game's own, so オリジナル;
// ゲッターロボ's theme goes to ゲッターロボ, though G's pilots carry it. Anything else goes
// last under 其他. In the list's order.
struct ViewerSongGroup{int work;std::string name;std::vector<size_t> rows;};
constexpr std::pair<int,int> viewer_song_works[]={{14,13},{24,23},{30,15},{31,15},{32,15},{33,15},{35,15},{36,15},{37,15},{38,15},
    {39,15},{40,15},{41,15},{42,15},{43,15},{44,15},{45,15},{46,15},{47,15},{48,15},{49,15}};
std::vector<ViewerSongGroup> viewer_song_groups() {
    static std::vector<ViewerSongGroup> cache;
    static std::string cached;
    const auto songs=battle_viewer::songs();
    const auto key=localization::catalog().locale+std::to_string(songs.size());
    if(key==cached)return cache;
    std::map<int,std::map<int,int>> votes;   // song -> work -> weight
    std::map<int,std::string> names;
    for(const auto& p:viewer_pilots()) {
        if(!viewer_flies_any(p.value("actor",~0u)))continue;   // story-only people (a resistance youth) would mislead
        const int work=p.value("work",-1),song=battle_viewer::pilot_song(p.value("actor",~0u));
        if(work>=0 && song>0){votes[song][work]+=2;names[work]=p.value("work_name",std::string());}
    }
    for(const auto& u:viewer_units()) {
        const int work=u.value("work",-1),song=battle_viewer::default_song(u.value("id",~0u),~0u);
        if(work>=0 && song>0){votes[song][work]+=1;names[work]=u.value("work_name",std::string());}
    }
    for(const auto& [song,work]:viewer_song_works) {
        votes[song]={{work,1}};
        if(!names.contains(work))
            for(const auto& p:viewer_pilots())if(p.value("work",-1)==work){names[work]=p.value("work_name",std::string());break;}
    }
    std::vector<ViewerSongGroup> groups;
    ViewerSongGroup other{-1,localization::catalog().ui("library_work_other"),{}};
    for(size_t i=0;i<songs.size();++i) {
        const auto found=votes.find(songs[i].value("song",-1));
        if(found==votes.end()){other.rows.push_back(i);continue;}
        const int work=std::max_element(found->second.begin(),found->second.end(),[](const auto& a,const auto& b){return a.second<b.second;})->first;
        auto group=std::find_if(groups.begin(),groups.end(),[&](const auto& g){return g.work==work;});
        if(group==groups.end())group=groups.insert(groups.end(),{work,names[work],{}});
        group->rows.push_back(i);
    }
    if(!other.rows.empty())groups.push_back(std::move(other));
    cache=std::move(groups);cached=key;
    return cache;
}
// Z's 大/中/小 damage: three quarters, half and a quarter of the HP.
int viewer_preset(unsigned t,unsigned k){const int hp=int(viewer_hp(t));return k==1?hp*3/4:k==2?hp/2:hp/4;}
// What happens to side t when it is hit, in a line: the reaction and the damage.
std::string viewer_summary(unsigned t) {
    if(t==0 && !viewer_counter)return label("viewer_counter_off");
    const auto r=viewer_reaction(t);
    std::string text=label(std::string("viewer_res_")+viewer_reaction_keys[r])+" · ";
    if(viewer_unhurt(t))return text+label("viewer_sum_unhurt");
    if(viewer_damage(t)>=viewer_hp(t))return text+label("viewer_destroy");
    text+=viewer_fill(label("viewer_sum_damage"),std::to_string(viewer_damage(t)));
    if(viewer_hit[t].damage<0 && r!=barrier)text+=label("viewer_sum_rest");
    return text;
}
std::string viewer_card(unsigned s) {
    const bool def=s==1;
    const float h=viewer_card_height,w=viewer_col_width,art=h-36,face=std::clamp(h*0.4f,52.f,96.f);
    const unsigned hp=viewer_hp(s),after=hp-viewer_damage(s);
    std::string body="<div class='vw-card "+std::string(def?"def":"att")+"' style='height:"+std::to_string(h)+"dp;'>";
    // The side's scene behind it, dimmed.
    // (A layer of its own: RmlUi clips a positioned element only by a positioned parent's own overflow.)
    if(const auto bg=viewer_scene_img(viewer_scene[s],w*1.1f," margin-top:"+std::to_string((h-w*1.1f*9/16)/2)+"dp;");!bg.empty())body+="<div class='bg'>"+bg+"</div><div class='shade'></div>";
    body+="<div class='role'>"+label(def?"viewer_defender":"viewer_attacker")+"</div><div class='art' style='height:"+std::to_string(art)+"dp;'>"+library_art(viewer_unit(s),art)+"</div>"
        "<div class='face' style='width:"+std::to_string(face)+"dp; height:"+std::to_string(face)+"dp;'>"+library_art(viewer_pilot(s),face-2)+"</div>";
    if(!viewer_picker.empty() && viewer_kind()!="song" && viewer_kind()!="result" && viewer_pick_side()==s)body+="<div class='badge'>"+label("viewer_previewing")+"</div>";
    body+="<div class='foot'><span class='hp'>HP</span><span class='hpv'>"+std::to_string(hp)+"</span><span class='hp'>→</span><span class='hpv"+
        std::string(after==0?" down":after<hp?" hurt":"")+"'>"+std::to_string(after)+"</span></div>";
    return body+"</div>";
}
// A row of a side's column: the key, the value, then anything else.
std::string viewer_cell(unsigned s,const std::string& what,const std::string& key,const std::string& value,const std::string& more=std::string(),const std::string& mid=std::string(),const std::string& before=std::string()) {
    const bool on=!viewer_picker.empty() && viewer_pick_side()==s && (viewer_kind()==what || (viewer_kind()=="weapon" && what=="counter_weapon") || (viewer_kind()=="scene" && what=="scenes"));
    return button("vw-"+what+":"+std::to_string(s),before+"<span class='k'>"+key+"</span>"+mid+"<span class='v fit'>"+value+"</span>"+more,on,false,"vw-cell");
}
std::string viewer_weapon_tag(const json& w) {
    const auto& markers=w.value("markers",json::array());
    if(markers.empty())return {};
    const bool melee=std::find(markers.begin(),markers.end(),"格")!=markers.end();
    return "<span class='t"+std::string(melee?" melee":"")+"'>"+escape(markers.front().get<std::string>())+"</span>";
}
std::string viewer_weapon_cell(unsigned s) {
    const std::string what=s?"counter_weapon":"weapon",key=label(s?"viewer_counter_weapon":"viewer_weapon");
    if(s==1 && !viewer_counter)return viewer_cell(1,what,key,label("viewer_counter_off"));
    const auto* w=viewer_weapon(s);
    if(!w)return viewer_cell(s,what,key,"–");
    return viewer_cell(s,what,key,escape(w->value("display_name",w->value("name",std::string()))),"",viewer_weapon_tag(*w));
}
std::string viewer_rows(unsigned s) {
    const auto& u=viewer_unit(s);
    const auto& p=viewer_pilot(s);
    std::string body=viewer_cell(s,"unit",label("viewer_unit"),viewer_name(u),u.contains("model")?"<span class='m'>"+escape(u.at("model").get<std::string>())+"</span>":std::string());
    const auto skills=viewer_skills(p);
    body+=viewer_cell(s,"pilot",label("viewer_pilot"),viewer_name(p),skills.empty()?std::string():"<span class='m'>"+escape(skills)+"</span>");
    body+=viewer_weapon_cell(s);
    // The reactions this side can show, lit (Z's 屏 貫 防).
    std::string gates="<span class='gates'>";
    for(const auto [r,key]:std::initializer_list<std::pair<unsigned,const char*>>{{shield,"viewer_gate_short_shield"},{barrier,"viewer_gate_short_barrier"},{parry,"viewer_gate_short_parry"}})
        gates+="<span class='"+std::string(viewer_gate(s,r).empty()?"lit":"")+"'>"+label(key)+"</span>";
    body+=viewer_cell(s,"result",label(s?"viewer_row_hit":"viewer_row_counter_hit"),viewer_summary(s),gates+"</span>");
    const auto thumb=viewer_scene_img(viewer_scene[s],40);
    body+=viewer_cell(s,"scenes",label("viewer_row_scene"),viewer_scene_name(viewer_scene[s]),"<span class='m'>"+label(viewer_cat_keys[1+viewer_scene_cat(viewer_scene[s])])+"</span>","",
        thumb.empty()?std::string():"<span class='thumb'>"+thumb+"</span>");
    return body;
}
// The line at the bottom: what the open box's choice does, else the page's keys.
std::string viewer_help() {
    const auto kind=viewer_kind();
    const unsigned s=viewer_pick_side();
    if(viewer_picker.empty())return label("viewer_hint");
    if(kind=="unit") {
        const auto pilot=viewer_name(viewer_pilot(s));
        return viewer_side[s].pilot==viewer_saved.side[s].pilot?viewer_fill(label("viewer_keep_pilot"),pilot):viewer_fill(label("viewer_help_unit_default"),pilot);
    }
    if(kind=="pilot")return viewer_fill(label("viewer_help_pilot"),viewer_name(viewer_unit(s)));
    if(kind=="weapon") {
        const auto* w=viewer_weapon(s);
        return label(w && (w->value("flags",0u)&0x08)?"viewer_help_weapon_parry":"viewer_help_weapon");
    }
    if(kind=="scene")return label("viewer_scene_note");
    if(kind=="song")return label(battle_viewer::listened()>=0?"viewer_listen_note":"viewer_help_song");
    return label(std::string("viewer_note_")+viewer_reaction_keys[viewer_reaction(s)]);
}
// A row of a box's list.
std::string viewer_li(int value,const std::string& cls,const std::string& icon,const std::string& text,const std::string& sub,const std::string& badge,bool on) {
    return button("vw-pick:"+std::to_string(value),(icon.empty()?std::string():"<span class='ico'>"+icon+"</span>")+"<span class='n fit'>"+text+"</span>"+
        (sub.empty()?std::string():"<span class='s fit'>"+sub+"</span>")+(badge.empty()?std::string():"<span class='badge'>"+badge+"</span>"),on,false,"vw-li"+cls);
}
std::string viewer_icon(const json& e,float box) {
    const auto art=library_art(e,box);
    return art.empty()?"<span class='ph'>"+escape(viewer_initial(e.value("name",std::string())))+"</span>":art;
}
// The scene box: each scene's three sizes queued together, one read of the file, so moving
// through the list finds the card's background there instead of a black card on the Switch.
void viewer_read_scenes() {
    static float read_for=0;
    if(read_for==viewer_col_width)return;
    read_for=viewer_col_width;
    for(unsigned i=0,count=unsigned(battle_viewer::scenes().size());i<count;++i) {
        const auto path=srw64::sprites::viewer_scene_image(viewer_scene_key(i));
        if(path.empty())continue;
        for(const float w:{62.f,viewer_col_width*1.1f,40.f})image_async(path,std::min(dp_pixels(w),479),true);
    }
}
// The box a row opens, over the other side (the song's over the defender's).
std::string viewer_popup() {
    const auto kind=viewer_kind();
    const unsigned s=viewer_pick_side();
    const bool song=kind=="song",left=song || s==0;
    std::string title,extra,pager,list;
    if(kind=="unit") {
        const auto& works=viewer_works();
        const auto& work=works[size_t(viewer_page)%works.size()];
        title=label("viewer_choose_unit");
        // The work, on a row of its own under the title (Z's).
        pager="<div class='vw-pager-row'>"+button("vw-page:-1","◀",false,false,"vw-pager")+"<span class='page fit'>"+escape(work.name)+"</span><span class='no'>"+
            std::to_string(size_t(viewer_page)%works.size()+1)+" / "+std::to_string(works.size())+"</span>"+button("vw-page:1","▶",false,false,"vw-pager")+"</div>";
        for(const unsigned i:work.units) {
            const auto& e=viewer_units()[i];
            list+=viewer_li(int(i),"",viewer_icon(e,30),viewer_name(e),e.contains("model")?escape(e.at("model").get<std::string>()):std::string(),
                i==viewer_saved.side[s].unit?label("viewer_badge_now"):std::string(),i==viewer_side[s].unit);
        }
    } else if(kind=="pilot") {
        const auto* crew=viewer_crew(viewer_unit(s).value("id",0u));
        const size_t count=crew?crew->actors.size():0;
        size_t rows=0;
        // A row per actor, with its own face. A repeated record whose main one flies the unit
        // too has the same name and figures, so it has a row only as the unit's default or the
        // pilot being shown.
        for(size_t n=0;n<count;++n) {
            const unsigned actor=crew->actors[n];
            const int i=viewer_pilot_index(actor);
            if(i<0)continue;
            const auto& e=viewer_pilot_entry(actor);
            const unsigned main=viewer_pilots()[size_t(i)].value("actor",~0u);
            if(main!=actor && viewer_flies(main,crew->unit) && actor!=crew->pilot && actor!=viewer_side[s].pilot && actor!=viewer_saved.side[s].pilot)continue;
            const bool now=actor==viewer_saved.side[s].pilot;
            list+=viewer_li(int(actor),"",viewer_icon(e,30),viewer_name(e),escape(viewer_skills(e)),now?label("viewer_badge_now"):actor==crew->pilot?label("viewer_badge_default"):std::string(),actor==viewer_side[s].pilot);
            ++rows;
        }
        // A package's new characters (400 up) are in no ROM crew: each follows the one it copies.
        if(crew)
            for(const auto& e:viewer_pilots()) {
                const unsigned actor=e.value("actor",~0u);
                if(actor<400 || actor==~0u || !viewer_flies(actor,crew->unit))continue;
                list+=viewer_li(int(actor),"",viewer_icon(e,30),viewer_name(e),escape(viewer_skills(e)),actor==viewer_saved.side[s].pilot?label("viewer_badge_now"):std::string(),actor==viewer_side[s].pilot);
                ++rows;
            }
        title=viewer_fill(label("viewer_choose_pilot_crew"),viewer_name(viewer_unit(s)),std::to_string(rows));
    } else if(kind=="weapon") {
        title=label(s?"viewer_choose_counter_weapon":"viewer_choose_weapon");
        const auto weapons=viewer_weapons(s);
        for(size_t i=0;i<weapons.size();++i) {
            const auto& w=*weapons[i];
            std::string sub;
            for(const auto& m:w.value("markers",json::array()))if(m!="格" && m!="射")sub+=escape(m.get<std::string>())+" ";
            if(w.contains("unlock"))sub+=label("library_unlock")+" ";
            if(w.value("combo",false))sub+=label("library_combo")+" ";
            sub+=std::to_string(w.value("power",0u));
            list+=viewer_li(int(i),"","",viewer_weapon_tag(w)+" "+escape(w.value("display_name",w.value("name",std::string()))),sub,
                i==viewer_saved.side[s].weapon?label("viewer_badge_now"):std::string(),i==viewer_side[s].weapon);
        }
    } else if(kind=="scene") {
        viewer_read_scenes();
        title=label("viewer_choose_scene");
        const unsigned count=unsigned(battle_viewer::scenes().size());
        for(unsigned i=0;i<count;++i) {
            if(viewer_cat && viewer_scene_cat(i)!=viewer_cat-1)continue;
            const auto thumb=viewer_scene_img(i,62,{},false);
            list+=viewer_li(int(i)," scene",thumb.empty()?"<span class='ph'>"+viewer_initial(viewer_scene_name(i))+"</span>":thumb,viewer_scene_name(i),label(viewer_cat_keys[1+viewer_scene_cat(i)]),
                i==viewer_saved.scene[s]?label("viewer_badge_now"):std::string(),i==viewer_scene[s]);
        }
    } else if(song) {
        title=label("viewer_choose_song");
        const bool listening=battle_viewer::listened()>=0;
        extra=button("vw-listen","<span>"+std::string(listening?"■ ":"▶ ")+label(listening?"viewer_listen_stop":"viewer_listen")+"</span>",listening,false,"vw-listen");
        const auto songs=battle_viewer::songs();
        list+=viewer_li(-1," auto","","<span class='t melee'>"+label("viewer_song_attacker")+"</span> "+viewer_attacker_song(),"",std::string(),viewer_song<0);
        for(const auto& group:viewer_song_groups()) {
            list+="<div class='vw-song-group'>"+escape(group.name)+"</div>";
            for(const size_t i:group.rows) {
                char no[8];std::snprintf(no,sizeof no,"%02zu",i+1);
                list+=viewer_li(int(i)," song","",std::string(no)+"　"+escape(songs[i].value("text",std::string())),"",int(i)==viewer_saved.song?label("viewer_badge_now"):std::string(),int(i)==viewer_song);
            }
        }
    } else title=label(s?"viewer_choose_result_def":"viewer_choose_result_att");
    std::string body="<div id='vw-pop' class='vw-pop "+std::string(left?"left":"right")+"' style='width:"+std::to_string(viewer_col_width+2)+"dp;'><div class='vw-pop-head'>"
        "<div class='role"+std::string(song || s==1?" def":"")+"'>"+(song?std::string("BGM"):label(s?"viewer_defender":"viewer_attacker"))+"</div><div class='ttl fit'>"+title+"</div><div class='gap'></div>"+extra+"</div>"+pager;
    if(kind=="scene") {
        body+="<div class='vw-cats'>";
        for(unsigned c=0;c<4;++c)body+=button("vw-cat:"+std::to_string(c),label(viewer_cat_keys[c]),c==viewer_cat);
        body+="</div>";
    }
    if(kind=="result") {
        // Z's two lists: what happens, then how much.
        const unsigned t=s;
        const bool live=t==1 || viewer_counter,still=viewer_unhurt(t);
        body+="<div class='vw-resbox'><div class='col'><div class='h'>"+label("viewer_res_title")+"</div>";
        if(t==0)body+="<div class='seg'>"+button("vw-counter:0",label("viewer_counter_off"),!viewer_counter)+button("vw-counter:1",label("viewer_counter_on"),viewer_counter)+"</div>";
        for(unsigned r=0;r<reaction_count;++r) {
            const auto gate=viewer_gate(t,r);
            body+=button("vw-react:"+std::to_string(t)+":"+std::to_string(r),"<span>"+label(std::string("viewer_res_")+viewer_reaction_keys[r])+"</span><span class='g'></span>"+
                (gate.empty()?std::string():"<span class='s'>"+label(gate)+"</span>"),live && r==viewer_reaction(t),!live || !gate.empty(),"vw-opt");
        }
        body+="</div><div class='col dmg'><div class='h'>"+label("viewer_dmg_title")+"</div>";
        const auto& h=viewer_hit[t];
        const auto preset=[&](unsigned k,const std::string& text,const std::string& sub,bool on){
            return button("vw-preset:"+std::to_string(t)+":"+std::to_string(k),"<span>"+text+"</span><span class='g'></span><span class='s'>"+sub+"</span>",on && !still,still,"vw-opt");
        };
        body+=preset(0,label("viewer_rest"),label("viewer_default"),h.damage<0 && !h.destroy);
        body+=preset(1,label("viewer_dmg_big"),viewer_fill(label("viewer_dmg_left"),"25"),!h.destroy && h.damage==viewer_preset(t,1));
        body+=preset(2,label("viewer_dmg_mid"),viewer_fill(label("viewer_dmg_left"),"50"),!h.destroy && h.damage==viewer_preset(t,2));
        body+=preset(3,label("viewer_dmg_small"),viewer_fill(label("viewer_dmg_left"),"75"),!h.destroy && h.damage==viewer_preset(t,3));
        body+=preset(4,label("viewer_destroy"),"",h.destroy);
        const unsigned damage=viewer_damage(t);
        const auto step=[&](int by){return button("vw-dmg:"+std::to_string(t)+":"+std::to_string(by),(by>0?"+":"−")+std::to_string(std::abs(by)),false,still);};
        body+="<div class='gap'></div><div class='dmgv"+std::string(damage>=viewer_hp(t)?" down":"")+"'>"+(still?std::string("–"):std::to_string(damage))+"</div>"
            "<div class='steps'>"+step(-1000)+step(-100)+step(100)+step(1000)+"</div></div></div>";
    } else body+="<div id='vw-list' class='vw-plist'>"+list+"</div>";
    body+="<div class='vw-pop-foot'><div class='set-hint fit'>"+label(song?"viewer_song_hint":kind=="unit" || kind=="scene"?"viewer_pop_hint_page":"viewer_pop_hint")+"</div>"+button("vw-cancel",label("viewer_back"))+button("vw-confirm",label("viewer_confirm"),false,false,"vw-start")+"</div></div>";
    return body;
}
std::string viewer_panel() {
    // The panel in dp (96 % x 94 % of the window, at most 1180 x 760): the columns share its
    // width, and the cards take the height the rows and bars leave.
    const float panel_h=std::min(760.f,float(pixels_h)/ui_density*0.94f),panel_w=std::min(1180.f,float(pixels_w)/ui_density*0.96f);
    viewer_card_height=std::clamp(panel_h-318.f,130.f,420.f);
    viewer_col_width=(panel_w-28-24)/2;
    std::string song=viewer_song>=0 && viewer_song<int(battle_viewer::songs().size())?escape(battle_viewer::songs()[size_t(viewer_song)].value("text",std::string())):std::string();
    const bool attacker_song=song.empty();
    if(attacker_song)song=viewer_attacker_song();
    std::string body="<div class='set-shade solid'><div class='set-panel vw-panel'><div class='vw-top'><div class='vw-title'>"+label("viewer_title")+"</div><div class='vw-sub'>BATTLE VIEWER</div>"
        "<div class='vw-roles'><span class='r def'>"+label("viewer_defender")+"</span>"+button("vw-swap",label("viewer_swap"),false,false,"vw-swap")+"<span class='r att'>"+label("viewer_attacker")+"</span></div></div>"
        "<div id='set-body' class='vw-body'><div class='vw-cols'><div class='vw-col'>"+viewer_card(1)+viewer_rows(1)+"</div><div class='vw-colgap'></div><div class='vw-col'>"+viewer_card(0)+viewer_rows(0)+"</div></div>"+
        button("vw-songs","<span class='k'>BGM</span><span class='t'>『"+song+"』</span>"+(attacker_song?"<span class='k'>"+label("viewer_song_attacker")+"</span>":std::string()),viewer_kind()=="song",false,"vw-bgm")+
        "</div><div class='set-foot'><div class='vw-help fit'>"+viewer_help()+"</div>"+button("settings-close",label("settings_close"))+button("vw-start",label("viewer_start"),false,false,"vw-start")+"</div>";
    if(!viewer_picker.empty())body+=viewer_popup();
    return body+"</div></div>";
}
void viewer_listen(bool on){battle_viewer::listen_song(on?viewer_song_number(viewer_song):-1);}
// The row a box belongs to, focused again when it closes.
std::string viewer_row_id() {
    const auto kind=viewer_kind();
    const auto side=std::to_string(viewer_pick_side());
    if(kind=="song")return "vw-songs";
    if(kind=="scene")return "vw-scenes:"+side;
    if(kind=="weapon")return side=="1"?"vw-counter_weapon:1":"vw-weapon:0";
    return "vw-"+kind+":"+side;
}
void viewer_close_picker() {
    viewer_focus=viewer_row_id();
    battle_viewer::listen_song(-1);
    viewer_picker.clear();
}
// 戻る: the page as the box found it.
void viewer_cancel_picker() {
    viewer_side=viewer_saved.side;viewer_hit=viewer_saved.hit;viewer_counter=viewer_saved.counter;viewer_scene=viewer_saved.scene;viewer_song=viewer_saved.song;
    viewer_close_picker();
}
void viewer_open_picker(const std::string& kind,unsigned s) {
    if(!viewer_picker.empty())viewer_close_picker();   // another row: the open box's choice stays
    viewer_saved={viewer_side,viewer_hit,viewer_counter,viewer_scene,viewer_song};
    viewer_picker=kind+":"+std::to_string(s);
    viewer_page=viewer_work_of(viewer_side[s].unit);viewer_cat=0;
    if(kind=="result")viewer_focus="vw-react:"+std::to_string(s)+":"+std::to_string(viewer_reaction(s));
    else viewer_focus="vw-pick:"+std::to_string(kind=="unit"?int(viewer_side[s].unit):kind=="pilot"?int(viewer_side[s].pilot):kind=="weapon"?int(viewer_side[s].weapon):
                                                kind=="scene"?int(viewer_scene[s]):viewer_song);
}
// A list row reached or tapped: the page shows it at once. Tapping (or A on) the row
// already shown keeps it and closes the box.
void viewer_pick(int i,bool confirm) {
    const auto kind=viewer_kind();
    const unsigned s=viewer_pick_side();
    viewer_focus="vw-pick:"+std::to_string(i);
    const int now=kind=="unit"?int(viewer_side[s].unit):kind=="pilot"?int(viewer_side[s].pilot):kind=="weapon"?int(viewer_side[s].weapon):kind=="scene"?int(viewer_scene[s]):viewer_song;
    if(i==now){if(confirm)viewer_close_picker();return;}
    if(kind=="unit") {
        // From what the box found: its pilot if they may fly it, else the unit's default.
        viewer_side[s].unit=unsigned(i);viewer_side[s].pilot=viewer_saved.side[s].pilot;viewer_fit_pilot(s);
        if(viewer_side[s].unit==viewer_saved.side[s].unit){viewer_side[s].weapon=viewer_saved.side[s].weapon;viewer_hit=viewer_saved.hit;}
        else{viewer_default_weapon(s);viewer_hit[s].damage=-1;}   // its HP differs; 撃墜 and the reactions stay (gated when shown)
    } else if(kind=="pilot")viewer_side[s].pilot=unsigned(i);
    else if(kind=="weapon")viewer_side[s].weapon=unsigned(i);
    else if(kind=="scene")viewer_scene[s]=unsigned(i);
    else if(kind=="song"){viewer_song=i;if(battle_viewer::listened()>=0)viewer_listen(true);}   // listening follows
}
// The unit box's next or previous work, its first unit shown.
void viewer_turn_page(int step) {
    const auto& works=viewer_works();
    viewer_page=(viewer_page+int(works.size())+step)%int(works.size());
    viewer_pick(int(works[size_t(viewer_page)].units.front()),false);
}
// The scene box's category: the scene stays if it is in it, else its first is shown.
void viewer_set_cat(unsigned cat) {
    viewer_cat=cat%4;
    const unsigned s=viewer_pick_side(),count=unsigned(battle_viewer::scenes().size());
    if(!viewer_cat || viewer_scene_cat(viewer_scene[s])==viewer_cat-1){viewer_focus="vw-pick:"+std::to_string(viewer_scene[s]);return;}
    for(unsigned i=0;i<count;++i)if(viewer_scene_cat(i)==viewer_cat-1){viewer_pick(int(i),false);return;}
}
void viewer_choose(const std::string& id) {
    const auto arg=[&](size_t from){return std::stoi(id.substr(from));};
    viewer_focus=id;
    for(const char* kind:{"unit","pilot","weapon","counter_weapon","result","scenes"})
        if(const std::string prefix=std::string("vw-")+kind+":";id.starts_with(prefix)) {
            const std::string_view k=kind;
            if(k=="counter_weapon" && !viewer_counter){viewer_counter=true;return;}
            viewer_open_picker(k=="counter_weapon"?"weapon":k=="scenes"?"scene":kind,unsigned(arg(prefix.size())));
            return;
        }
    if(id=="vw-songs"){viewer_open_picker("song",0);return;}
    if(id.starts_with("vw-pick:") && !viewer_picker.empty()){viewer_pick(arg(8),true);return;}
    if(id=="vw-confirm"){viewer_close_picker();return;}
    if(id=="vw-cancel"){viewer_cancel_picker();return;}
    if(id.starts_with("vw-page:")){viewer_turn_page(arg(8));return;}
    if(id.starts_with("vw-cat:")){viewer_set_cat(unsigned(arg(7)));return;}
    if(id=="vw-listen") {   // C-left keeps the focus on the song
        if(auto* focus=context->GetFocusElement();focus && !focus->GetId().empty())viewer_focus=focus->GetId();
        viewer_listen(battle_viewer::listened()<0);
        return;
    }
    if(id=="vw-swap"){std::swap(viewer_side[0],viewer_side[1]);std::swap(viewer_scene[0],viewer_scene[1]);std::swap(viewer_hit[0],viewer_hit[1]);viewer_default_weapon(0);viewer_default_weapon(1);return;}
    if(id.starts_with("vw-react:")){const unsigned t=id[9]=='1';viewer_hit[t]={unsigned(arg(11))%reaction_count,-1,false};return;}
    if(id.starts_with("vw-preset:")) {
        const unsigned t=id[10]=='1',k=unsigned(arg(12));
        viewer_hit[t].destroy=k==4;
        viewer_hit[t].damage=k==0 || k==4?-1:viewer_preset(t,k);
        return;
    }
    if(id.starts_with("vw-dmg:")) {
        const unsigned t=id[7]=='1';
        viewer_hit[t].damage=std::clamp(int(viewer_damage(t))+arg(9),0,int(viewer_hp(t))-1);viewer_hit[t].destroy=false;
        return;
    }
    if(id.starts_with("vw-counter:")){viewer_counter=id.back()=='1';return;}
    if(id=="vw-start" && viewer_title() && !battle_viewer::busy()) {
        try{battle_viewer::request({{"choice",viewer_choice()}});}
        catch(const std::exception& error){notices::post("viewer",error.what());return;}
        physical_held=held();viewer_open=false;settings_open=false;
    }
}
std::string viewer_stamp() {
    std::string stamp=viewer_picker+"|"+std::to_string(viewer_page)+","+std::to_string(viewer_cat)+","+std::to_string(battle_viewer::listened()>=0)+"|"+std::to_string(viewer_counter)+"|"+
        std::to_string(viewer_scene[0])+","+std::to_string(viewer_scene[1])+"|"+std::to_string(viewer_song);
    for(const auto& s:viewer_side)stamp+="|"+std::to_string(s.unit)+","+std::to_string(s.pilot)+","+std::to_string(s.weapon);
    for(const auto& h:viewer_hit)stamp+="|"+std::to_string(h.reaction)+","+std::to_string(h.damage)+","+std::to_string(h.destroy);
    return stamp+"|"+std::to_string(battle_viewer::songs().size());
}
// Keys and the controller: the nearest button that way (in the open box, else on the
// page); left and right stay in the row. Reaching a list row shows it; in the unit box,
// left and right with nothing there turn the work.
void viewer_move(int dy,int dx) {
    if(!settings_doc)return;
    Rml::ElementList all;
    if(auto* pop=settings_doc->GetElementById("vw-pop"))pop->QuerySelectorAll(all,"button");
    else settings_doc->QuerySelectorAll(all,"button");
    std::erase_if(all,[](Rml::Element* b){return b->HasAttribute("disabled");});
    auto* focus=context->GetFocusElement();
    if(!focus || std::find(all.begin(),all.end(),focus)==all.end()) {
        if(!all.empty()){all.front()->Focus();all.front()->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));}
        return;
    }
    struct Box{float l,t,r,b;};
    const auto box=[](Rml::Element* e){
        const auto at=e->GetAbsoluteOffset(Rml::BoxArea::Border);const auto size=e->GetBox().GetSize(Rml::BoxArea::Border);
        return Box{at.x,at.y,at.x+size.x,at.y+size.y};
    };
    const auto from=box(focus);
    Rml::Element* best=nullptr;float score=1e9f;
    for(auto* e:all) {
        if(e==focus)continue;
        const auto b=box(e);
        float along,across;
        if(dx) {
            if(dx>0?(b.l+b.r)<=(from.l+from.r)+2:(b.l+b.r)>=(from.l+from.r)-2)continue;
            along=dx>0?b.l-from.r:from.l-b.r;
            across=std::max(0.f,std::max(b.t,from.t)-std::min(b.b,from.b));
            if(across>0)continue;   // left and right stay in the row
        } else {
            if(dy>0?(b.t+b.b)<=(from.t+from.b)+2:(b.t+b.b)>=(from.t+from.b)-2)continue;
            along=dy>0?b.t-from.b:from.t-b.b;
            across=std::max(0.f,std::max(b.l,from.l)-std::min(b.r,from.r));
        }
        const float value=std::max(along,0.f)+across*3;
        if(value<score){score=value;best=e;}
    }
    if(!best) {
        if(dx && viewer_kind()=="unit" && focus->GetId().starts_with("vw-pick:"))viewer_turn_page(dx);
        return;
    }
    best->Focus();best->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
    if(const auto id=best->GetId();id.starts_with("vw-pick:") && !viewer_picker.empty())viewer_pick(std::stoi(id.substr(8)),false);
}
// On the Switch a step in the unit list made the page again: 55 ms. There it takes only what
// changed (refresh). A picture that arrives goes in as the <img> the page will ask for next,
// in the element and in the source refresh compares with, so the two stay the same page.
void fill_pending_source(Rml::ElementDocument* doc) {
    const auto source=document_sources.find(doc);
    if(source==document_sources.end())return;
    Rml::ElementList pending;doc->QuerySelectorAll(pending,".lib-pending");
    for(auto* place:pending) {
        const auto key=place->GetAttribute<Rml::String>("data-key","");
        const auto found=images.find(key);
        if(found==images.end())continue;
        const auto style=place->GetAttribute<Rml::String>("style","");
        const auto was="<div class='lib-pending' data-key='"+escape(key)+"' style='"+style+"'></div>";
        const auto at=source->second.find(was);
        if(at==std::string::npos)continue;   // the next refresh brings it
        const auto now="<img src='"+escape(found->second)+"' style='"+style+"'/>";
        auto* parent=place->GetParentNode();
        auto* holder=parent->InsertBefore(doc->CreateElement("div"),place);
        holder->SetInnerRML(now);
        if(holder->GetNumChildren()==1)parent->InsertBefore(holder->RemoveChild(holder->GetChild(0)),place);
        parent->RemoveChild(holder);parent->RemoveChild(place);
        source->second.replace(at,was.size(),now);
    }
}
#ifdef __SWITCH__
constexpr bool viewer_in_place=true;
#else
constexpr bool viewer_in_place=false;
#endif
void viewer_sync() {
    viewer_defaults();
    const auto stamp="viewer"+viewer_stamp()+localization::catalog().locale+std::to_string(hd_portraits())+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
    static uint64_t viewer_pictures=0;   // pictures::serial when the page was made
    if(settings_doc && stamp==settings_stamp) {
        if(viewer_pictures!=pictures::serial) {
            viewer_pictures=pictures::serial;
            if(viewer_in_place)fill_pending_source(settings_doc);else fill_pending(settings_doc);
        }
        settings_doc->PullToFront();
        return;
    }
    viewer_pictures=pictures::serial;
    auto* focused=context->GetFocusElement();
    const std::string focus_id=!viewer_focus.empty()?viewer_focus:settings_doc && focused && focused->GetOwnerDocument()==settings_doc?focused->GetId():std::string();
    // The open list keeps its scroll through the rebuild a choice makes.
    static std::string list_picker;
    float scroll=-1;
    if(auto* list=settings_doc?settings_doc->GetElementById("vw-list"):nullptr;list && list_picker==viewer_picker)scroll=list->GetScrollTop();
    list_picker=viewer_picker;
    const bool in_place=viewer_in_place && settings_doc && settings_stamp.starts_with("viewer");
    if(!in_place)document_close(settings_doc);
    settings_stamp=stamp;settings_built=-1;viewer_focus.clear();
    auto* const before=settings_doc;
    if(in_place)refresh(settings_doc,viewer_panel(),true,true);else settings_doc=document(viewer_panel(),true,true);
    if(settings_doc!=before){settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();}
    else settings_doc->PullToFront();
    settings_doc->UpdateDocument();
    if(auto* list=settings_doc->GetElementById("vw-list");list && scroll>=0)list->SetScrollTop(scroll);
    auto* focus=focus_id.empty()?nullptr:settings_doc->GetElementById(focus_id);
    if(focus && focus->HasAttribute("disabled"))focus=nullptr;
    if(!focus && !pointer_mode) {
        focus=settings_doc->GetElementById(viewer_picker.empty()?"vw-start":"vw-confirm");
        if(auto* list=viewer_picker.empty()?nullptr:settings_doc->GetElementById("vw-list");list && list->GetNumChildren())
            for(int n=0;n<list->GetNumChildren();++n)if(list->GetChild(n)->GetTagName()=="button"){focus=list->GetChild(n);break;}
    }
    if(focus){focus->Focus();focus->ScrollIntoView(Rml::ScrollIntoViewOptions(scroll>=0?Rml::ScrollAlignment::Nearest:Rml::ScrollAlignment::Center));}
}
void settings_sync() {
    const auto stage_opening=stage_info::want(settings_open && stage_open);
    if(!settings_open || !library_open)document_close(library_detail_doc);
    // A map movie stops (and the title's song comes back) when its page goes.
    if(movie_active && !(settings_open && library_open && library_tab==2)){map_movie::stop();movie_active=false;}
#ifdef __ANDROID__
    if(!settings_open)hd_import_confirm=false;
#endif
    if(!settings_open){update_ask_open=false;resume_ask_open=false;quick_load_ask_open=false;title_return_ask_open=false;quit_ask_open=false;mod_open=false;library_open=false;stage_open=false;viewer_open=false;viewer_picker.clear();battle_viewer::listen_song(-1);document_close(settings_doc);settings_stamp.clear();settings_built=-1;return;}
    // The touch layout screen takes the settings' place, and they come back behind it.
    if(touch_edit_on()){document_close(settings_doc);settings_stamp.clear();settings_built=-1;return;}
#ifdef __ANDROID__
    mod_pick_poll();   // before the MOD page's early return below, which keeps an unchanged page as it is
#endif
    if(viewer_open){viewer_sync();return;}
    if(web_link_ask_open) {
        const auto stamp="web-link"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(web_link_ask_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        if(!pointer_mode)settings_focus_first();
        return;
    }
    if(quit_ask_open) {
        const auto stamp="quit"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(quit_ask_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        if(!pointer_mode)settings_focus_first();
        return;
    }
    if(title_return_ask_open) {
        const auto stamp="title-return"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(title_return_ask_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        if(!pointer_mode)settings_focus_first();
        return;
    }
    if(resume_ask_open) {
        const auto stamp="resume"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(resume_ask_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        if(!pointer_mode)settings_focus_first();
        return;
    }
    if(quick_load_ask_open) {
        const auto stamp="quick-load"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(quick_load_ask_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        if(!pointer_mode)settings_focus_first();
        return;
    }
    if(update_ask_open && !library_open && !mod_open) {
        const auto stamp="update-ask"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(update_ask_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        if(!pointer_mode)settings_focus_first();
        return;
    }
    if(library_open) {
        const auto stamp="library"+std::to_string(library_tab)+localization::catalog().locale+std::to_string(hd_portraits())+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density);
        if(settings_doc && stamp==settings_stamp) {
            if(library_pictures!=pictures::serial){library_pictures=pictures::serial;fill_pending(library_detail_doc);}
            if(library_tab==2)library_movie_sync();
            settings_doc->PullToFront();
            if(library_detail_doc)library_detail_doc->PullToFront();
            return;
        }
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();library_pictures=pictures::serial;
        settings_doc=document(library_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        library_detail_open();
        auto* tab=settings_doc->GetElementById("lib-tab:"+std::to_string(library_tab));
        if(library_tab_focus && tab)tab->Focus();
        else library_select(library_index[library_tab],!pointer_mode);
        library_tab_focus=false;
        return;
    }
    if(stage_open) {
        const auto snap=stage_info::snapshot();
        // Only what was read since this opening: never a frame of the last stage's page.
        if(snap.value("opening",uint64_t{})!=stage_opening){document_close(settings_doc);settings_stamp.clear();return;}
        const auto stamp="stage"+localization::catalog().locale+std::to_string(pad_mode)+frame_stamp()+std::to_string(ui_density)+std::to_string(quick_load::usable())+snap.dump();
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        // Rebuilt when a status changes: each column keeps its place.
        std::array<float,2> scroll{};
        for(unsigned i=0;i<2;++i)if(auto* c=settings_doc?settings_doc->GetElementById("si-col:"+std::to_string(i)):nullptr)scroll[i]=c->GetScrollTop();
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(stage_panel(snap),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        wrap_paragraphs();
        for(unsigned i=0;i<2;++i)if(auto* c=settings_doc->GetElementById("si-col:"+std::to_string(i)))c->SetScrollTop(scroll[i]);
        stage_mark_column();
        return;
    }
    if(mod_open) {
        const auto stamp="mod"+std::to_string(mod_page)+"-"+std::to_string(mod_revision.load())+std::to_string(mod_installing.load())+mod_remove_pending+
#ifdef __ANDROID__
            std::to_string(mod_pick_pending)+android_player_folder()+
#endif
            localization::catalog().locale+window_stamp()+std::to_string(on_title())+
            std::to_string(presentation::image_mode.requested())+std::to_string(presentation::image_mode.enabled())+dialogue::text_summary().dump();
        if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
        auto* focused=context->GetFocusElement();
        const std::string focus_id=!settings_focus.empty()?settings_focus:settings_doc && focused && focused->GetOwnerDocument()==settings_doc?focused->GetId():std::string();
        document_close(settings_doc);settings_stamp=stamp;settings_built=-1;settings_focus.clear();
        settings_doc=document(mod_panel(),true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
        settings_doc->UpdateDocument();
        wrap_paragraphs();
        auto* focus=focus_id.empty() || focus_id=="first"?nullptr:settings_doc->GetElementById(focus_id);
        if(focus){focus->Focus();focus->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));}
        else if(focus_id=="first" || !pointer_mode)settings_focus_first();
        return;
    }
    if(settings_built<0) {
        // Opening: the page the window was last left on.
        const auto saved=settings::settings_page();
        settings_page=0;
        for(unsigned i=0;i<std::size(settings_pages);++i)if(saved==settings_pages[i])settings_page=i;
    }
#ifdef __ANDROID__
    save_export_poll();
    report_export_poll();
#endif
    const auto stamp=localization::catalog().locale+localization::catalog().revision+std::to_string(rules::active_fixes())+std::to_string(presentation::image_mode.requested())+settings::battle_ui_name(settings::battle_ui())+settings::ui_size_name(settings::ui_size())+std::to_string(settings::wide_picture())+std::to_string(settings::native_intermission_ui())+std::to_string(settings::unified_weapon_upgrades())+
        std::to_string(settings::native_name_entry_ui())+std::to_string(settings::native_title_ui())+std::to_string(settings::hd_map_unit_icons())+std::to_string(settings::msaa())+std::to_string(settings::show_fps())+std::to_string(settings::fullscreen_on_launch())+settings::refresh_rate_name(settings::refresh_rate())+std::to_string(settings::game_speed_level())+std::to_string(settings::dialogue_hints_always())+std::to_string(settings::mouse_controls())+std::to_string(settings::mod_music())+"/"+std::to_string(settings::mod_music_volume())+"/"+std::to_string(settings::mod_voice())+"/"+std::to_string(settings::mod_voice_volume())+"/"+settings::mod_voice_speed()+"/"+std::to_string(settings::mod_voice_wait())+"/"+std::to_string(settings::dialogue_font_size())+"/"+std::to_string(settings_page)+
        std::to_string(presentation::image_mode.enabled())+[]{const auto f=settings::renderer_features();return std::to_string(f.interpolation)+std::to_string(f.msaa)+std::to_string(f.filters)+std::to_string(f.picture_scale)+std::to_string(settings::picture_scale());}()+std::to_string(settings::owns_input())+std::to_string(settings::failed())+window_stamp()+
        // The Controls page: bindings, a capture waiting, the controller and its icons.
        std::to_string(input::live_bindings().revision())+capture_prompt()+srw64_pad_name()+std::to_string(int(pad_family()))+
        // The セーブ page: its choices, the import folder as last read and the last result.
        [&]{const auto c=save_store::settings();return std::to_string(c.autosave)+std::to_string(c.intermission)+std::to_string(c.turn);}()+
        save_candidates.dump()+save_message+save_force+report_message+info_message+
#ifdef __ANDROID__
        android_player_folder()+   // chosen from the Saves page while the window is open
        std::to_string(hd_import_confirm)+
#endif
        // The General page's bezel and filter rows and their picker.
        (settings_pages[settings_page]==std::string("general")?look_stamp():std::string())+
        // The Cheats page: its switches, the levels row and the pilots the menu lists.
        (settings_pages[settings_page]==std::string("cheats")?cheats_stamp():std::string())+
        // The About page: the update check as it goes.
        (settings_pages[settings_page]==std::string("about")?std::to_string(update::status("en").serial)+"t"+std::to_string(text_update::status().serial)+std::to_string(settings::debug_interface())+
            settings::debug_endpoint().address+std::to_string(settings::web_link())+std::to_string(web_link::listening()):std::string());
    if(settings_doc && stamp==settings_stamp){settings_doc->PullToFront();return;}
    // A rebuilt window keeps its focused control and scroll position, so a controller
    // does not lose its place; another page starts at its top.
    auto* focused=context->GetFocusElement();
    const std::string focus_id=!settings_focus.empty()?settings_focus:settings_doc && focused && focused->GetOwnerDocument()==settings_doc?focused->GetId():std::string();
    auto* old_body=settings_doc?settings_doc->GetElementById("set-body"):nullptr;
    const float scroll=old_body && settings_built==int(settings_page)?old_body->GetScrollTop():0;
    document_close(settings_doc);settings_stamp=stamp;settings_focus.clear();
    const std::string page=settings_pages[settings_page];
    std::string body="<div class='set-shade'><div class='set-panel'><h1>"+label("settings_title")+"</h1><div class='set-tabs nav'>";
    for(const std::string id:settings_pages)body+=button("settings-page:"+id,label("settings_page_"+id),id==page,false,"set-tab");
    body+="</div><div id='set-body' class='set-body'>";
    if(page=="general") {
        // Each language writes its own name, in its own letters: their faces come first, or a
        // language whose face is not the current one's (한국어) shows as boxes until it is chosen.
        // A language with regions shows once (繁體中文), at the region chosen last; its regions
        // get a row of their own under it while it is read (docs/design/zh-hant-hk.md).
        const auto& current=localization::catalog().locale;
        std::string locales;
        for(const auto& [locale,name]:localization::language_options()) {
            load_locale_fonts(locale);
            locales+=button("locale:"+locale,escape(name),localization::family(locale)==localization::family(current),settings::owns_input());
        }
        body+=settings_row("settings_language",locales);
        if(const auto regions=localization::regions(current);!regions.empty()) {
            std::string choices;
            for(const auto& locale:regions) {
                auto code=localization::region(locale);
                std::transform(code.begin(),code.end(),code.begin(),[](unsigned char c){return char(std::tolower(c));});
                choices+=button("locale:"+locale,label("region_"+code),locale==current,settings::owns_input());
            }
            body+=settings_row("settings_region",choices);
        }
        // The MOD manager, for a controller, which cannot reach the title's button.
        if(mod_entry_shown())body+=settings_row("mod_row",button("mod-open",label("mod_open")));
        body+=settings_row("library_row",button("library-open",label("library_open")));
        body+=settings_row("stage_info_row",button("stage-info-open",label("stage_info_open")));
        body+=settings_row("viewer_row",button("viewer-open",label("viewer_open")));
        {
            std::string speeds;
            for(unsigned speed=1;speed<=settings::game_speed_top();++speed)
                speeds+=button("speed:"+std::to_string(speed)+"x",label("settings_speed_"+std::to_string(speed)+"x"),settings::game_speed_level()==speed);
            body+=settings_row("settings_speed",speeds,{},"settings_speed_note");
        }
        // MOD music (music.hpp), beside the MOD manager it belongs to.
        if(mod_entry_shown()) {
            body+=settings_choice("settings_mod_music","mod-music",{"on","off"},settings::mod_music()?"on":"off");
            std::string volumes;
            for(unsigned v:{25u,50u,75u,100u})volumes+=button("mod-music-volume:"+std::to_string(v),std::to_string(v)+"%",settings::mod_music_volume()==v,!settings::mod_music());
            body+=settings_row("settings_mod_music_volume",volumes,{},"settings_mod_music_note");
            body+=settings_choice("settings_mod_voice","mod-voice",{"on","off"},settings::mod_voice()?"on":"off");
            std::string voice_volumes;
            for(unsigned v:{25u,50u,75u,100u})voice_volumes+=button("mod-voice-volume:"+std::to_string(v),std::to_string(v)+"%",settings::mod_voice_volume()==v,!settings::mod_voice());
            body+=settings_row("settings_mod_voice_volume",voice_volumes,{},"settings_mod_voice_note");
            // The lines keep up with the game speed (music.cpp voice_speed).
            std::string voice_speeds;
            for(const char* mode:{"follow","original","mute"})voice_speeds+=button(std::string("mod-voice-speed:")+mode,label(std::string("settings_mod_voice_speed_")+mode),settings::mod_voice_speed()==std::string(mode),!settings::mod_voice());
            body+=settings_row("settings_mod_voice_speed",voice_speeds,{},"settings_mod_voice_speed_note");
            // A quote stays until its line is spoken (voice_wait.hpp).
            std::string voice_waits;
            for(const char* mode:{"on","off"})voice_waits+=button(std::string("mod-voice-wait:")+mode,label(std::string("settings_mod_voice_wait_")+mode),(settings::mod_voice_wait()?"on":"off")==std::string(mode),!settings::mod_voice());
            body+=settings_row("settings_mod_voice_wait",voice_waits,{},"settings_mod_voice_wait_note");
        }

        body+=settings_choice("settings_images","images",{"original","hd"},presentation::image_mode.requested()?"hd":"original",!presentation::image_mode.enabled());
        body+=settings_choice("settings_map_unit_icons","map-unit-icons",{"original","hd"},settings::hd_map_unit_icons()?"hd":"original",!presentation::image_mode.enabled() || !presentation::image_mode.requested());
        body+=settings_choice("settings_aspect","aspect",{"wide","original"},settings::wide_picture()?"wide":"original");
        body+=look_rows();
#ifndef __ANDROID__
        // Android draws without MSAA either way. Taken at start: says so until a restart.
        // The GL renderer has none: shown off and disabled, the saved choice kept for RT64.
        if(const bool can=settings::renderer_features().msaa;!can)
            body+=settings_row("settings_msaa",button("msaa:on",label("settings_msaa_on"),false,true)+button("msaa:off",label("settings_msaa_off"),true,true),renderer_note());
        else body+=settings_row("settings_msaa",button("msaa:on",label("settings_msaa_on"),settings::msaa())+button("msaa:off",label("settings_msaa_off"),!settings::msaa()),
            settings::msaa()!=settings::msaa_at_start()?"<p class='set-note'>"+label("settings_msaa_restart")+"</p>":std::string());
#endif
        // The GL renderer's picture (the fallback on Windows, the consoles): automatic, or the
        // player's 1 to 3 times the original's lines, from the next launch.
        if(settings::renderer_features().picture_scale) {
            std::string scales;
            for(const unsigned n:{0u,1u,2u,3u})
                scales+=button("picture-scale:"+std::to_string(n),label("settings_picture_scale_"+std::to_string(n)),settings::picture_scale()==n);
            body+=settings_row("settings_picture_scale",scales,
                settings::picture_scale()!=settings::picture_scale_at_start()?"<p class='set-note'>"+label("settings_msaa_restart")+"</p>":std::string());
        }
        // A handheld or a phone plays full screen and has no window to size.
        if(!handheld()) {
            const auto window_state=window_menu_state();
            body+=settings_choice("settings_window","window",{"windowed","fullscreen"},window_state.fullscreen?"fullscreen":"windowed");
            std::string sizes;
            for(int n=1;n<=app_menu::kScales;++n)
                sizes+=button("window-size:"+std::to_string(n),std::to_string(n)+"×",n==window_state.scale,window_state.fullscreen || n>window_state.largest);
            body+=settings_row("settings_window_size",sizes);
#if !defined(__SWITCH__) && !defined(__vita__)
            // PC only (user 2026-12-14): the next launch's window, full screen or not. Not the
            // current state, which is still not remembered (roadmap §3).
            // No line under it (user 2026-12-14): the name says it.
            const bool launch=settings::fullscreen_on_launch();
            body+=settings_row("settings_launch_fullscreen",button("launch-fullscreen:off",label("settings_launch_fullscreen_off"),!launch)+
                button("launch-fullscreen:on",label("settings_launch_fullscreen_on"),launch),{},kNoNote);
#endif
        }
    } else if(page=="interface") {
        body+=settings_choice("settings_ui_size","ui-size",{"standard","large","largest"},settings::ui_size_name(settings::ui_size()));
        std::string font_sizes;
        const auto font=settings::dialogue_font_size();
        // Keep a non-preset size selected when a keyboard/controller shortcut chose it.
        for(unsigned size=10;size<=18;++size)if(size==10 || size==12 || size==13 || size==15 || size==18 || size==font)
            font_sizes+=button("dialogue-font:"+std::to_string(size),std::to_string(size),font==size);
        body+=settings_row("settings_dialogue_font_size",font_sizes,{},"settings_dialogue_font_size_note");
        body+=settings_choice("settings_battle_ui","battle-ui",{"native","hd","original"},settings::battle_ui_name(settings::battle_ui()));
        body+=settings_choice("settings_intermission_ui","intermission-ui",{"native","original"},settings::native_intermission_ui()?"native":"original");
        // Unified upgrades live on the native weapon pages: with the original screens it is per weapon.
        body+=settings_choice("settings_weapon_upgrade","weapon-upgrade",{"unified","single"},settings::unified_weapon_upgrades()?"unified":"single",!settings::native_intermission_ui());
        body+=settings_choice("settings_name_entry_ui","name-entry-ui",{"native","original"},settings::native_name_entry_ui()?"native":"original");
        body+=settings_choice("settings_title_ui","title-ui",{"native","original"},settings::native_title_ui()?"native":"original");
        // Without RT64's interpolation the picture stays at the original 30: shown so, disabled.
        if(const bool can=settings::renderer_features().interpolation;!can)
            body+=settings_choice("settings_refresh","refresh",{"original","60","display"},"original",true,renderer_note());
        else body+=settings_choice("settings_refresh","refresh",{"original","60","display"},settings::refresh_rate_name(settings::refresh_rate()));
        body+=settings_choice("settings_fps","fps",{"off","on"},settings::show_fps()?"on":"off");
        body+=settings_choice("settings_dialogue_hints","dialogue-hints",{"auto","always"},settings::dialogue_hints_always()?"always":"auto");
    } else if(page=="rules") {
        std::string presets;
        for(const auto& preset:rules::presets)presets+=button("preset:"+std::string(preset.key),label(std::string(preset.key)));
        body+="<div class='set-row nav'><div class='set-name'>"+label("settings_presets")+"</div><p>"+label("rules_note")+"</p><div class='set-actions'>"+presets+"</div></div>";
        for(auto group:{rules::Kind::correction,rules::Kind::difficulty}){
            body+="<h2>"+label(group==rules::Kind::correction?"rules_group_corrections":"rules_group_difficulty")+"</h2>";
            for(const auto& entry:rules::catalog)if(entry.kind==group)
                body+=button("rule:"+std::string(entry.id),"<span class='set-name'>"+label(rules::ui_key(entry.id))+"</span><span class='switch'><span></span></span>",rules::active_fixes()&entry.fix,false,"set-toggle nav");
        }
    } else if(page=="cheats") {
        body+=cheats_page();
    } else if(page=="saves") {
        body+=saves_page();
    } else if(page=="controls") {
        body+=controls_page();
    } else if(page=="feedback") {
        body+=feedback_page();
    } else {
        auto version=localization::catalog().ui("settings_about_version");
        if(const auto at=version.find("{version}");at!=std::string::npos)version.replace(at,9,SRW64_VERSION);
        // The HarmonyOS Sans licence asks for a visible notice wherever it is used.
        body+="<div class='set-about'><h2 class='app'>Marchwind64</h2><div>"+label("settings_about_tagline")+"</div><div>"+escape(version)+"</div></div>"+about_rows()+
            "<div class='set-about'><h2>"+label("font_credit")+"</h2><div>"+label("settings_about_font")+"</div>"
            // PromptFont asks for an attribution in the credits.
            "<h2>"+label("settings_about_prompts_title")+"</h2><div>"+label("settings_about_prompts")+"</div>"
            // The Korean translation is CC BY 4.0, which asks for the credit and the licence.
            "<h2>"+label("settings_about_korean_title")+"</h2><div>"+label("settings_about_korean")+"</div>"
            // librashader is MPL 2.0; its licence ships beside the app (package_macos.py).
            "<h2>librashader</h2><div>"+label("settings_about_librashader")+"</div></div>";
    }
    body+="</div>";
    if(settings::failed())body+="<div class='set-error'>"+label("settings_error")+"</div>";
    // A controller has no window to close (Big Picture, the Deck, the couch): on every page, as
    // the button in Zelda64Recomp's menu bar is. A row of its own for the keys (settings_move).
    std::string quit;
#if !defined(__ANDROID__) && !defined(__vita__)
    quit=button("quit-ask",label("quit_open"),false,false,"nav foot-quit");
#endif
    body+="<div class='set-foot'><div class='set-hint'>"+label("settings_hint")+"</div>"+quit+button("settings-close",label("settings_close"))+"</div></div>"+capture_prompt()+"</div>";
    settings_doc=document(body,true,true);settings_doc->SetClass("modal",false);settings_doc->PullToFront();settings_doc->Focus();
    settings_doc->UpdateDocument();
    if(scroll>0)if(auto* page_body=settings_doc->GetElementById("set-body"))page_body->SetScrollTop(scroll);
    settings_built=int(settings_page);
    // Keys and the controller always have a focused control; the mouse needs none.
    auto* focus=focus_id.empty() || focus_id=="first"?nullptr:settings_doc->GetElementById(focus_id);
    if(focus){focus->Focus();focus->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));}
    else if(focus_id=="first" || !pointer_mode)settings_focus_first();
    // The Saves page's result sits under the list of imports, past the bottom of a full page:
    // a new one is brought into view, or the player cannot tell the button did anything.
    if(save_message!=save_message_seen) {
        save_message_seen=save_message;
        if(auto* note=settings_doc->GetElementById("save-message"))note->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
    }
}
// Turns the settings window to a page and remembers it for the next time it opens.
void settings_show(unsigned page,const std::string& focus) {
    if(page==settings_page)return;
    settings_page=page;settings_focus=focus;settings::set_settings_page(settings_pages[page]);
}
// The settings window on its About page (the application menu, the title's update hint).
void open_about(const std::string& focus) {
    const unsigned about=unsigned(std::size(settings_pages)-1);
    if(settings_open && !library_open && !mod_open && !viewer_open && !update_ask_open && !resume_ask_open && !quick_load_ask_open && !title_return_ask_open && !quit_ask_open) {
        if(settings_page!=about)settings_show(about,focus);
        else settings_focus=focus;
        return;
    }
    settings::set_settings_page(settings_pages[about]);
    update_ask_open=false;resume_ask_open=false;quick_load_ask_open=false;title_return_ask_open=false;quit_ask_open=false;library_open=false;mod_open=false;viewer_open=false;
    settings_open=true;settings_built=-1;settings_focus=focus;settings_release.hold();input.clear();
}
// L1/R1, Q/E and the page keys: the next or previous page, wrapping round. The focus
// stays on the tab bar if it was there, else moves to the new page's first setting.
void library_turn(int step) {
    auto* focus=context->GetFocusElement();
    library_tab_focus=focus && focus->IsClassSet("set-tab");
    library_tab=(library_tab+3+step)%3;
}
void settings_turn(int step) {
    if(viewer_open) {   // L/R: the unit box's work, the scene box's category
        if(viewer_kind()=="unit")viewer_turn_page(step);
        else if(viewer_kind()=="scene")viewer_set_cat(viewer_cat+4+unsigned(step));
        return;
    }
    if(library_open){library_turn(step);return;}
    if(stage_open){stage_turn(step);return;}
    if(mod_open) {   // the MOD manager turns its own pages
        const unsigned count=std::size(mod_pages);
        mod_page=(mod_page+count+step)%count;
        auto* focus=context->GetFocusElement();
        settings_focus=focus && focus->IsClassSet("set-tab")?"mod-page:"+std::string(mod_pages[mod_page]):"first";
        return;
    }
    const unsigned count=std::size(settings_pages),page=(settings_page+count+step)%count;
    auto* focus=context->GetFocusElement();
    settings_show(page,focus && focus->IsClassSet("set-tab")?"settings-page:"+std::string(settings_pages[page]):"first");
}
// Keys and the controller on the settings window: up and down move between rows (the
// tab bar, then each setting), left and right between a row's choices, and on the tab
// bar left and right turn the page. A page with nothing to choose scrolls instead.
void settings_move(int dy,int dx) {
    if(viewer_open){viewer_move(dy,dx);return;}
    if(library_open){library_move(dy,dx);return;}
    if(stage_open){stage_move(dy,dx);return;}
    if(!settings_doc)return;
    const auto rows=settings_rows();
    auto* focus=context->GetFocusElement();
    int at=-1;
    for(int i=0;i<int(rows.size()) && at<0;++i)for(auto* e=focus;e;e=e->GetParentNode())if(e==rows[i]){at=i;break;}
    if(at<0){settings_focus_first();return;}
    if(dx) {
        // Row 0 is the tab bar, but a question's only row holds its answers.
        if(at==0 && !quit_ask_open && !title_return_ask_open && !quick_load_ask_open && !update_ask_open && !resume_ask_open){settings_turn(dx);return;}
        Rml::ElementList buttons;rows[at]->QuerySelectorAll(buttons,"button");
        std::erase_if(buttons,[](Rml::Element* b){return b->HasAttribute("disabled");});
        const auto current=std::find(buttons.begin(),buttons.end(),focus);
        if(current==buttons.end())return;
        const auto next=current-buttons.begin()+dx;
        if(next>=0 && next<int(buttons.size())){buttons[next]->Focus();buttons[next]->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));}
        return;
    }
    auto* page_body=settings_doc->GetElementById("set-body");
    // The foot's Quit is the last row, and up from the tab bar goes straight to it: a long page
    // does not stand in the way.
    auto* quit=settings_doc->GetElementById("quit-ask");
    if(at==0 && rows.size()==(quit?2u:1u)) {
        if(quit && dy<0 && (!page_body || page_body->GetScrollTop()<=0)){settings_focus_row(quit,dy);return;}
        if(page_body)page_body->SetScrollTop(page_body->GetScrollTop()+dy*48*context->GetDensityIndependentPixelRatio());
        return;
    }
    if(at==0 && dy<0 && quit){settings_focus_row(quit,dy);return;}
    const int next=std::clamp(at+dy,0,int(rows.size())-1);
    if(next==at)return;
    if(next==0 && page_body)page_body->SetScrollTop(0);
    settings_focus_row(rows[next],dy);
}
// The Link Battler page (link_page.hpp), layout B of the 2026-10-18 design: the three
// works as a list on the left (portrait, title, units, check box), the chosen one in a large
// panel on the right (its units as large as the panel allows, its pilots and crew). Built
// once per request, language and window; moving the cursor or ticking a work only changes
// classes and the status lines, so nothing moves or reloads (a player, 2026-10-18).
void link_state() {
    if(!link_doc)return;
    const auto& r=link_request;
    unsigned count=0;
    for(unsigned i=0;i<3;++i) {
        const bool fixed=r.joined[i] || r.scheduled[i],on=!r.joined[i] && (ticked[i] || r.scheduled[i]);
        count+=on;
        if(auto* row=link_doc->GetElementById("link:"+std::to_string(i))) {
            row->SetClass("cur",i==link_focus);row->SetClass("on",on);row->SetClass("joined",r.joined[i]);
            if(link_waiting)row->SetAttribute("disabled","");else row->RemoveAttribute("disabled");
            row->SetClass("fixed",fixed);
        }
        if(auto* box=link_doc->GetElementById("link-box:"+std::to_string(i)))
            box->SetInnerRML(r.joined[i]?label("link_joined"):r.scheduled[i]?label("link_scheduled"):on?"<span class='lk-tick'></span>":"");
        if(auto* panel=link_doc->GetElementById("link-detail:"+std::to_string(i)))panel->SetClass("shown",i==link_focus);
    }
    if(auto* b=link_doc->GetElementById("link-next")) {
        if(link_waiting)b->SetAttribute("disabled","");else b->RemoveAttribute("disabled");
        if(auto* n=link_doc->GetElementById("link-count"))n->SetInnerRML(count?" ("+std::to_string(count)+")":"");
    }
    if(auto* b=link_doc->GetElementById("link-back")){if(link_waiting)b->SetAttribute("disabled","");else b->RemoveAttribute("disabled");}
}
void link_sync() {
    const auto next=link_page::request();
    if(!next.visible){link_request=next;document_close(link_doc);link_stamp.clear();return;}
    if(next.serial!=link_request.serial){
        ticked=next.scheduled;link_focus=0;link_waiting=false;
        for(unsigned i=0;i<3;++i)if(!next.joined[i] && !next.scheduled[i]){link_focus=i;break;}
    }
    link_request=next;
    const std::string stamp=std::to_string(next.serial)+localization::catalog().locale+std::to_string(hd_portraits())+frame_stamp()+
        std::to_string(ui_density)+std::to_string(pad_mode);
    if(link_doc && link_stamp==stamp){link_state();return;}
    document_close(link_doc);link_stamp=stamp;
    const char* keys[]={"f91","goshogun","zambot"};
    const char* kana[]={"GUNDAM F91","GOSHOGUN","ZAMBOT 3"};
    const char* stripe[]={"#3fd0ff","#ff8a5b","#ff6fa8"};
    const auto faces=[&](unsigned i){return hd_portraits()?next.portraits_hd[i]:next.portraits[i];};
    // The hints are one line each in Japanese (no spaces to break at, rmlui-cjk-wrap), so they shrink to fit.
    std::string body="<div class='lk-page'><div class='lk-head'><h1>"+label("link_title")+"</h1><p class='fit lk-hint'>"+label("link_hint")+"</p></div><div class='lk-body'><div class='lk-list'>";
    for(unsigned i=0;i<3;++i) {
        const auto f=faces(i);
        std::string row=(f.empty()?std::string():"<img src='"+image(f.front(),dp_pixels(64))+"'/>")+
            "<div class='lk-text'><div class='lk-name fit'>"+label(std::string("link_series_")+keys[i])+"</div><div class='lk-sub fit'>"+
            label(std::string("link_lead_")+keys[i])+" · "+label(std::string("link_units_")+keys[i])+"</div></div><div id='link-box:"+std::to_string(i)+"' class='lk-box'></div>";
        body+=button("link:"+std::to_string(i),row,false,false,"lk-item");
    }
    body+="<div class='lk-fill'></div><p class='fit lk-keys'>"+label("link_keyboard_hint")+"</p></div><div class='lk-panels'>";
    for(unsigned i=0;i<3;++i) {
        std::string panel="<div id='link-detail:"+std::to_string(i)+"' class='lk-detail'><div class='lk-stripe' style='background-color:"+stripe[i]+";'></div>"
            "<div class='lk-kana' style='color:"+stripe[i]+";'>"+kana[i]+"</div><div class='lk-title fit'>"+label(std::string("link_series_")+keys[i])+"</div><div class='lk-units'>";
        for(const auto& path:hd_portraits()?next.units_hd[i]:next.units[i])
            panel+="<img src='"+image(path,dp_pixels(400))+"' style='width:0; height:0;'/>";
        panel+="</div><div class='lk-foot-row'><div class='lk-faces'>";
        for(const auto& path:faces(i))panel+="<img src='"+image(path,dp_pixels(96))+"'/>";
        panel+="</div><div class='lk-info'><div><span>"+label("link_lead_label")+"</span>"+label(std::string("link_lead_")+keys[i])+"</div><div><span>"+label("link_units_label")+"</span>"+
            label(std::string("link_units_")+keys[i])+"</div><div><span>"+label("link_crew_label")+"</span>"+label(std::string("link_crew_")+keys[i])+"</div></div></div></div>";
        body+=panel;
    }
    body+="</div></div><div class='lk-foot'>"+button("link-back",label("link_back"))+
        button("link-next",label("link_confirm")+"<span id='link-count'></span>",true,false,"lk-go")+"</div></div>";
    link_doc=document(body,true);
    link_state();
    // The units: as large as the shown panel's free height allows; each panel has the same
    // layout, so the same size serves the others (one unit up to 400, two side by side).
    link_doc->UpdateDocument();
    float room=0,width=0;
    if(auto* area=link_doc->GetElementById("link-detail:"+std::to_string(link_focus))) {
        Rml::ElementList units;area->QuerySelectorAll(units,".lk-units");
        if(!units.empty()){room=units.front()->GetBox().GetSize().y/ui_density;width=units.front()->GetBox().GetSize().x/ui_density;}
    }
    for(unsigned i=0;i<3;++i)if(auto* panel=link_doc->GetElementById("link-detail:"+std::to_string(i))) {
        Rml::ElementList pictures;panel->QuerySelectorAll(pictures,".lk-units img");
        const float n=float(std::max<size_t>(1,pictures.size()));
        // A clear band above the pilots and below the title (the units never touch them).
        const float size=std::min({room-4,(width-16*n)/n,400.f});
        for(auto* img:pictures){const auto px=std::to_string(size>=40?size:0.f)+"dp";img->SetProperty("width",px);img->SetProperty("height",px);}
    }
    // The rows' names shrink to what their status tags leave (those come after the first fit).
    link_doc->UpdateDocument();
    fit_lines(link_doc);
}
std::string battle_number(int value,bool sign=false){return (sign && value>=0?"+":"")+std::to_string(value);}
// Abilities the unit really has. A skill without its equipment or level is left
// out; dummies only count while some remain.
bool battle_has(const json& e) {
    const auto reason=e.value("reason",std::string{});
    return reason!="no_equipment" && reason!="no_skill";
}
std::string battle_effects(const json& c) {
    const auto pilots=c.value("pilot_effects",json::array()),defenses=c.value("defensive_effects",json::array());
    std::string out="<div class='battle-effects'>";
    for(const auto& e:pilots) {
        const auto id=e.at("id").get<std::string>();const bool active=e.at("active");
        out+="<div class='battle-effect'><strong class='"+std::string(active?"":"off")+"'>"+label("battle_skill_"+id)+" L"+battle_number(e.at("level"))+"</strong> · ";
        if(active) {
            out+=label("battle_effect_hit")+" "+battle_number(e.at("hit"),true)+" · "+label("battle_effect_evade")+" "+battle_number(e.at("evade"),true);
            if(id=="potential" && c.at("side").get<int>()==0)out+=" · "+label("battle_effect_crit")+" "+battle_number(e.at("critical"),true);
            if(e.value("critical_suppressed",false))out+=" · "+label("battle_effect_heat");
        } else {
            out+=label("battle_effect_inactive");
            if(id=="potential" && !e.value("full_hp",false))out+=" · HP &lt; "+battle_number(e.at("threshold"))+"%";
        }
        out+="</div>";
    }
    for(const auto& e:defenses) {
        const auto id=e.at("id").get<std::string>();
        // Parry, shield and clone abilities are on the summary line above the list.
        if(!battle_has(e) || e.contains("chance") || (id=="dummy" && e.at("remaining").get<int>()<=0))continue;
        out+="<div class='battle-effect'><strong class='"+std::string(e.value("chance",1)>0?"":"off")+"'>"+label("battle_skill_"+id);
        if(e.contains("level"))out+=" L"+battle_number(e.at("level"));
        if(id=="dummy")out+=" ×"+battle_number(e.at("remaining"));
        out+="</strong>";
        if(e.contains("chance"))out+=" · "+battle_number(e.at("chance"))+"%";
        if(e.contains("strength"))out+=" · "+battle_number(e.at("strength"));
        if(e.contains("damage"))out+=" · "+battle_number(e.at("damage"));
        if(e.contains("reason") && e.at("reason")!="ready") {
            const auto reason=e.at("reason").get<std::string>();
            out+=" · "+label((reason=="non_beam" || reason=="en_low" || reason=="broken" || reason=="absorbed" || reason=="reduced"?"battle_barrier_":"battle_effect_")+reason);
        }
        out+="</div>";
    }
    return out+"</div>";
}
// Top banner: unit, turn-order tag, weapon and mirrored HP/EN bars.
std::string battle_banner(const json& c,bool left,bool first,const std::string& response) {
    const std::string side=left?"left":"right";const bool armed=c.at("weapon").get<int>()>=0;
    std::string body="<div id='battle-card-"+side+"' class='bp-side bp-banner "+side+"'><div class='bp-title'><span class='bp-name fit'>"+escape(c.at("unit_name").get<std::string>())+"</span>";
    body+="<span class='bp-tag"+std::string(first?" first":"")+"'>"+(first?label("battle_first"):label("battle_second")+" · "+response)+"</span></div>";
    body+="<div class='bp-weapon fit'>"+(armed?escape(c.at("weapon_name").get<std::string>()):label("battle_none"))+"</div>";
    for(const auto* kind:{"hp","en"}) {
        const int value=c.at(kind),maximum=c.at(std::string("max_")+kind);
        body+="<div class='battle-resource'><span class='resource-key'>"+std::string(kind==std::string("hp")?"HP":"EN")+"</span><div class='battle-track'><div style='width:"+std::to_string(maximum?std::clamp(value*100/maximum,0,100):0)+"%;'></div></div><span class='resource-value'>"+battle_number(value)+" / "+battle_number(maximum)+"</span></div>";
    }
    body+="<div class='weapon-cost'>";
    if(armed)body+=label("battle_cost")+" "+battle_number(c.at("en_cost"))+" · "+label("battle_ammo")+" "+(c.at("ammo").get<int>()<0?"—":battle_number(c.at("ammo")))+" · "+label("battle_hit_mod")+" "+battle_number(c.at("hit_modifier"),true)+" · "+label("battle_crit_mod")+" "+battle_number(c.at("critical_modifier"),true);
    else body+="—";
    return body+"</div></div>";
}
// Middle row: the unit art, cropped to its drawn pixels and sized to the column
// and to the space left between the banner and pilot rows (at most 6x).
std::string battle_unit(const json& c,bool left) {
    std::string body="<div class='bp-side battle-unit'>";
    if(const auto unit=c.value("unit_art",json::object());unit.contains("path")) {
        // The whole HD pose (8x, docs/design/unit-pose-hd.md) in HD mode, else the ROM pose.
        const auto path=portrait_path(unit);
        // Read off the UI thread (image_async); the picture joins the page when it is there.
        const auto* bounds=art_bounds_async(path);
        const auto picture=bounds?image_async(path):std::string();
        if(picture.empty())return body+"</div>";
        const auto [x,y,w,h,file_w]=*bounds;
        const float logical_w=page_area().w/ui_density,logical_h=page_area().h/ui_density;
        const float limit_w=logical_w*.31f-8,limit_h=std::clamp(logical_h-436,120.f,360.f);
        // At most 6x the ROM pixels, whichever file is drawn. The file loads unresampled: `rect` is in its pixels.
        const float rom_px=float(unit.value("width",96.f))/std::max(1.f,float(file_w));
        // Sized by the unit's size class (SS..LL from its record, 2026-09-26): an LL fills the
        // space, smaller classes take a fixed share of it, so a fighter reads smaller than a battleship.
        static constexpr float share[]={.30f,.52f,.70f,.84f,1.15f};  // LL breaks out of its box a little
        const float part=share[std::clamp(c.value("size",4),0,4)];
        const float scale=std::min({limit_w*part/w,limit_h*part/h,6.f*rom_px});
        // A first guess at the room; battle_fit_units sizes it again to the laid-out middle row.
        body+="<img class='"+std::string(left?"face-right":"face-left")+"' src='"+escape(picture)+"' rect='"+std::to_string(x)+" "+std::to_string(y)+" "+std::to_string(w)+" "+std::to_string(h)+"' style='width:"+std::to_string(w*scale)+"dp;height:"+std::to_string(h*scale)+"dp;'"+
            " data-w='"+std::to_string(w)+"' data-h='"+std::to_string(h)+"' data-part='"+std::to_string(part)+"' data-max='"+std::to_string(6.f*rom_px)+"'/>";
    }
    return body+"</div>";
}
// An inline size in dp, set only when it changes: RmlUi lays the whole page out again after
// any SetProperty, the same value too, and the pre-battle page sized its unit pictures again
// on every redraw: a second layout per key press, 3.7 ms of the 6.2 a step cost on an
// i7-8700K, 1.8 ms with this and the shrink-to-fit widths kept (2026-10-22).
void set_dp(Rml::Element* e,const char* name,float dp) {
    if(const auto* p=e->GetLocalProperty(name);p && p->unit==Rml::Unit::DP && std::abs(p->Get<float>()-dp)<.001f)return;
    e->SetProperty(name,std::to_string(dp)+"dp");
}
// The unit pictures, sized again once the page is laid out: as large as the middle row
// between the banners and the pilot panels allows (at most 360 dp, 6x the ROM pixels),
// by the same size-class share as battle_unit's first guess.
void battle_fit_units(Rml::ElementDocument* doc) {
    auto* mid=doc?doc->GetElementById("battle-mid"):nullptr;
    if(!mid)return;
    const float room=std::clamp(mid->GetBox().GetSize().y/ui_density-8,80.f,360.f),limit_w=page_area().w/ui_density*.31f-8;
    Rml::ElementList pictures;mid->QuerySelectorAll(pictures,".battle-unit img");
    for(auto* img:pictures) {
        const float w=img->GetAttribute<float>("data-w",0),h=img->GetAttribute<float>("data-h",0),part=img->GetAttribute<float>("data-part",1);
        if(w<=0 || h<=0)continue;
        const float scale=std::min({limit_w*part/w,room*part/h,img->GetAttribute<float>("data-max",6)});
        set_dp(img,"width",w*scale);set_dp(img,"height",h*scale);
    }
}
// What the two pilot panels keep room for, the same on both sides so they line up: the
// rows of spirit tags, the special defenses line (parry, shield, clone: kept when either
// unit has one, whatever the weapon, so changing weapons does not move the page) and the
// ability lines. Sized for this encounter, not for the most any pilot could need (user,
// 2026-09-28: the empty room crowded the unit pictures on a Steam Deck).
struct PilotRoom {int spirit_rows=1;bool defenses=false;int effect_lines=0;};
struct PilotDefenses {std::string line,conditions;};
PilotDefenses battle_defenses(const json& c) {
    const auto& d=c.at("defense");
    bool parry=false,shield=false,clone=false;std::string clone_name;
    for(const auto& e:c.value("defensive_effects",json::array())) {
        if(!e.contains("chance") || !battle_has(e))continue;
        const auto id=e.at("id").get<std::string>();
        (id=="parry"?parry:id=="shield"?shield:clone)=true;
        if(id!="parry" && id!="shield")clone_name=label("battle_skill_"+id); // the unit's own variant
    }
    PilotDefenses out;
    const auto add=[](std::string& line,const std::string& text){line+=(line.empty()?"":" · ")+text;};
    if(parry)add(out.line,label("battle_parry")+" "+battle_number(d.at("parry"))+"%");
    if(shield)add(out.line,label("battle_shield")+" "+battle_number(d.at("shield"))+"%");
    if(clone)add(out.line,clone_name+" "+battle_number(d.at("clone"))+"%");
    if(parry && d.at("parry_reason")=="uncuttable")add(out.conditions,label("battle_uncuttable"));
    if((parry && d.at("parry_reason")=="sure_hit") || (clone && d.at("clone_reason")=="sure_hit"))add(out.conditions,label("battle_sure_hit"));
    if(clone && d.at("clone_reason")=="morale_low")add(out.conditions,label("battle_clone_morale"));
    if(shield && d.at("shield_reason")=="barrier_first")add(out.conditions,label("battle_barrier_first"));
    return out;
}
float text_units(const std::string& text);
// The buff bar: every spirit flag in effect on this unit's lead pilot (docs/gameplay/battle-formulas.md §6),
// buffs first, then the debuffs the other side cast on it. Each entry gains "debuff".
// Buffs: 加速 move +3, 手加減 leaves 10 HP, 集中 hit ±30, ひらめき hit 0, 必中 hit 100, 鉄壁
// armor ×2, みがわり (on the ally being covered) the caster fights in its place, 熱血 damage ×2,
// 幸運 funds ×2, 努力 experience ×2, 魂 damage ×3, 隠れ身 cannot be targeted.
// Debuffs: 挑発 targets only the caster, かく乱 own hit ÷2. Instant ones (気合, 根性, …) leave no flag.
json battle_buffs(const json& c) {
    json out=json::array();
    for(const bool debuff:{false,true})
        for(const unsigned id:debuff?std::initializer_list<unsigned>{21,23}:std::initializer_list<unsigned>{2,3,4,5,7,9,10,11,14,16,17,18})
            for(const auto& spirit:c.value("active_spirits",json::array()))
                if(spirit.at("id")==id){auto tag=spirit;tag["debuff"]=debuff;out.push_back(tag);}
    return out;
}
// Rows the buff tags take in a pilot panel's info column (12 dp text with 12 dp of
// padding and border each, 3 dp apart), a little pessimistic so a second row is never
// hidden: the column is the panel (31% of the page) less its padding, the face and a gap.
// The box gets 3 dp more than the rows: borders round to whole pixels (1.5 px → 2 at
// 1080p), so a tag can come out a pixel taller and two exact rows would scroll.
int battle_spirit_rows(const json& c,bool narrow) {
    const float page=std::min(page_area().w/ui_density,1500.f)-36,width=(page*.31f-22-(narrow?68:100)-8)*.95f;
    int rows=1;float x=0;
    for(const auto& spirit:battle_buffs(c)) {
        const float w=text_units(spirit.at("name").get<std::string>())*12+12;
        if(x>0 && x+3+w>width){++rows;x=w;}else x+=(x>0?3:0)+w;
    }
    return rows;
}
int battle_effect_lines(const json& c) {
    const auto html=battle_effects(c);int lines=0;
    for(size_t at=html.find("<div class='battle-effect'>");at!=std::string::npos;at=html.find("<div class='battle-effect'>",at+1))++lines;
    return lines;
}
PilotRoom battle_pilot_room(const json& a,const json& b,bool narrow) {
    return {std::max(battle_spirit_rows(a,narrow),battle_spirit_rows(b,narrow)),
            !battle_defenses(a).line.empty() || !battle_defenses(b).line.empty(),
            std::max(battle_effect_lines(a),battle_effect_lines(b))};
}
// Bottom panel: pilot identity, spirit state, special defenses and abilities.
std::string battle_pilot(const json& c,bool left,const PilotRoom& room) {
    const std::string side=left?"left":"right";
    std::string body="<div id='battle-pilot-"+side+"' class='bp-side bp-pilot "+side+"'><div class='bp-pilot-head'>";
    if(const auto face=c.value("portrait",json::object());face.contains("path"))body+="<img src='"+escape(image_async(portrait_path(face),dp_pixels(96)))+"'/>";
    body+="<div class='bp-pilot-info'><div class='bp-pilot-name'><span>"+escape(c.at("pilot_name").get<std::string>())+"</span><span class='level'>Lv "+battle_number(c.at("level"))+"</span></div>";
    body+="<div class='bp-stats'><div class='bp-stat'><span>"+label("battle_morale")+"</span><b>"+battle_number(c.at("morale"))+"</b></div>";
    body+="<div class='bp-stat'><span>SP</span><b class='"+std::string(c.at("sp").get<int>()<c.at("max_sp").get<int>()?"spent":"")+"'>"+battle_number(c.at("sp"))+" / "+battle_number(c.at("max_sp"))+"</b></div></div>"
        "<div class='battle-spirits' style='height:"+std::to_string(room.spirit_rows*23+1)+"dp;'>";
    // What can still be cast is in the spirit menu; buffs gold, debuffs red. The bar keeps its
    // row when empty.
    for(const auto& spirit:battle_buffs(c))
        body+="<span"+std::string(spirit.at("debuff").get<bool>()?" class='debuff'":"")+">"+escape(spirit.at("name").get<std::string>())+"</span>";
    const auto defenses=battle_defenses(c);
    // Without a defenses line on either side only its rule stays, as the divider.
    body+="</div></div></div><div class='battle-defenses'"+std::string(room.defenses?"":" style='height:0;padding-top:0;'")+">"+defenses.line+"</div>"
        "<div class='battle-defense-note battle-defense-conditions fit'>"+defenses.conditions+"</div>";
    auto effects=battle_effects(c);
    // A line is 12 dp at 1.3 with 2 dp above and below: 20 each and 2 over, or the list scrolls.
    effects.replace(0,std::string("<div class='battle-effects'>").size(),"<div class='battle-effects' style='height:"+std::to_string(room.effect_lines?room.effect_lines*20+2:0)+"dp;'>");
    return body+effects+"</div>";
}
// Centre column: both conditional damages face each other; "—" keeps the
// rows in place when a side does not attack.
std::string battle_clash(const json& enemy,const json& player,bool player_first,const std::string& response,bool responding) {
    const auto armed=[](const json& c){return c.at("weapon").get<int>()>=0;};
    const auto value=[&](const json& c,const char* key,const char* suffix=""){return armed(c)?battle_number(c.at(key))+suffix:std::string("—");};
    const auto reduced=[&](const json& c) {
        if(!armed(c) || c.at("barrier").at("kind")=="none")return false;
        const auto status=c.at("barrier").at("status").get<std::string>();return status=="absorbed" || status=="reduced";
    };
    const auto barrier=[&](const json& c) {
        if(!armed(c) || c.at("barrier").at("kind")=="none")return std::string("—");
        // Numbers only when the barrier changes this attack's damage.
        return label("battle_barrier_"+c.at("barrier").at("status").get<std::string>())+(reduced(c)?" · "+battle_number(c.at("damage_raw"))+" → "+battle_number(c.at("damage")):std::string{});
    };
    const auto critical=[&](const json& c){return armed(c) && c.at("critical").get<int>()>0?battle_number(c.at("critical_damage")):std::string("—");};
    // Four and five digits step the figure down so it stays inside its half of the panel
    // (on the Deck the panel also gives up some side padding); `fit` catches any width left over.
    const auto damage=[&](const json& c){const auto text=value(c,"damage");return "<div class='bp-damage fit"+std::string(text.size()>=6?" d6":text.size()==5?" d5":text.size()==4?" d4":"")+"'>"+text+"</div>";};
    std::string body="<div class='bp-center'><div class='bp-clash'><div class='bp-clash-side left'>"+damage(enemy)+"<div class='bp-caption'>"+label("battle_damage_if_hit")+"</div></div>";
    body+="<div class='bp-arrow'><div>"+std::string(player_first?"◀━━":"━━▶")+"</div>"+label(player_first?"battle_first_player":"battle_first_enemy")+"</div>";
    body+="<div class='bp-clash-side right'>"+damage(player)+"<div class='bp-caption'>"+label("battle_damage_if_hit")+"</div></div></div>";
    for(const auto* row:{"hit","critical"})
        body+="<div class='bp-versus'><span class='left'>"+value(enemy,row,"%")+"</span><b>"+label(std::string("battle_")+row)+"</b><span>"+value(player,row,"%")+"</span></div>";
    body+="<div class='bp-detail'><div><span class='left'>"+critical(enemy)+"</span><b>"+label("battle_critical_damage")+"</b><span>"+critical(player)+"</span></div>";
    const auto shielded=[&](const json& c){return armed(c) && c.value("target_shield",0)>0?battle_number(c.at("damage_if_shield")):std::string("—");};
    body+="<div><span class='left'>"+shielded(enemy)+"</span><b>"+label("battle_shield_damage")+"</b><span>"+shielded(player)+"</span></div>";
    body+="<div><span class='left"+std::string(reduced(enemy)?" good":"")+"'>"+barrier(enemy)+"</span><b>"+label("battle_barrier")+"</b><span class='"+std::string(reduced(player)?"good":"")+"'>"+barrier(player)+"</span></div></div>";
    if(responding)body+="<div class='battle-response'><span>"+label("battle_response")+" · <b>"+response+"</b></span></div>";
    return body+"</div>";
}
// The original's four panels in its own 320x240 coordinates (screen layouts 0x69 /
// 0x8D, swap window 0x86), scaled to the 4:3 game picture inside the window.
// The 資金 figure: a button that opens an edit box in place (funds_editing names the page).
std::string funds_field(const std::string& page,unsigned value,const std::string& width,const std::string& font,const std::string& height) {
    const std::string id=page+"-funds";
    if(funds_editing==page)
        return "<input type='text' id='"+id+"-input' class='im-funds-input' maxlength='8' value='"+std::to_string(value)+"' style='width:"+width+"; font-size:"+font+"; height:"+height+"; line-height:"+height+";'/>";
    return "<button id='"+id+"' class='im-funds' style='width:"+width+"; font-size:"+font+"; height:"+height+"; line-height:"+height+";'>"+std::to_string(value)+"</button>";
}
void focus_funds(Rml::ElementDocument* doc,const std::string& page) {
    if(funds_editing!=page || !doc)return;
    // The old figure is selected, so typing replaces it.
    if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(page+"-funds-input"))){context->Update();field->Focus();field->SetSelectionRange(0,int(field->GetValue().size()));}
}
// About how many ems a line takes, before layout. The accented Latin, Greek and Cyrillic
// letters (U+00C0-U+052F: lead bytes C3-D4) are as narrow as ASCII's, Cyrillic capitals a
// little wider; everything else (kanji, kana, Hangul, symbols, and × at C3 97) counts as a full em.
float text_units(const std::string& text) {
    float units=0;
    for(size_t n=0;n<text.size();++n) {
        const unsigned char c=text[n],next=n+1<text.size()?text[n+1]:0;
        if((c&0xC0)==0x80)continue;
        if(c==0xD0 && next<0xB0)units+=0.7f;   // U+0400-U+042F
        else units+=c<0x80 || (c>=0xC3 && c<=0xD4 && !(c==0xC3 && next==0x97))?0.58f:1.f;
    }
    return units;
}
void intermission_sync() {
    SyncCost cost{"intermission"};
    const auto [shared,revision]=intermission_page::shared_state();const json& next=*shared;
    if(revision!=intermission_seen){intermission_request=next;intermission_seen=revision;}
    if(!next.value("visible",false)){document_close(intermission_doc);intermission_stamp.clear();return;}
    const auto stamp=std::to_string(revision)+"/"+localization::catalog().locale+frame_stamp()+funds_editing;
    if(intermission_doc && intermission_stamp==stamp)return;
    intermission_stamp=stamp;
    cost.mark(cost.state);
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;   // the border, one original pixel
    const auto panel=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(10.5f,width/std::max(1.f,text_units(text)));};
    const auto& items=next.at("items");const bool restricted=next.value("restricted",false),submenu=next.value("submenu",false);
    const unsigned cursor=next.value("cursor",0u);
    // The original's panels with the row it gets (intermission_row.hpp): the menu a row
    // taller, (33,41)-(103,199) or (33,41)-(103,87), and the nine-item menu's chapter panel
    // 16 lower; the items include 返回标题画面 before 次のマップへ.
    const float menu_bottom=restricted?87.f:199.f,chapter_y=restricted?193.f:209.f;
    const float row=(menu_bottom-41)/items.size();
    std::string menu;
    // Each item at its own size: one long name does not make the others small (user, 2026-12-29).
    for(unsigned n=0;n<items.size();++n)
        menu+="<button id='intermission:"+std::to_string(n)+"' class='fit"+(n==cursor?" on":"")+"' data-fit-min='0.5'"+(submenu?" disabled":"")+" style='height:"+px(row)+"; line-height:"+px(row)+"; padding:0 "+px(1)+";'>"+escape(items[n].get<std::string>())+"</button>";
    const auto title=next.value("title",std::string());
    const auto turns_label=next.value("turns_label",std::string()),funds_label=next.value("funds_label",std::string());
    const float info_font=std::min(fit(turns_label,78),fit(funds_label,78));
    const auto info="<div class='im-line' style='padding:0 "+px(1)+"; line-height:"+px(15.5f)+";'><span>"+escape(turns_label)+"</span><span id='intermission-turns'>"+std::to_string(next.value("turns",0u))+"</span></div>"
        "<div class='im-line' style='padding:0 "+px(1)+"; line-height:"+px(15.5f)+";'><span>"+escape(funds_label)+"</span>"+funds_field("intermission",next.value("funds",0u),px(60),px(info_font),px(15.5f))+"</div>";
    auto episode=localization::catalog().ui("intermission_episode");
    if(const auto at=episode.find("{n}");at!=std::string::npos)episode.replace(at,3,std::to_string(next.value("episode",0u)));
    const auto footer=episode+" "+next.value("scene_title",std::string())+" "+next.value("clear_label",std::string());
    std::string body="<div class='im-root' id='intermission' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>"+
        panel(120,25,199,39,"<div style='text-align:center;'>"+escape(title)+"</div>",fit(title,76),"intermission-title")+
        panel(33,41,103,menu_bottom,menu,10.5f,"intermission-menu")+
        panel(145,49,287,79,info,info_font,"intermission-info")+
        panel(34,chapter_y,287,chapter_y+14,"<div id='intermission-scene' style='padding:0 "+px(1)+";'>"+escape(footer)+"</div>",fit(footer,250),"intermission-footer");
    if(submenu) {
        const auto& swap=next.at("swap_items");const unsigned chosen=next.value("swap_cursor",0u);
        std::string options;
        for(unsigned n=0;n<swap.size();++n)
            options+="<button id='intermission-swap:"+std::to_string(n)+"' class='fit"+(n==chosen?" on":"")+"' data-fit-min='0.5' style='height:"+px(20)+"; line-height:"+px(20)+"; padding:0 "+px(2)+";'>"+escape(swap[n].get<std::string>())+"</button>";
        body+=panel(109,121,155,160,options,10.5f,"intermission-swap");
    }
    const auto hint=label(next.value("swap_refused",false)?"intermission_swap_refused":submenu?"intermission_swap_hint":funds_editing=="intermission"?"funds_edit_hint":"intermission_hint");
    body+="<div class='im-hint"+std::string(next.value("swap_refused",false)?" im-refused":"")+"' style='left:0; top:"+px(restricted?222:228)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+hint+"</div></div>";
    cost.mark(cost.build);refresh(intermission_doc,body,true);cost.mark(cost.refreshed);intermission_doc->SetClass("modal",false);focus_funds(intermission_doc,"intermission");
}
// ユニット改造 / 武器改造: the machine list (layout 0x6B) and the five-stat screen
// (0x75), in the original's 320x240 coordinates like the intermission menu.
// The weapon table the original draws on the 武器改造 list (layout 0x77) and the
// The 二回行動 crown (the map's unit window draws ROM glyph 1460 beside the level), in a
// 14 x 12 cell: for HD images the user's W drawn after it (double_move_w.hpp, embedded;
// user, 2026-10-30); for original images the icon cut from the ROM font (the manifest's
// weapon_markers.double_move); without the latter the symbol font's U+E5B4 in gold, and
// a gold W badge without any of them.
std::string double_move_crown(const json& icons,float u) {
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const auto found=icons.find("double_move");
    const bool rom=found!=icons.end() && found->contains("path");
    if(hd_portraits()) {
        static const std::string name=[]{queue_file("double-move-w",std::vector<char>(double_move_w::png,double_move_w::png+double_move_w::size));return std::string("double-move-w");}();
        // Placed itself, without the sheet's 8 dp image margin (.card's rule, on every img).
        return "<img src='"+name+"' style='position:absolute; left:0; top:"+px(2)+"; width:"+px(14)+"; height:"+px(12)+"; margin:0;'/>";
    }
    if(!symbol_font.empty() && !rom)
        return "<span class='im-mark crown' style='font-size:"+px(13)+"; line-height:"+px(16)+";'>\uE5B4</span>";
    if(rom) {
        const float w=found->value("width",14.f),h=found->value("height",12.f);
        return "<img src='"+escape(image(found->at("path").get<std::string>(),int(w*u+.5f)))+"' style='position:absolute; left:0; top:"+px(2)+"; width:"+px(w)+"; height:"+px(h)+"; margin:0;'/>";
    }
    return "<span class='im-badge map' style='width:"+px(12)+"; height:"+px(11)+"; line-height:"+px(11)+"; font-size:"+px(7)+";'>W</span>";
}
// 武器一覧 (0x7A): a boxed header row (page / 武器名 / 攻撃力 / 射程 / 命中), rows of
// 16 with the original 格／射 icon before the name and the P／B／MAP icons after it,
// then the selected weapon's 弾数, terrain letters, 必要気力, 消費EN, 必要技能 and
// クリティカル補正 in the boxed bands at y 160 and 180. Returns the panel body.
// The weapon markers in the symbol font, at U+E000 + their ROM glyph id.
const char* marker_glyph(const std::string& token) {
    return token=="格"?"\uE0F4":token=="射"?"\uE0F3":token=="P"?"\uE0F1":token=="B"?"\uE0F2":token=="MAP"?"\uE23F":nullptr;
}
// A weapon's menu name as the weapon screens draw it: 格／射 badges in front, the name
// shrinking into the room the badges leave, P／B／MAP behind (weapon_markers splits them).
std::string weapon_name_html(const json& r,const json& W,float u,float width) {
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    // HD images: the symbol font's markers (U+E000 + ROM glyph id, drawn after the ROM
    // icons, build_symbol_font.py). Original images: the icons cut from the ROM font
    // (battle_assets.py) at their pixel size. A text badge only when neither is there.
    const json icons=W.value("icons",json::object());
    const bool vector_marks=!symbol_font.empty() && (hd_portraits() || icons.empty());
    const auto badge=[&](const std::string& token){
        if(const char* glyph=marker_glyph(token); glyph && vector_marks)
            return "<span class='im-mark"+std::string(token=="MAP"?" map":"")+"' style='font-size:"+px(13)+"; margin:0 "+px(1)+";'>"+glyph+"</span>";
        if(const auto found=icons.find(token);found!=icons.end() && found->contains("path")) {
            const float w=found->value("width",8.f),h=found->value("height",10.f);
            // Inline: the panel's portraits are blocks (.im-panel img).
            return "<img src='"+escape(image(found->at("path").get<std::string>(),int(w*u+.5f)))+"' style='display:inline-block; width:"+px(w)+"; height:"+px(h)+
                "; vertical-align:middle; margin:0 "+px(1)+";'/>";
        }
        const char* cls=token=="格"?"melee":token=="射"?"ranged":token=="P"?"post":token=="B"?"beam":"map";
        const float w=token=="MAP"?22.f:10.f;
        return "<span class='im-badge "+std::string(cls)+"' style='width:"+px(w)+"; height:"+px(11)+"; line-height:"+px(11)+"; font-size:"+px(token=="MAP"?6.f:7.f)+";'>"+escape(token)+"</span>";
    };
    std::string name;
    const auto markers=r.value("markers",json::array());
    for(const auto& m:markers)if(m=="格" || m=="射")name+=badge(m.get<std::string>());
    // The name keeps to the room its marker icons leave and shrinks there (fit_lines), rather than the
    // column clipping the P／B／MAP icon.
    float room=width;for(const auto& m:markers)room-=m=="MAP"?26:15;
    name+="<span class='fit fit-group' data-fit-group='weapon-name' data-fit-min='0.5' style='max-width:"+px(room)+"; vertical-align:middle;'>"+escape(r.value("display_name",r.value("name",std::string())))+"</span>";
    for(const auto& m:markers)if(m!="格" && m!="射")name+=badge(m.get<std::string>());
    return name;
}
std::string weapon_table(const json& next,const std::string& id_prefix,float u,float line,const std::string& page_text) {
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    // A plain name cell gives 4 of its units to a margin on its right, so a name that fills its
    // column (and shrinks to it) still parts from the next column, as the original's half-width text did.
    const auto span=[&](const std::string& text,float width,const std::string& cls="",float font=0,float gap=0){
        const bool name=cls.empty();
        // The labels (dim, not a value dimmed with its row) share one face, as the weapon names do (fit_lines).
        const std::string group=cls=="im-dim"?" fit-group' data-fit-group='weapon-label":"";
        return "<span class='fit "+cls+group+"' style='width:"+px(name?width-4:width)+";"+(name?" margin-right:"+px(4)+";":"")+(font?" font-size:"+px(font)+";":"")+(gap?" margin-left:"+px(gap)+";":"")+"'>"+escape(text)+"</span>";};
    const auto cell=[&](float x0,float x1,float y0,float y1,const std::string& content,const std::string& extra=""){
        return "<div style='position:absolute; left:"+px(x0-21)+"; top:"+px(y0-21)+"; width:"+px(x1-x0)+"; height:"+px(y1-y0)+"; border-width:"+px(line)+"; border-color:#3a78e0; box-sizing:border-box; line-height:"+px(y1-y0-2*line)+"; white-space:nowrap; overflow:hidden;"+extra+"'>"+content+"</div>";
    };
    const auto& W=next.at("weapon_labels");const auto wl=[&](const char* key){return W.value(key,std::string());};
    const auto number=[](const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("---");};
    const auto signed_number=[](const json& v){const int n=v.is_number()?v.get<int>():0;return n>0?"+"+std::to_string(n):n<0?std::to_string(n):std::string("\u00b1 0");};
    const auto range=[](const json& r){const unsigned a=r.value("range_min",0u),b=r.value("range_max",0u);return a==b?std::to_string(a):std::to_string(a)+"\uff5e"+std::to_string(b);};
    const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);
    std::string body=cell(21,68,21,44,"<div style='text-align:right; padding-right:"+px(4)+";'>"+escape(page_text)+"</div>")+
        cell(68,164,21,44,"<div style='text-align:center;' class='im-dim fit fit-group' data-fit-group='weapon-label'>"+escape(wl("weapon"))+"</div>")+
        cell(164,220,21,44,"<div style='text-align:center;' class='im-dim fit fit-group' data-fit-group='weapon-label'>"+escape(wl("power"))+"</div>")+
        cell(220,260,21,44,"<div style='text-align:center;' class='im-dim fit fit-group' data-fit-group='weapon-label'>"+escape(wl("range"))+"</div>")+
        cell(260,299,21,44,"<div style='text-align:center;' class='im-dim fit fit-group' data-fit-group='weapon-label'>"+escape(wl("hit"))+"</div>");
    std::string list;
    for(unsigned n=0;n<rows.size();++n) {
        const auto& r=rows[n];
        const std::string name=weapon_name_html(r,W,u,146);
        // A combination attack the party cannot use yet (a partner missing, the pilots, an unlock) in the dim face.
        const bool dim=r.contains("combo") && !r.at("combo").value("ok",false);
        list+="<button id='"+id_prefix+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"
            "<span class='"+(dim?"im-dim":"")+"' style='width:"+px(146)+"; white-space:nowrap; overflow:hidden;'>"+name+"</span>"+span(number(r.at("power")),40,dim?"im-right im-dim":"im-right")+span(range(r),44,dim?"im-right im-dim":"im-right")+span(signed_number(r.value("hit",json())),40,dim?"im-right im-dim":"im-right")+"</button>";
    }
    body+="<div id='"+id_prefix.substr(0,id_prefix.size()-1)+"-list' style='position:absolute; left:0; top:"+px(24)+"; width:100%;'>"+list+"</div>";
    const auto& sel=rows.empty()?json::object():rows[std::min<unsigned>(cursor,rows.size()-1)];
    const auto& unit=next.at("unit");
    // Under the six rows, for a combination attack: the partners (one not in the party in
    // red, so marked), then what else the attack needs, or that it is a matter of standing
    // together on the map. The details' skill cell names it a combination attack.
    if(sel.contains("combo")) {
        const auto& c=sel.at("combo");
        std::string first,second;
        if(c.contains("forms"))first=combo_note("ability_combo_forms",c.at("forms"));
        else {
            // The partners' names in red, last how close they must stand; the pilot pairing
            // on a second line when that is what fails (user, 2026-10-21).
            std::vector<std::string> names;
            for(const auto& p:c.value("partners",json::array()))names.push_back("<span class='im-down'>"+escape(p.value("name",std::string()))+"</span>");
            std::string range=escape(localization::catalog().ui("ability_combo_range"));
            if(const auto at=range.find("{n}");at!=std::string::npos)range.replace(at,3,"1");
            first=combo_note("ability_combo_with",names)+range;
            if(!c.value("pilots_ok",true))second=label("ability_combo_pilots");
        }
        if(!c.value("ok",false)){first="<span class='im-dim'>"+first+"</span>";if(!second.empty())second="<span class='im-dim'>"+second+"</span>";}
        // The six rows end at 141 and the details start at 160: two small lines in between.
        const auto note=[&](float y,const std::string& html){return "<div class='fit' style='position:absolute; left:"+px(4)+"; top:"+px(y-21)+"; width:"+px(270)+"; height:"+px(9.5f)+"; line-height:"+px(9.5f)+"; font-size:"+px(7)+"; white-space:nowrap; overflow:hidden;'>"+html+"</div>";};
        body+=note(141.5f,first);
        if(!second.empty())body+=note(151,second);
    }
    const auto need=[](const json& v,int have){return (v.is_number()&&v.get<int>()?std::to_string(v.get<int>()):std::string("---"))+"("+(have>=0?std::to_string(have):std::string("---"))+")";};
    const std::string ammo=sel.contains("ammo")?std::to_string(sel.value("ammo",0u))+"/"+std::to_string(sel.value("ammo_max",0u)):std::string("--/--");
    const std::string terrain=sel.value("terrain",std::string("----"));
    const bool low_morale=sel.value("morale",0)>0 && unit.value("morale",-1)>=0 && sel.value("morale",0)>unit.value("morale",-1),low_en=sel.value("en",0)>0 && sel.value("en",0)>unit.value("en",0);
    const auto letter=[&](float x0,float x1,const char* key,const std::string& v){return cell(x0,x1,160,180,"<div class='im-row' style='padding:0 "+px(3)+";'>"+span(wl(key),16,"im-dim")+span(v,x1-x0-24,"im-right")+"</div>");};
    body+=cell(21,100,160,180,"<div class='im-row' style='padding:0 "+px(3)+";'>"+span(wl("ammo"),34,"im-dim")+span(ammo,38,"im-right")+"</div>")+
        cell(100,140,160,180,"<div style='text-align:center;' class='im-dim fit fit-group' data-fit-group='weapon-label'>"+escape(wl("terrain"))+"</div>")+
        letter(140,180,"air",terrain.substr(0,1))+letter(180,220,"land",terrain.substr(1,1))+letter(220,260,"sea",terrain.substr(2,1))+letter(260,299,"space",terrain.substr(3,1))+
        cell(21,164,180,220,"<div class='im-row' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(3)+";'>"+span(wl("morale"),60,"im-dim")+span(need(sel.value("morale",json()),unit.value("morale",-1)),76,low_morale?"im-right im-down":"im-right")+"</div>"
            "<div class='im-row' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(3)+";'>"+span(wl("en"),60,"im-dim")+span(need(sel.value("en",json()),unit.value("en",-1)),76,low_en?"im-right im-down":"im-right")+"</div>","line-height:"+px(19)+";")+
        cell(164,299,180,220,"<div class='im-row' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(3)+";'>"+span(wl("skill"),56,"im-dim")+span(sel.contains("skill_name")?sel.value("skill_name",std::string()):sel.contains("combo")?localization::catalog().ui("ability_combo"):std::string(),72)+"</div>"
            "<div class='im-row' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(3)+";'>"+span(wl("critical"),80,"im-dim")+span(signed_number(sel.value("critical",json()))+"%",48,"im-right")+"</div>","line-height:"+px(19)+";");
    return body;
}

// The panel behind a unit's battle picture on the unit ability, upgrade and swap confirm
// pages is left clear: the game fills it in the panel's colour and draws its focus lines
// over that (host/focus_lines.hpp), as bright as the original's. The picture is drawn at
// the original's size (one pixel for one), so the lines show around it as they did.
constexpr const char* kLinesPanel="transparent";
float original_side(const json& owner,float most){
    const auto& art=owner.value("art",json::object());
    return std::min(most,std::max(art.value("width",96.f),art.value("height",96.f)));
}
// A gauge string from upgrade_page.cpp: reached ▶, planned in green, open ▷; the cells
// past the original cap are the same triangles in yellow.
// A plan the funds do not cover shows as open cells.
std::string gauge_html(const std::string& cells,bool plan_shown=true) {
    std::string gauge;
    for(char c:cells)gauge+=c=='>'?"▶":c=='.'?"▷":c=='+'?(plan_shown?"<em>▶</em>":"▷"):c=='#'?(plan_shown?"<em>▶</em>":"<i>▷</i>"):c=='*'?"<i>▶</i>":"<i>▷</i>";
    return gauge;
}
void upgrade_sync() {
    SyncCost cost{"upgrade"};
    const auto [shared,revision]=upgrade_page::shared_state();const json& next=*shared;
    if(revision!=upgrade_seen){upgrade_request=next;upgrade_seen=revision;}
    if(!next.value("visible",false)){document_close(upgrade_doc);upgrade_stamp.clear();return;}
    const auto stamp=std::to_string(revision)+"/"+localization::catalog().locale+frame_stamp()+funds_editing+"#"+std::to_string(pictures::serial);
    if(upgrade_doc && upgrade_stamp==stamp)return;
    upgrade_stamp=stamp;
    cost.mark(cost.state);
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;
    const auto box=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="",const std::string& extra="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";"+extra+"'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(10.5f,width/std::max(1.f,text_units(text)));};
    // The list rows and their labels share one face, a size under the panels around them.
    const float face=10.5f;const auto lfit=[&](const std::string& text,float width){return std::min(face,fit(text,width));};
    // A plain name cell gives 4 of its units to a margin on its right, so a name that fills its
    // column (and shrinks to it) still parts from the next column, as the original's half-width text did.
    const auto span=[&](const std::string& text,float width,const std::string& cls="",float font=0,float gap=0){
        const bool name=cls.empty();
        return "<span class='fit "+cls+"' style='width:"+px(name?width-4:width)+";"+(name?" margin-right:"+px(4)+";":"")+(font?" font-size:"+px(font)+";":"")+(gap?" margin-left:"+px(gap)+";":"")+"'>"+escape(text)+"</span>";};
    const auto& L=next.at("labels");const auto label_of=[&](const char* key){return L.value(key,std::string());};
    const auto number=[](const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("-----");};
    const std::string screen=next.value("screen",std::string());
    // The full-upgrade bonus (the original's layout 0x8C breaks it into five short lines):
    // two sentences, the weapons picked out, each line shrinking to the box if it must.
    // 「X を最大まで改造したので、」「特別ボーナスとして Y が追加されます」; English parts by spaces.
    const auto bonus_box=[&]{
        const auto& b=next.at("bonus");const auto& bl=next.at("bonus_labels");
        const std::string gap=localization::style(localization::catalog().locale)=="en"?" ":"";
        const auto name=[&](const char* key){return "<span style='color:#ffd75e;'>"+escape(b.value(key,std::string()))+"</span>";};
        const std::string first=b.value("upgraded",std::string())+gap+bl[0].get<std::string>(),second=bl[1].get<std::string>()+gap+b.value("unlocked",std::string())+gap+bl[2].get<std::string>();
        // One size for both lines: the longer one decides it.
        const float size=std::min(11.f,232.f/std::max({1.f,text_units(first),text_units(second)}));
        const auto line=[&](const std::string& html,const std::string&){
            return "<div class='fit' style='text-align:center; height:"+px(22)+"; line-height:"+px(22)+"; font-size:"+px(size)+";'>"+html+"</div>";};
        return "<div class='im-shade'></div>"+box(39,92,281,152,"<button id='upgrade-dismiss' style='height:"+px(60)+"; padding:"+px(7)+" "+px(6)+";'>"+
            line(name("upgraded")+gap+escape(bl[0].get<std::string>()),first)+line(escape(bl[1].get<std::string>())+gap+name("unlocked")+gap+escape(bl[2].get<std::string>()),second)+"</button>",10.5f,"upgrade-bonus");
    };
    std::string body="<div class='im-root' id='upgrade' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    if(screen=="list") {
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);
        std::string list;
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            list+="<button id='upgrade:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(18)+"; line-height:"+px(18)+"; padding:0 "+px(2)+";'>"+
                span(r.value("name",std::string()),148)+span("HP",22,"im-dim")+span(number(r.at("hp")),34,"im-right")+span("EN",22,"im-dim",0,8)+span(number(r.at("en")),30,"im-right")+"</button>";
        }
        const auto& sel=rows.empty()?json::object():rows[std::min<unsigned>(cursor,rows.size()-1)];
        const auto page=std::to_string(next.value("page",0u)+1)+"/"+std::to_string(next.value("pages",1u));
        const std::string pilot=sel.value("pilot",std::string());
        body+=box(21,21,299,219,
            "<div class='im-row' style='height:"+px(20)+"; line-height:"+px(20)+";'>"+span(page,60,"im-right")+"<span style='width:"+px(210)+"; text-align:center;'>"+escape(next.value("title",std::string()))+"</span></div>"
            "<div id='upgrade-list' style='margin-top:"+px(2)+";'>"+list+"</div>"
            "<div class='im-row' style='position:absolute; left:0; top:"+px(153)+"; width:100%; box-sizing:border-box; height:"+px(22)+"; line-height:"+px(22)+"; padding:0 "+px(3)+"; border-top-width:"+px(line)+"; border-top-color:#3a78e0;'>"+
                span(label_of("mobility"),44,"im-dim")+span(number(sel.value("mobility",json())),30,"im-right")+span(label_of("armor"),40,"im-dim",0,22)+span(number(sel.value("armor",json())),40,"im-right")+span(label_of("limit"),40,"im-dim",0,22)+span(number(sel.value("limit",json())),30,"im-right")+"</div>"
            "<div class='im-row' style='position:absolute; left:0; top:"+px(176)+"; width:100%; box-sizing:border-box; height:"+px(22)+"; line-height:"+px(22)+"; padding:0 "+px(3)+"; border-top-width:"+px(line)+"; border-top-color:#3a78e0;'>"+
                span(label_of("pilot"),52,"im-dim")+span(pilot.empty()?"--------":pilot,100,"",0,6)+span(label_of("funds"),40,"im-dim",0,10)+funds_field("upgrade",next.value("funds",0u),px(60),px(10.5f),px(22))+"</div>",
            face,"upgrade-panel");
        if(next.value("window",std::string())=="refitted") {
            // An EW swap the last payment made (upgrade_page.cpp): the original has no message,
            // only the new name in the row. Both machine names picked out as in the bonus box.
            const auto& r=next.at("refitted");
            auto plain=localization::catalog().ui("upgrade_refitted");
            std::string html=escape(plain);
            for(const char* key:{"from","to"}) {
                const std::string mark=std::string("{")+key+"}",name=r.value(key,std::string());
                if(const auto at=plain.find(mark);at!=std::string::npos)plain.replace(at,mark.size(),name);
                if(const auto at=html.find(mark);at!=std::string::npos)html.replace(at,mark.size(),"<span style='color:#ffd75e;'>"+escape(name)+"</span>");
            }
            body+="<div class='im-shade'></div>"+box(39,98,281,130,"<button id='upgrade-dismiss' class='fit' style='height:"+px(32)+"; line-height:"+px(32)+"; text-align:center;'>"+html+"</button>",
                std::min(11.f,232.f/std::max(1.f,text_units(plain))),"upgrade-refitted");
        }
        const std::string hint=next.value("window",std::string())=="refitted"?"upgrade_message_hint":next.value("pages",1u)>1?"upgrade_list_hint_pages":"upgrade_list_hint";
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(hint)+"</div>";
    } else if(screen=="weapons" || screen=="weapon") {
        // Weapon list (layout 0x77): name / power / range / hit rows, the selected
        // weapon's details below; the confirm screen (0x78) on top of the list frame.
        const auto& W=next.at("weapon_labels");const auto wl=[&](const char* key){return W.value(key,std::string());};
        const auto signed_number=[](const json& v){const int n=v.is_number()?v.get<int>():0;return n>0?"+"+std::to_string(n):n<0?std::to_string(n):std::string("0");};
        const auto range=[](const json& r){const unsigned a=r.value("range_min",0u),b=r.value("range_max",0u);return a==b?std::to_string(a):std::to_string(a)+"-"+std::to_string(b);};
        const bool confirm=screen=="weapon";
        const json rows=confirm?json::array({next.at("weapon")}):next.at("rows");
        const unsigned cursor=confirm?0:next.value("cursor",0u);
        {
            // The list frame stays under the confirm screen; the confirm shows the
            // one weapon in its own row set.
            json table=next;table["rows"]=rows;table["cursor"]=cursor;
            const auto page=std::to_string(next.value("page",0u)+1)+"/ "+std::to_string(next.value("pages",1u));
            body+=box(21,21,299,219,weapon_table(table,"upgrade:",u,line,page),10.5f,"upgrade-panel","padding:0;");
        }
        const auto window=next.value("window",std::string());
        if(confirm) {
            const auto& w=next.at("weapon");
            // The plan (←→) shows its power and its whole price in green; one the funds do
            // not cover (the screen re-entered with less money) shows its price in red.
            const bool poor=next.value("plan_cost",0u)>next.value("funds",0u),plan=w.contains("target") && !poor;
            const std::string gauge=gauge_html(w.value("gauge",std::string()),plan);
            // Layout 0x78: name and gauge at y 64, 攻撃力 ▶ preview and 資金 at 88, 費用 in its own box.
            body+="<div class='im-shade'></div>"+box(21,61,299,107,
                "<div class='im-row' style='height:"+px(24)+"; line-height:"+px(24)+"; padding:0 "+px(3)+";'>"+span(w.value("display_name",w.value("name",std::string())),150,"",std::min(10.f,fit(w.value("display_name",w.value("name",std::string())),148)))+"<span class='im-gauge' style='width:"+px(120)+"; font-size:"+px(9)+";'>"+gauge+"</span></div>"
                "<div class='im-row' style='height:"+px(20)+"; line-height:"+px(20)+"; padding:0 "+px(3)+";'>"+span(wl("power"),44,"im-dim")+span(number(w.at("power")),40,"im-right")+span("▶",14,"im-dim")+span(number(w.value("target",w.value("preview",json()))),40,plan?"im-right im-plan":"im-right")+
                    span(label_of("funds"),32,"im-dim",0,10)+funds_field("upgrade",next.value("funds",0u),px(56),px(11),px(20))+"</div>",10.f,"upgrade-weapon")+
                box(181,107,299,123,"<div class='im-row' style='height:"+px(15)+"; line-height:"+px(15)+"; padding:0 "+px(3)+";'>"+span(label_of("price"),32,"im-dim")+span(number(next.value("plan_cost",0u)?next.at("plan_cost"):w.value("price",json())),76,poor?"im-right im-poor":plan?"im-right im-plan":"im-right")+"</div>",10.f,"upgrade-weapon-price");
            if(const std::string raised=cap_legend(w.value("original_cap",0u),w.value("cap",0u));!raised.empty())
                body+="<div class='im-dim' style='position:absolute; left:"+px(24)+"; top:"+px(110)+"; width:"+px(150)+"; font-size:"+px(7)+"; line-height:"+px(12)+";'>"+raised+"</div>";
            if(window=="confirm")
                body+=box(261,133,291,171,"<button id='upgrade-confirm' class='"+std::string(cursor==0?"on":"")+"' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(2)+";'>"+escape(label_of("yes"))+"</button><button id='upgrade-cancel' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(2)+";'>"+escape(label_of("no"))+"</button>",8.f,"upgrade-choice");
            else body+=box(85,61,235,83,"<button id='upgrade-dismiss' class='fit' style='height:"+px(22)+"; line-height:"+px(22)+"; text-align:center;'>"+escape(label_of(window=="poor"?"poor":"maxed"))+"</button>",fit(label_of(window=="poor"?"poor":"maxed"),146),"upgrade-message");
        } else if(window=="bonus") {
            // Layout 0x8C: 「X を最大まで改造したので、特別ボーナスとして Y が追加されます」.
            body+=bonus_box();
        }
        const char* hint=confirm?(window=="confirm"?"upgrade_weapon_confirm_hint":"upgrade_message_hint"):window=="bonus"?"upgrade_message_hint":next.value("pages",1u)>1?"upgrade_weapons_hint_pages":"upgrade_weapons_hint";
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(hint)+"</div>";
    } else if(screen=="unified") {
        // Unified weapon upgrade (upgrade_page.cpp): the unit, one level for all its weapons
        // with ◀ ▶ and the gauge, the plan's price, then every weapon's power and the power
        // the plan reaches.
        const auto& unit=next.at("unit");const auto& rows=next.at("rows");
        const unsigned level=next.value("level",0u),cap=next.value("cap",0u),plan=next.value("plan",0u);
        const uint32_t money=next.value("funds",0u),price=plan?next.value("plan_cost",0u):next.value("next_price",0u);
        const bool priced=plan || next.contains("next_price");
        const std::string title=label("upgrade_unified_title");
        body+=box(21,10,299,58,
            "<div class='im-row' style='height:"+px(22)+"; line-height:"+px(22)+"; padding:0 "+px(4)+";'>"+span(unit.value("name",std::string()),150,"",fit(unit.value("name",std::string()),146))+
                span(title,118,"im-dim im-right",std::min(10.f,fit(title,118)))+"</div>"
            "<button id='upgrade-go' class='im-row' style='height:"+px(22)+"; line-height:"+px(22)+"; padding:0 "+px(4)+";'>"+span(label("upgrade_unified_level"),52,"im-dim",std::min(10.f,fit(label("upgrade_unified_level"),50)))+
                span(std::to_string(plan?level+plan:level)+"/"+std::to_string(cap),36,plan?"im-right im-plan":"im-right")+
                "<span class='im-gauge' style='width:"+px(160)+"; margin-left:"+px(10)+"; font-size:"+px(9)+";'>"+gauge_html(next.value("gauge",std::string()))+"</span></button>",10.5f,"upgrade-unified-head");
        body+=box(21,59,299,79,"<div class='im-row' style='height:"+px(20)+"; line-height:"+px(20)+"; padding:0 "+px(4)+";'>"+
                "<button id='upgrade-less' class='im-step' style='width:"+px(18)+";'>◀</button><button id='upgrade-more' class='im-step' style='width:"+px(18)+";'>▶</button>"+
                span(label_of("price"),36,"im-dim",0,8)+span(priced?std::to_string(price):std::string("-----"),62,price>money?"im-right im-poor":plan?"im-right im-plan":"im-right")+
                span(label_of("funds"),36,"im-dim",0,14)+funds_field("upgrade",money,px(64),px(10.5f),px(20))+"</div>",10.f,"upgrade-unified-money");
        {
            const auto& W=next.at("weapon_labels");
            const auto page=next.value("pages",1u)>1?std::to_string(next.value("page",0u)+1)+"/"+std::to_string(next.value("pages",1u)):std::string();
            std::string lines="<div class='im-row im-dim' style='height:"+px(14)+"; line-height:"+px(14)+"; padding:0 "+px(4)+";'>"+span(W.value("weapon",std::string()),176,"im-dim")+
                span(W.value("power",std::string()),40,"im-dim im-right",std::min(10.f,fit(W.value("power",std::string()),40)))+span(page,54,"im-dim im-right")+"</div>";
            for(const auto& r:rows) {
                const bool raised=r.contains("target");
                lines+="<div class='im-row' style='height:"+px(14)+"; line-height:"+px(14)+"; padding:0 "+px(4)+";'>"+"<span style='width:"+px(150)+"; white-space:nowrap; overflow:hidden;'>"+weapon_name_html(r,W,u,146)+"</span>"+
                    span("Lv"+std::to_string(r.value("level",0u)),26,"im-dim im-right")+span(number(r.at("power")),40,"im-right")+span(raised?"▶":"",14,"im-dim")+span(raised?number(r.at("target")):std::string(),40,"im-right im-plan")+"</div>";
            }
            body+=box(21,80,299,219,lines,10.f,"upgrade-unified-rows");
        }
        const auto window=next.value("window",std::string());
        if(window=="confirm") {
            std::string ask=label("upgrade_unified_ask");
            if(const auto at=ask.find("{level}");at!=std::string::npos)ask.replace(at,7,std::to_string(std::min(level+plan,cap)));
            body+="<div class='im-shade'></div>"+box(53,101,267,139,"<div style='padding:"+px(3)+" "+px(4)+";'>"+escape(ask)+"</div>"
                "<div class='im-row' style='padding:0 "+px(4)+";'>"+span(label_of("price"),50,"im-dim")+span(number(next.value("plan_cost",0u)),70,"im-right im-plan")+"</div>",std::min(10.f,fit(ask,206)),"upgrade-window")+
                box(221,139,251,163,"<button id='upgrade-confirm' class='on' style='height:"+px(12)+"; line-height:"+px(12)+"; padding:0 "+px(2)+";'>"+escape(label_of("yes"))+"</button><button id='upgrade-cancel' style='height:"+px(12)+"; line-height:"+px(12)+"; padding:0 "+px(2)+";'>"+escape(label_of("no"))+"</button>",7.5f,"upgrade-choice");
        } else if(window=="poor" || window=="maxed") {
            const std::string message=window=="poor"?label_of("poor"):next.value("weapons",0u)?label_of("maxed"):label("upgrade_unified_none");
            body+="<div class='im-shade'></div>"+box(85,61,235,83,"<button id='upgrade-dismiss' class='fit' style='height:"+px(22)+"; line-height:"+px(22)+"; text-align:center;'>"+escape(message)+"</button>",fit(message,146),"upgrade-message");
        } else if(window=="bonus") {
            body+=bonus_box();
        }
        const char* hint=window=="confirm"?"upgrade_confirm_hint":!window.empty()?"upgrade_message_hint":next.value("pages",1u)>1?"upgrade_unified_hint_pages":"upgrade_unified_hint";
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(hint)+"</div>";
    } else if(screen=="stats") {
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);const auto& unit=next.at("unit");
        std::string cap=label_of("cap");
        if(const auto at=cap.find("  ");at!=std::string::npos)cap.replace(at,2,std::to_string(next.value("cap",0u)));
        const auto& row_at=rows[std::min<unsigned>(cursor,rows.size()-1)];
        const std::string raised=cap_legend(row_at.value("original_cap",0u),next.value("cap",0u));
        std::string lines;
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            const std::string gauge=gauge_html(r.value("gauge",std::string()));
            lines+="<button id='upgrade:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(17)+"; line-height:"+px(17)+"; padding:0 "+px(3)+";'>"+
                span(r.value("name",std::string()),44)+span(number(r.at("value")),40,"im-right")+span("▶",16,"im-dim")+span(number(r.value("target",r.value("preview",json()))),40,r.contains("target")?"im-right im-plan":"im-right")+
                "<span class='im-gauge' style='width:"+px(120)+"; margin-left:"+px(8)+"; font-size:"+px(9)+";'>"+gauge+"</span></button>";
        }
        body+=box(21,10,175,42,"<div style='padding:0 "+px(4)+"; line-height:"+px(31)+";'>"+escape(unit.value("name",std::string()))+"</div>",fit(unit.value("name",std::string()),146),"upgrade-name")+
            box(21,43,175,89,"<div style='padding:"+px(3)+" "+px(4)+" 0;'>"+escape(label_of("question"))+"<br/>"+escape(cap)+"</div>",fit(label_of("question"),146),"upgrade-question")+
            box(21,90,175,131,"<div class='im-row' style='padding:0 "+px(4)+";'>"+span(label_of("funds"),50,"im-dim")+funds_field("upgrade",next.value("funds",0u),px(90),px(12),px(16))+"</div>"
                // 費用 is the whole plan's price once one stands (←→), else the cursor row's next level.
                "<div class='im-row' style='padding:0 "+px(4)+";'>"+span(label_of("price"),50,"im-dim")+
                    (next.value("plan_cost",0u)?span(number(next.at("plan_cost")),90,"im-right im-plan"):
                        span(number(row_at.value("price",json())),90,row_at.value("price",0u)>next.value("funds",0u)?"im-right im-poor":"im-right"))+"</div>"+
                // The 上限突破 legend fills the money box's spare third row; the question box has no room for it.
                (raised.empty()?std::string():"<div class='im-dim' style='padding:0 "+px(4)+"; font-size:"+px(7)+"; line-height:"+px(12)+";'>"+raised+"</div>"),10.f,"upgrade-money");
        std::string art;
        if(unit.contains("art") && unit.at("art").contains("path")) {
            const float w=unit.at("art").value("width",96.f),h=unit.at("art").value("height",96.f),scale=std::min(1.f,std::min(118.f/w,118.f/h));
            art=picture_or_gap(image_async(portrait_path(unit.at("art")),int(w*scale*u+.5f)),"width:"+px(w*scale)+"; height:"+px(h*scale)+"; margin:auto;");
        }
        body+=box(176,8,302,132,art,10.f,"upgrade-art",std::string("display:flex; align-items:center; justify-content:center; background-color:")+kLinesPanel+";")+
            box(21,133,302,219,lines,10.5f,"upgrade-rows");
        const auto window=next.value("window",std::string());
        if(!window.empty()) {
            body+="<div class='im-shade'></div>";
            if(window=="confirm")
                // The whole plan's price under the question: the money box is behind the window.
                body+=box(53,101,267,139,"<div style='padding:"+px(3)+" "+px(4)+";'>"+escape(label_of("ask"))+"</div>"
                    "<div class='im-row' style='padding:0 "+px(4)+";'>"+span(label_of("price"),50,"im-dim")+span(number(next.value("plan_cost",0u)),70,"im-right im-plan")+"</div>",10.f,"upgrade-window")+
                    box(221,139,251,163,"<button id='upgrade-confirm' class='on' style='height:"+px(12)+"; line-height:"+px(12)+"; padding:0 "+px(2)+";'>"+escape(label_of("yes"))+"</button><button id='upgrade-cancel' style='height:"+px(12)+"; line-height:"+px(12)+"; padding:0 "+px(2)+";'>"+escape(label_of("no"))+"</button>",7.5f,"upgrade-choice");
            else
                body+=box(85,61,235,83,"<button id='upgrade-dismiss' style='height:"+px(22)+"; line-height:"+px(22)+"; text-align:center;'>"+escape(label_of(window=="poor"?"poor":"maxed"))+"</button>",fit(label_of(window=="poor"?"poor":"maxed"),146),"upgrade-message");
        }
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(window.empty()?"upgrade_stats_hint":window=="confirm"?"upgrade_confirm_hint":"upgrade_message_hint")+"</div>";
    }
    body+="</div>";
    cost.mark(cost.build);refresh(upgrade_doc,body,true);cost.mark(cost.refreshed);upgrade_doc->SetClass("modal",false);focus_funds(upgrade_doc,"upgrade");
}

// 強化パーツ (parts_page.cpp): the machine list (layout 0x70), the slots with the
// inventory and stat preview (0x7E) and the owned copies of one part (0x7F), each
// on the original panel rectangles.
unsigned parts_holders_first=0;   // the holders list's first shown row
void parts_sync() {
    SyncCost cost{"parts"};
    const auto [shared,revision]=parts_page::shared_state();const json& next=*shared;
    if(revision!=parts_seen){parts_request=next;parts_seen=revision;}
    if(!next.value("visible",false)){document_close(parts_doc);parts_stamp.clear();return;}
    const auto stamp=std::to_string(revision)+"/"+localization::catalog().locale+frame_stamp()+"#"+std::to_string(pictures::serial);
    if(parts_doc && parts_stamp==stamp)return;
    parts_stamp=stamp;
    cost.mark(cost.state);
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;
    const auto box=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="",const std::string& extra="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";"+extra+"'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(10.5f,width/std::max(1.f,text_units(text)));};
    // The list rows and their labels share one face, a size under the panels around them.
    const float face=10.5f;const auto lfit=[&](const std::string& text,float width){return std::min(face,fit(text,width));};
    // A plain name cell gives 4 of its units to a margin on its right, so a name that fills its
    // column (and shrinks to it) still parts from the next column, as the original's half-width text did.
    const auto span=[&](const std::string& text,float width,const std::string& cls="",float font=0,float gap=0){
        const bool name=cls.empty();
        return "<span class='fit "+cls+"' style='width:"+px(name?width-4:width)+";"+(name?" margin-right:"+px(4)+";":"")+(font?" font-size:"+px(font)+";":"")+(gap?" margin-left:"+px(gap)+";":"")+"'>"+escape(text)+"</span>";};
    const auto& L=next.at("labels");const auto label_of=[&](const char* key){return L.value(key,std::string());};
    const auto number=[](const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("-----");};
    const auto dashes=[](const std::string& s){return s.empty()?std::string("--------"):s;};
    // The unit's slots as the original prints them: two columns, two rows.
    const auto slot_grid=[&](const json& unit,float top) {
        std::string out;
        const auto& parts=unit.value("parts",json::array());
        for(unsigned n=0;n<parts.size() && n<4;++n)
            out+="<span style='position:absolute; left:"+px(n%2?188:91)+"; top:"+px(top+(n/2)*18)+"; width:"+px(96)+";'>"+escape(dashes(parts[n].value("name",std::string())))+"</span>";
        return out;
    };
    const std::string screen=next.value("screen",std::string());
    std::string body="<div class='im-root' id='parts' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    if(screen=="list") {
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);
        std::string list;
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            list+="<button id='parts:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+
                span(r.value("name",std::string()),126)+span(dashes(r.value("pilot",std::string())),90)+span(label_of("level"),36,"im-dim",lfit(label_of("level"),34))+span(r.contains("level")?number(r.at("level")):std::string(),18,"im-right")+"</button>";
        }
        const auto& sel=rows.empty()?json::object():rows[std::min<unsigned>(cursor,rows.size()-1)];
        const auto page=std::to_string(next.value("page",0u)+1)+"/"+std::to_string(next.value("pages",1u));
        body+=box(21,21,299,219,
            "<div class='im-row' style='height:"+px(22)+"; line-height:"+px(22)+"; border-bottom-width:"+px(line)+"; border-bottom-color:#3a78e0;'>"+span(page,44,"im-right")+"<span style='width:"+px(2)+"; height:100%; border-left-width:"+px(line)+"; border-left-color:#3a78e0; margin-left:"+px(2)+";'></span><span style='width:"+px(228)+"; text-align:center;'>"+escape(label_of("title"))+"</span></div>"
            "<div id='parts-list' style='margin-top:"+px(3)+";'>"+list+"</div>"
            "<div style='position:absolute; left:0; top:"+px(157)+"; width:100%; height:"+px(42)+"; border-top-width:"+px(line)+"; border-top-color:#3a78e0;'>"
                "<span class='im-dim' style='position:absolute; left:"+px(3)+"; top:"+px(4)+"; width:"+px(88)+"; font-size:"+px(lfit(label_of("equipped"),86))+";'>"+escape(label_of("equipped"))+"</span>"+slot_grid(sel,4)+"</div>",
            face,"parts-panel");
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(next.value("pages",1u)>1?"parts_list_hint_pages":"parts_list_hint")+"</div>";
    } else if(screen=="slots") {
        const auto& unit=next.at("unit");const auto& inv=next.at("inventory");const unsigned mode=next.value("mode",0u),cursor=next.value("cursor",0u);
        const auto& parts=unit.value("parts",json::array());
        std::string slots;
        for(unsigned n=0;n<parts.size();++n)
            slots+="<button id='parts-slot:"+std::to_string(n)+"' class='im-row "+(n==cursor?(mode?"dim":"on"):"")+"' style='height:"+px(17)+"; line-height:"+px(17)+"; padding:0 "+px(3)+";'>"+span(dashes(parts[n].value("name",std::string())),136)+"</button>";
        std::string stats;
        for(const auto& s:next.at("stats")) {
            const long long cur=s.value("current",0ll),pre=s.value("preview",0ll);
            stats+="<div class='im-row' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+span(label_of(s.value("key",std::string("hp")).c_str()),44,"im-dim")+span(std::to_string(cur),40,"im-right")+span(label_of("arrow"),14,"im-dim")+
                span(std::to_string(pre),40,std::string("im-right ")+(pre>cur?"im-up":pre<cur?"im-down":""))+"</div>";
        }
        std::string list;
        const auto& rows=inv.at("rows");const unsigned at=inv.value("cursor",0u),page=inv.value("page",0u),pages=inv.value("pages",1u);
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            std::string count;
            if(r.contains("owned"))count=std::to_string(r.value("equipped",0u))+"("+std::to_string(r.value("owned",0u))+")";
            list+="<button id='parts:"+std::to_string(n)+"' class='im-row "+(mode && n==at?"on":"")+"' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+span(r.value("name",std::string()),92,"",0,8)+span(count,30,"im-right")+"</button>";
        }
        const auto arrows="<div class='im-row im-dim' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+span(page>0?label_of("prev"):std::string(),16)+span(std::to_string(page+1)+"/"+std::to_string(pages),96,"",0,0)+span(page+1<pages?label_of("next"):std::string(),16,"im-right")+"</div>";
        std::string description;
        for(const auto& d:next.value("description",json::array()))description+="<div style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(4)+";'>"+escape(d.get<std::string>())+"</div>";
        const auto page_text=std::to_string(page+1)+"/"+std::to_string(pages);
        body+=box(21,21,163,43,"<div class='im-row' style='height:"+px(22)+"; line-height:"+px(22)+";'>"+span(page_text,44,"im-right")+"<span style='width:"+px(2)+"; height:100%; border-left-width:"+px(line)+"; border-left-color:#3a78e0; margin-left:"+px(2)+";'></span><span style='width:"+px(90)+"; text-align:center; font-size:"+px(fit(label_of("select_title"),88))+";'>"+escape(label_of("select_title"))+"</span></div>",10.f,"parts-title")+
            box(21,43,163,113,"<div id='parts-slots' style='margin-top:"+px(1)+";'>"+slots+"</div>",10.5f,"parts-slot-panel")+
            box(21,113,163,219,"<div style='margin-top:"+px(5)+";'>"+stats+"</div>",10.f,"parts-stats")+
            box(163,21,299,43,"<div style='padding:0 "+px(4)+"; line-height:"+px(22)+"; font-size:"+px(fit(unit.value("name",std::string()),128))+";'>"+escape(unit.value("name",std::string()))+"</div>",10.5f,"parts-unit")+
            box(163,43,299,160,arrows+"<div id='parts-inventory'>"+list+"</div>",10.f,"parts-inventory-panel")+
            box(163,160,299,219,"<div style='margin-top:"+px(4)+";'>"+description+"</div>",9.5f,"parts-description");
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(mode?"parts_inventory_hint":"parts_slots_hint")+"</div>";
    } else if(screen=="holders") {
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);
        // The panel holds nine rows, as many copies as the original could own; with the
        // parts cheat at 15 the list scrolls to keep the cursor in view.
        constexpr unsigned shown=9;
        const unsigned count=unsigned(rows.size());
        if(cursor<parts_holders_first)parts_holders_first=cursor;
        if(cursor>=parts_holders_first+shown)parts_holders_first=cursor-shown+1;
        parts_holders_first=count>shown?std::min(parts_holders_first,count-shown):0;
        std::string list;
        for(unsigned n=parts_holders_first;n<count && n<parts_holders_first+shown;++n) {
            const auto& r=rows[n];
            const bool free=r.value("free",false);
            list+="<button id='parts:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(17)+"; line-height:"+px(17)+"; padding:0 "+px(3)+";'>"+
                span(next.at("part").value("name",std::string()),96)+span(free?label("parts_free"):r.value("name",std::string()),110,free?"im-dim":"")+span(free?"--------":dashes(r.value("pilot",std::string())),64)+"</button>";
        }
        body+=box(21,21,299,219,
            "<div style='position:absolute; left:0; top:0; width:100%; height:"+px(42)+"; border-bottom-width:"+px(line)+"; border-bottom-color:#3a78e0;'>"
                "<span class='im-dim' style='position:absolute; left:"+px(3)+"; top:"+px(3)+"; width:"+px(88)+"; font-size:"+px(lfit(label_of("equipped"),86))+";'>"+escape(label_of("equipped"))+"</span>"+slot_grid(next.at("unit"),3)+"</div>"
            "<div id='parts-holders' style='margin-top:"+px(43)+";'>"+list+"</div>"+
            // A thin bar on the right edge of the rows when they scroll.
            (count>shown?"<div style='position:absolute; right:"+px(1)+"; top:"+px(43+17.f*shown*parts_holders_first/count)+"; width:"+px(2)+"; height:"+px(17.f*shown*shown/count)+"; background-color:#3a78e0;'></div>":std::string()),face,"parts-panel");
        body+="<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label("parts_holders_hint")+"</div>";
    }
    body+="</div>";
    cost.mark(cost.build);refresh(parts_doc,body,true);cost.mark(cost.refreshed);parts_doc->SetClass("modal",false);
}

// のりかえ (swap_page.cpp): the pilot / fairy lists (layouts 0x6F / 0x88), the target
// lists with the pilot header (0x7C / 0x89, with the 乗せますか window 0x8A) and the
// confirm page (0x7D), on the original rectangles.
void swap_sync() {
    SyncCost cost{"swap"};
    const auto [shared,revision]=swap_page::shared_state();const json& next=*shared;
    if(revision!=swap_seen){swap_request=next;swap_seen=revision;}
    if(!next.value("visible",false)){document_close(swap_doc);swap_stamp.clear();return;}
    const auto stamp=std::to_string(revision)+"/"+localization::catalog().locale+frame_stamp()+std::to_string(hd_portraits())+"#"+std::to_string(pictures::serial);
    if(swap_doc && swap_stamp==stamp)return;
    swap_stamp=stamp;
    cost.mark(cost.state);
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;
    const auto box=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="",const std::string& extra="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";"+extra+"'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(10.5f,width/std::max(1.f,text_units(text)));};
    // The list rows and their labels share one face, a size under the panels around them.
    const float face=10.5f;const auto lfit=[&](const std::string& text,float width){return std::min(face,fit(text,width));};
    // A plain name cell gives 4 of its units to a margin on its right, so a name that fills its
    // column (and shrinks to it) still parts from the next column, as the original's half-width text did.
    const auto span=[&](const std::string& text,float width,const std::string& cls="",float font=0,float gap=0){
        const bool name=cls.empty();
        return "<span class='fit "+cls+"' style='width:"+px(name?width-4:width)+";"+(name?" margin-right:"+px(4)+";":"")+(font?" font-size:"+px(font)+";":"")+(gap?" margin-left:"+px(gap)+";":"")+"'>"+escape(text)+"</span>";};
    const auto at=[&](float x,float y,const std::string& content,const std::string& cls="",float font=0,float width=0){return "<div class='"+cls+"' style='position:absolute; left:"+px(x)+"; top:"+px(y)+";"+(width?" width:"+px(width)+";":"")+(font?" font-size:"+px(font)+";":"")+" line-height:"+px(16)+"; white-space:nowrap;'>"+content+"</div>";};
    const auto& L=next.at("labels");const auto label_of=[&](const char* key){return L.value(key,std::string());};
    const auto dim=[&](const char* key){return "<span class='im-dim'>"+escape(label_of(key))+"</span>";};
    const auto number=[](const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("--");};
    const auto dashes=[](const std::string& s){return s.empty()?std::string("--------"):s;};
    const auto hint=[&](const char* key){return "<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(key)+"</div>";};
    const auto art_img=[&](const json& owner,float size){
        if(!owner.contains("art") || !owner.at("art").contains("path"))return std::string();
        const float w=owner.at("art").value("width",96.f),h=owner.at("art").value("height",96.f),scale=std::min(size/w,size/h);
        return picture_or_gap(image_async(portrait_path(owner.at("art")),int(w*scale*u+.5f)),"width:"+px(w*scale)+"; height:"+px(h*scale)+"; margin:auto;");
    };
    const auto yes_no=[&](const std::string& prefix,unsigned cursor,float x0,float y0,float x1,float y1,float row){
        return box(x0,y0,x1,y1,"<button id='"+prefix+"-yes' class='"+(cursor==0?"on":"")+"' style='height:"+px(row)+"; line-height:"+px(row)+"; padding:0 "+px(2)+";'>"+escape(label_of("yes"))+"</button><button id='"+prefix+"-no' class='"+(cursor==1?"on":"")+"' style='height:"+px(row)+"; line-height:"+px(row)+"; padding:0 "+px(2)+";'>"+escape(label_of("no"))+"</button>",8.f,prefix+"-choice");
    };
    const std::string screen=next.value("screen",std::string());
    std::string body="<div class='im-root' id='swap' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    if(screen=="pilots" || screen=="fairies") {
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);
        std::string list;
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            list+="<button id='swap:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+
                span(r.value("name",std::string()),70)+span(dashes(r.value("unit",std::string())),150)+span(label_of("level"),34,"im-dim",lfit(label_of("level"),32))+span(number(r.value("level",json())),16,"im-right")+"</button>";
        }
        const auto page=std::to_string(next.value("page",0u)+1)+"/"+std::to_string(next.value("pages",1u));
        const auto& sub=next.value("sub",json::object());
        const char* sub_key=screen=="pilots"?"sub":"fairy";
        body+=box(21,21,299,219,
            "<div class='im-row' style='height:"+px(22)+"; line-height:"+px(22)+"; border-bottom-width:"+px(line)+"; border-bottom-color:#3a78e0;'>"+span(page,44,"im-right")+"<span style='width:"+px(2)+"; height:100%; border-left-width:"+px(line)+"; border-left-color:#3a78e0; margin-left:"+px(2)+";'></span><span style='width:"+px(228)+"; text-align:center;'>"+escape(label_of("title"))+"</span></div>"
            "<div id='swap-list' style='margin-top:"+px(3)+";'>"+list+"</div>"
            "<div class='im-row' style='position:absolute; left:0; top:"+px(175)+"; width:100%; box-sizing:border-box; height:"+px(22)+"; line-height:"+px(22)+"; padding:0 "+px(3)+"; border-top-width:"+px(line)+"; border-top-color:#3a78e0;'>"+
                span(label_of(sub_key),40,"im-dim",lfit(label_of(sub_key),38))+span(dashes(sub.value("name",std::string())),150)+span(label_of("level"),34,"im-dim",lfit(label_of("level"),32))+span(sub.contains("level")?number(sub.at("level")):std::string("--"),16,"im-right")+"</div>",
            face,"swap-panel");
        body+=hint("swap_list_hint");
    } else if(screen=="targets" || screen=="fairy_targets") {
        const bool fairy=screen=="fairy_targets";
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);const auto& p=next.at("pilot");const auto& sub=next.value("sub",json::object());
        std::string list;
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            list+="<button id='swap:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+
                (fairy?span(r.value("name",std::string()),128)+span(dashes(r.value("unit",std::string())),96)+span(label_of("level"),34,"im-dim",lfit(label_of("level"),32))+span(number(r.value("level",json())),16,"im-right")
                      :span(r.value("name",std::string()),128)+span(dashes(r.value("pilot",std::string())),80)+span(label_of("hp"),24,"im-dim")+span(number(r.value("hp",json())),40,"im-right"))+"</button>";
        }
        const auto page=std::to_string(next.value("page",0u)+1)+"/"+std::to_string(next.value("pages",1u));
        body+=box(18,10,299,219,
            "<div style='position:absolute; left:0; top:0; width:"+px(96)+"; height:"+px(94)+"; display:flex; align-items:center; justify-content:center;'>"+art_img(p,88)+"</div>"+
            at(94,4,escape(page),"im-right",10,40)+at(190,4,"<span class='im-dim'>"+escape(label_of("title"))+"</span>","",11)+
            at(98,32,escape(p.value("full_name",std::string())),"",fit(p.value("full_name",std::string()),120),120)+at(230,32,dim("level"))+at(262,32,number(p.value("level",json())),"im-right",0,20)+
            at(98,52,dim(fairy?"fairy":"sub"))+at(134,52,dashes(sub.value("name",std::string())),"",0,96)+at(230,52,dim("level"))+at(262,52,sub.contains("level")?number(sub.at("level")):std::string("--"),"im-right",0,20)+
            "<div style='position:absolute; left:0; top:"+px(94)+"; width:100%; border-top-width:"+px(line)+"; border-top-color:#3a78e0;'></div>"
            "<div id='swap-list' style='position:absolute; left:0; top:"+px(95)+"; width:100%;'>"+list+"</div>",face,"swap-panel");
        if(fairy && next.value("mode",0u)) {
            const auto& target_row=rows.empty()?json::object():rows[std::min<unsigned>(cursor,rows.size()-1)];
            body+="<div class='im-shade'></div>"+box(53,101,267,139,"<div style='padding:"+px(3)+" "+px(4)+";'>"+escape(target_row.value("name",std::string()))+escape(label_of("board"))+"<br/>"+escape(label_of("ask"))+"</div>",10.f,"swap-window")+
                yes_no("swap",next.value("window_cursor",0u),221,122,251,163,20);
            body+=hint("swap_confirm_hint");
        } else body+=hint("swap_list_hint");
    } else if(screen=="confirm") {
        // Layout 0x7D as the original boxes it: portrait with the name, レベル and HP,
        // the fairy line, the two notes, the 限界／回避／命中 rows, the machine with its
        // name, the question with はい／いいえ, and the combined terrain ranks.
        const auto& p=next.at("pilot");const auto& from=next.value("from",json::object());const auto& to=next.at("to");const unsigned cursor=next.value("cursor",0u);
        const auto& evade=next.at("evade");const auto& hit=next.at("hit");
        const auto plus=[&](const json& s){return number(s.value("value",json()))+"+"+std::to_string(s.value("after",0)-s.value("value",0));};
        const std::string terrain=next.value("terrain",std::string("----"));
        const auto& sub=from.value("sub",json::object());
        body+=box(18,10,110,101,"<div style='position:absolute; left:0; top:0; width:100%; height:"+px(72)+"; display:flex; align-items:center; justify-content:center;'>"+art_img(p,70)+"</div>"+at(0,74,escape(p.value("name",std::string())),"im-center",fit(p.value("name",std::string()),86),90),10.f,"swap-portrait")+
            box(111,10,175,35,"<div class='im-row' style='height:"+px(24)+"; line-height:"+px(24)+"; padding:0 "+px(3)+";'>"+span(label_of("level"),34,"im-dim")+span(number(p.value("level",json())),22,"im-right")+"</div>",10.f,"swap-level")+
            box(111,36,175,58,"<div class='im-row' style='height:"+px(21)+"; line-height:"+px(21)+"; padding:0 "+px(3)+";'>"+span(label_of("hp"),20,"im-dim")+span(number(to.value("hp",json())),36,"im-right")+"</div>",10.f,"swap-hp")+
            box(18,102,175,122,"<div class='im-row' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(3)+";'>"+span(label_of("sub"),34,"im-dim")+span(dashes(sub.value("name",std::string())),112)+"</div>",10.f,"swap-fairy")+
            box(18,123,175,162,"<div style='padding:"+px(3)+" "+px(3)+"; line-height:"+px(16)+";' class='im-dim'>"+escape(label_of("current"))+"<br/>"+escape(label_of("after"))+"</div>",fit(label_of("after"),150),"swap-notes")+
            box(18,163,175,219,"<div class='im-row' style='height:"+px(17)+"; line-height:"+px(17)+"; padding:0 "+px(3)+";'>"+span(label_of("limit"),34,"im-dim")+span(number(to.value("limit",json())),40,"im-right")+"</div>"
                "<div class='im-row' style='height:"+px(17)+"; line-height:"+px(17)+"; padding:0 "+px(3)+";'>"+span(label_of("evade"),34,"im-dim")+span(plus(evade),60,evade.value("over",false)?"im-right im-down":"im-right")+span("("+std::to_string(evade.value("now",0))+")",50,"im-right im-dim")+"</div>"
                "<div class='im-row' style='height:"+px(17)+"; line-height:"+px(17)+"; padding:0 "+px(3)+";'>"+span(label_of("hit"),34,"im-dim")+span(plus(hit),60,hit.value("over",false)?"im-right im-down":"im-right")+span("("+std::to_string(hit.value("now",0))+")",50,"im-right im-dim")+"</div>",10.f,"swap-stats")+
            box(176,8,302,132,"<div style='position:absolute; left:0; top:0; width:100%; height:"+px(108)+"; display:flex; align-items:center; justify-content:center;'>"+art_img(to,original_side(to,104))+"</div>"+at(0,108,escape(to.value("name",std::string())),"im-center",fit(to.value("name",std::string()),120),126),10.f,"swap-art",std::string("background-color:")+kLinesPanel+";")+
            box(176,133,258,219,"<div style='padding:"+px(2)+" "+px(3)+"; line-height:"+px(15)+";'>"+escape(label_of("board"))+"<br/>"+escape(label_of("ask"))+"</div>",fit(label_of("board"),78),"swap-question")+
            yes_no("swap",cursor,215,168,250,206,18)+
            box(259,133,302,219,at(3,3,"<span class='im-dim'>"+escape(label_of("terrain"))+"</span>","",fit(label_of("terrain"),38))+at(3,20,dim("air"))+at(26,20,terrain.substr(0,1))+at(3,36,dim("land"))+at(26,36,terrain.substr(1,1))+
                at(3,52,dim("sea"))+at(26,52,terrain.substr(2,1))+at(3,68,dim("space"))+at(26,68,terrain.substr(3,1)),10.f,"swap-terrain");
        body+=hint("swap_confirm_hint");
    }
    body+="</div>";
    cost.mark(cost.build);refresh(swap_doc,body,true);cost.mark(cost.refreshed);swap_doc->SetClass("modal",false);
}

// データセーブ (save_page.cpp): the medium choice (layout 0x6A with the 0x72 pause box)
// and the two-slot page (0x73) with the overwrite window (0x74) and the Controller Pak
// message box (0x8C), at the original positions. With extended slots the list runs on
// in pages of two; page 1 is the cartridge's own slots.
void save_sync() {
    SyncCost cost{"save"};
    const auto [shared,revision]=save_page::shared_state();const json& next=*shared;
    if(revision!=save_seen){save_request=next;save_seen=revision;}
    if(!next.value("visible",false)){document_close(save_doc);save_stamp.clear();return;}
    // The pictures' arrival too (image_async): a slot's portrait comes after the page is made.
    const auto stamp=std::to_string(revision)+"/"+localization::catalog().locale+frame_stamp()+std::to_string(hd_portraits())+"#"+std::to_string(pictures::serial);
    if(save_doc && save_stamp==stamp)return;
    save_stamp=stamp;
    cost.mark(cost.state);
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;
    const auto box=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="",const std::string& extra="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";"+extra+"'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(10.5f,width/std::max(1.f,text_units(text)));};
    // A plain name cell gives 4 of its units to a margin on its right, so a name that fills its
    // column (and shrinks to it) still parts from the next column, as the original's half-width text did.
    const auto span=[&](const std::string& text,float width,const std::string& cls="",float font=0,float gap=0){
        const bool name=cls.empty();
        return "<span class='fit "+cls+"' style='width:"+px(name?width-4:width)+";"+(name?" margin-right:"+px(4)+";":"")+(font?" font-size:"+px(font)+";":"")+(gap?" margin-left:"+px(gap)+";":"")+"'>"+escape(text)+"</span>";};
    const auto at=[&](float x,float y,const std::string& content,const std::string& cls="",float font=0,float width=0){return "<div class='"+cls+"' style='position:absolute; left:"+px(x)+"; top:"+px(y)+";"+(width?" width:"+px(width)+";":"")+(font?" font-size:"+px(font)+";":"")+" line-height:"+px(16)+"; white-space:nowrap;'>"+content+"</div>";};
    const auto& L=next.at("labels");const auto label_of=[&](const char* key){return L.value(key,std::string());};
    const auto number=[](const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("--");};
    const auto hint=[&](const char* key){return "<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(key)+"</div>";};
    const auto art_img=[&](const json& owner,float size){
        if(!owner.contains("art") || !owner.at("art").contains("path"))return std::string();
        const float w=owner.at("art").value("width",96.f),h=owner.at("art").value("height",96.f),scale=std::min(size/w,size/h);
        return picture_or_gap(image_async(portrait_path(owner.at("art")),int(w*scale*u+.5f)),"width:"+px(w*scale)+"; height:"+px(h*scale)+"; margin:auto;");
    };
    const auto yes_no=[&](unsigned cursor,float x0,float y0,float x1,float y1,float row){
        return box(x0,y0,x1,y1,std::string("<button id='save-yes' class='")+(cursor==0?"on":"")+"' style='height:"+px(row)+"; line-height:"+px(row)+"; padding:0 "+px(2)+";'>"+escape(label_of("yes"))+"</button><button id='save-no' class='"+(cursor==1?"on":"")+"' style='height:"+px(row)+"; line-height:"+px(row)+"; padding:0 "+px(2)+";'>"+escape(label_of("no"))+"</button>",8.f,"save-choice");
    };
    const auto multiline=[&](const std::string& text){std::string out;for(const char c:text)out+=c=='\n'?std::string("<br/>"):escape(std::string(1,c));return out;};
    const std::string screen=next.value("screen",std::string());
    const std::string media[2]={label_of("rom"),label_of("pak")};
    std::string body="<div class='im-root' id='save' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    if(screen=="choice") {
        const unsigned cursor=next.value("cursor",0u);
        std::string items;
        for(unsigned n=0;n<2;++n)
            items+="<button id='save:"+std::to_string(n)+"' class='im-center "+(n==cursor?"on":"")+"' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(2)+"; text-align:center;'>"+escape(media[n])+"</button>";
        body+=box(117,61,203,99,items,std::min(fit(media[0],80),fit(media[1],80)),"save-media");
        // The original draws the medium and the sentence as two labels; Chinese runs them together.
        const std::string message=media[cursor]+(localization::catalog().locale.starts_with("zh")?"":" ")+label_of("save_to");
        body+=box(85,125,235,147,at(0,3,escape(message),"im-center",fit(message,146),150),10.f,"save-message");
        if(next.value("waiting",false))
            body+=box(101,109,219,131,at(0,3,escape(label_of("checking")),"im-center",fit(label_of("checking"),114),118),10.f,"save-checking");
        body+=hint(next.value("waiting",false)?"save_message_hint":"save_choice_hint");
    } else if(screen=="slots") {
        const unsigned cursor=next.value("cursor",0u),mode=next.value("mode",0u),medium=next.value("medium",0u);
        body+=box(117,21,203,43,at(0,3,escape(media[medium]),"im-center",fit(media[medium],80),86),10.f,"save-title");
        const auto& slots=next.at("slots");
        const unsigned count=next.value("count",2u),page=next.value("page",0u),pages=next.value("pages",1u);
        if(count>2) {
            const std::string cartridge=localization::catalog().ui("save_cartridge"),number=std::to_string(page+1)+" / "+std::to_string(pages);
            if(page==0)body+=at(21,50,escape(cartridge),"im-dim",fit(cartridge,80));
            body+=at(239,50,"&lt; "+escape(number)+" &gt;","im-right im-dim",0,60);
        }
        for(unsigned n=0;n<slots.size();++n) {
            const auto& s=slots[n];const float y0=69+80*n;const bool used=s.value("used",false);
            const unsigned index=s.value("index",n),slot=s.value("number",n+1);
            const std::string kind=s.value("kind",std::string("slot"));
            // An autosave is named by when it was made; a slot 3+ may carry the player's note.
            const std::string name=kind=="slot"?label_of("slot")+std::to_string(slot):localization::catalog().ui(kind=="turn"?"save_auto_turn":"save_auto");
            std::string time=s.value("time",std::string());
            if(time.size()>=16)time=time.substr(5,2)+"/"+time.substr(8,2)+" "+time.substr(11,5);
            body+=box(21,y0,87,y0+70,"<div style='position:absolute; left:0; top:0; width:100%; height:"+px(70)+"; display:flex; align-items:center; justify-content:center;'>"+(used?art_img(s,64):std::string())+"</div>",10.f,"save-face:"+std::to_string(index));
            std::string rows="<button id='save:"+std::to_string(index)+"' class='im-row "+(index==cursor?"on":"")+"' style='height:"+px(19)+"; line-height:"+px(19)+"; padding:0 "+px(2)+";'>"+
                span(name,68,"",fit(name,66))+
                (used?span(s.value("name",std::string()),90,"",fit(s.value("name",std::string()),86))+
                    // A turn autosave's record does not say the protagonist's level.
                    (kind=="turn"?std::string():span(label_of("level"),34,"im-dim",fit(label_of("level"),32))+span(number(s.value("level",json())),14,"im-right")):std::string())+"</button>";
            if(used && kind=="turn") {
                // A turn autosave: the map in progress, its turn, the funds.
                auto turn=localization::catalog().ui("save_turn");
                if(const auto at=turn.find("{n}");at!=std::string::npos)turn.replace(at,3,number(s.value("map_turn",json())));
                rows+=at(3,20,escape(turn),"",fit(turn,60))+at(110,20,escape(time),"im-right im-dim",0,96)+
                    at(2,37,escape(s.value("title",std::string())),"",fit(s.value("title",std::string()),204),204)+
                    at(104,54,escape(label_of("funds")),"im-dim",fit(label_of("funds"),38))+at(144,54,number(s.value("funds",json())),"im-right",0,62);
            } else if(used) {
                // 第  話 carries the number in its blanks, as the original's %2d at x=104.
                std::string episode=label_of("episode");const std::string count=number(s.value("episode",json()));
                if(const auto blank=episode.find("  ");blank!=std::string::npos)episode.replace(blank,2,count.size()>1?count:" "+count);
                else if(const auto one=episode.find(' ');one!=std::string::npos)episode.replace(one,1,count);
                else episode+=count;
                const std::string title=s.value("title",std::string())+" "+label_of("clear");
                if(kind!="slot")rows+=at(70,20,escape(time),"im-right im-dim",fit(time,134),136);
                rows+=at(3,20,"<span class='im-dim'>"+escape(episode.substr(0,episode.find(count)))+"</span>"+escape(count)+"<span class='im-dim'>"+escape(episode.substr(episode.find(count)+count.size()))+"</span>","",fit(episode,60))+
                    at(2,37,escape(title),"",fit(title,204),204)+
                    at(3,54,escape(label_of("turns")),"im-dim",fit(label_of("turns"),54))+at(58,54,number(s.value("turns",json())),"im-right",0,24)+
                    at(104,54,escape(label_of("funds")),"im-dim",fit(label_of("funds"),38))+at(144,54,number(s.value("funds",json())),"im-right",0,62);
            }
            body+=box(87,y0,299,y0+70,rows,10.f,"save-slot:"+std::to_string(index));
        }
        if(mode==1 || mode==3) {
            // 3: deleting a slot 3+ or an autosave, in the overwrite window's place.
            const std::string first=mode==3?localization::catalog().ui("save_delete"):label_of("overwrite");
            body+="<div class='im-shade'></div>"+box(53,101,267,139,at(3,3,escape(first),"",fit(first,208),210)+at(3,19,escape(label_of("ask")),"",fit(label_of("ask"),208),210),10.f,"save-window")+
                yes_no(next.value("window_cursor",0u),221,122,251,163,20);
        } else if(mode==2) {
            // Texts the original placed on one row (status 7 splits lines in two) are joined.
            std::vector<std::pair<int,std::pair<int,std::string>>> rows;
            for(const auto& l:next.value("message",json::array())) {
                auto same=std::find_if(rows.begin(),rows.end(),[&](const auto& r){return r.first==l.value("y",0);});
                if(same==rows.end())rows.push_back({l.value("y",0),{l.value("x",0),l.value("text",std::string())}});
                else same->second.second+=l.value("text",std::string());
            }
            std::string lines;
            for(const auto& [y,row]:rows)
                lines+="<div style='position:absolute; left:"+px(row.first-29)+"; top:"+px(y-77)+"; line-height:"+px(15)+"; white-space:nowrap;'>"+multiline(row.second)+"</div>";
            body+="<div class='im-shade'></div>"+box(29,77,291,179,lines,9.f,"save-pak-message");
        }
        const bool loading=next.value("context",std::string())=="title";
        // R deletes a slot 3+ or an autosave; the hint says so where it can.
        const bool erase=next.value("tools",json::object()).value("delete",false);
        body+=hint(mode==1 || mode==3?"save_confirm_hint":mode==2?"save_message_hint":
                   loading?(erase?"title_load_hint_delete":count>2?"title_load_hint_pages":"title_load_hint"):
                   erase?"save_slots_hint_delete":count>2?"save_slots_hint_pages":"save_slots_hint");
    }
    body+="</div>";
    cost.mark(cost.build);refresh(save_doc,body,true);cost.mark(cost.refreshed);save_doc->SetClass("modal",false);
}

// Title screen pages (title_page.cpp): オプション (layout 0x5A) and the サウンドセレクト /
// カラオケモード song lists (0x5B / 0x61, ten rows with the arrows of 0x5C), at the
// original positions. The ロード screens are the データセーブ page above.
void title_sync() {
    const auto next=title_page::state();title_request=next;
    if(!next.value("visible",false)){document_close(title_doc);title_stamp.clear();return;}
    const auto stamp=next.dump()+localization::catalog().locale+frame_stamp();
    if(title_doc && title_stamp==stamp)return;
    document_close(title_doc);title_stamp=stamp;
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;
    const auto box=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(12.5f,width/std::max(1.f,text_units(text)));};
    const auto at=[&](float x,float y,float w,float h,const std::string& content,const std::string& extra=""){
        return "<div style='position:absolute; left:"+px(x)+"; top:"+px(y)+"; width:"+px(w)+"; height:"+px(h)+"; line-height:"+px(h)+";"+extra+"'>"+content+"</div>";};
    const auto hint=[&](const char* key){return "<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(key)+"</div>";};
    const std::string screen=next.value("screen",std::string()),title=next.value("title",std::string());
    std::string body="<div class='im-root' id='title-page' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    if(screen=="options") {
        body+=box(133,21,187,43,at(0,3,54,16,escape(title),"text-align:center;"),fit(title,50),"tp-title");
        const auto& items=next.at("items");const unsigned cursor=next.value("cursor",0u);
        float font=12.5f;
        // The label and the value have their own cells (62 + 34): each must fit its own.
        for(const auto& item:items)font=std::min(font,item.contains("value")?std::min(fit(item.value("label",std::string()),60),fit(item.value("value",std::string()),33)):fit(item.value("label",std::string()),94));
        std::string rows;
        for(unsigned n=0;n<items.size();++n) {
            const auto& item=items[n];
            rows+="<button id='tp-option:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='position:absolute; left:0; top:"+px(3+16*n)+"; height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(2)+";'>"+
                "<span style='width:"+px(item.contains("value")?62:96)+";'>"+escape(item.value("label",std::string()))+"</span>"+
                (item.contains("value")?"<span class='im-right' style='width:"+px(34)+";'>"+escape(item.value("value",std::string()))+"</span>":std::string())+"</button>";
        }
        body+=box(109,84,213,139,rows,font,"tp-options");
        body+=hint("title_options_hint");
    } else {
        const auto& songs=next.at("songs");const unsigned count=unsigned(songs.size()),current=next.value("current",0u),top=next.value("top",0u),rows=next.value("rows",10u);
        const bool exit=next.value("exit_focus",false);const std::string exit_label=next.value("exit",std::string());
        std::string content="<div style='position:absolute; left:0; top:"+px(22)+"; width:100%; height:"+px(line)+"; background-color:#3a78e0;'></div>"
            "<div style='position:absolute; left:"+px(207)+"; top:0; width:"+px(line)+"; height:"+px(22)+"; background-color:#3a78e0;'></div>"+
            at(20,3,180,16,escape(title),"font-size:"+px(fit(title,178))+";")+
            "<button id='tp-exit' class='"+std::string(exit?"on":"")+"' style='position:absolute; left:"+px(208)+"; top:"+px(3)+"; width:"+px(70)+"; height:"+px(16)+"; line-height:"+px(16)+"; padding:0; text-align:center; font-size:"+px(fit(exit_label,64))+";'>"+escape(exit_label)+"</button>";
        float font=12.5f;
        for(unsigned r=0;r<rows && top+r<count;++r)font=std::min(font,fit(songs[top+r].value("text",std::string()),214));
        for(unsigned r=0;r<rows && top+r<count;++r) {
            const unsigned n=top+r;const auto& song=songs[n];
            content+="<button id='tp-song:"+std::to_string(n)+"' class='"+std::string(n==current && !exit?"on":"")+(song.value("playing",false)?" tp-playing":"")+"' style='position:absolute; left:"+px(1)+"; top:"+px(30+16*r)+"; width:"+px(275)+
                "; height:"+px(16)+"; line-height:"+px(16)+"; padding:0 0 0 "+px(58)+"; font-size:"+px(font)+";'>"+
                (song.value("playing",false)?"<span style='position:absolute; left:"+px(42)+"; top:0; font-size:"+px(7)+";'>&#x25B6;</span>":std::string())+escape(song.value("text",std::string()))+
                // A MOD package's song in this place (music.hpp).
                (song.value("replaced",false)?"<span style='position:absolute; right:"+px(4)+"; top:0; font-size:"+px(7)+"; color:#9be4f7;'>MOD</span>":std::string())+"</button>";
        }
        if(top>0)content+=at(129,22,20,9,"&#x25B2;","text-align:center; color:#e0402a; font-size:"+px(7)+";");
        if(top+rows<count)content+=at(129,189,20,9,"&#x25BC;","text-align:center; color:#e0402a; font-size:"+px(7)+";");
        body+=box(21,21,299,219,content,12.5f,"tp-songs");
        body+=hint(screen=="karaoke"?"title_karaoke_hint":"title_sound_hint");
    }
    body+="</div>";
    title_doc=document(body,true);title_doc->SetClass("modal",false);
}

// ユニット能力／パイロット能力 (ability_page.cpp): the two nine-row lists (layouts
// 0x6D / 0x6E), the unit page (0x79), its weapon list (0x7A) and the pilot page (0x7B).
void ability_sync() {
    SyncCost cost{"ability"};
    const auto [shared,revision]=ability_page::shared_state();const json& next=*shared;
    if(revision!=ability_seen){ability_request=next;ability_seen=revision;}
    if(!next.value("visible",false)){document_close(ability_doc);ability_stamp.clear();return;}
    const auto stamp=std::to_string(revision)+"/"+localization::catalog().locale+frame_stamp()+std::to_string(hd_portraits())+"#"+std::to_string(pictures::serial);
    if(ability_doc && ability_stamp==stamp)return;
    ability_stamp=stamp;
    cost.mark(cost.state);
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;
    const auto box=[&](float x0,float y0,float x1,float y1,const std::string& content,float font,const std::string& id="",const std::string& extra="") {
        return "<div class='im-panel'"+(id.empty()?"":" id='"+id+"'")+" style='left:"+px(x0-line)+"; top:"+px(y0-line)+"; width:"+px(x1-x0+1+2*line)+"; height:"+px(y1-y0+1+2*line)+
            "; border-width:"+px(line)+"; font-size:"+px(font)+"; line-height:"+px(16)+";"+extra+"'>"+content+"</div>";
    };
    const auto fit=[&](const std::string& text,float width){return std::min(10.5f,width/std::max(1.f,text_units(text)));};
    // The list rows and their labels share one face, a size under the panels around them.
    const float face=10.5f;const auto lfit=[&](const std::string& text,float width){return std::min(face,fit(text,width));};
    // A plain name cell gives 4 of its units to a margin on its right, so a name that fills its
    // column (and shrinks to it) still parts from the next column, as the original's half-width text did.
    const auto span=[&](const std::string& text,float width,const std::string& cls="",float font=0,float gap=0){
        const bool name=cls.empty();
        return "<span class='fit "+cls+"' style='width:"+px(name?width-4:width)+";"+(name?" margin-right:"+px(4)+";":"")+(font?" font-size:"+px(font)+";":"")+(gap?" margin-left:"+px(gap)+";":"")+"'>"+escape(text)+"</span>";};
    const auto at=[&](float x,float y,const std::string& content,const std::string& cls="",float font=0,float width=0){return "<div class='"+cls+"' style='position:absolute; left:"+px(x)+"; top:"+px(y)+";"+(width?" width:"+px(width)+";":"")+(font?" font-size:"+px(font)+";":"")+" line-height:"+px(16)+"; white-space:nowrap;'>"+content+"</div>";};
    const auto& L=next.at("labels");const auto label_of=[&](const char* key){return L.value(key,std::string());};
    const auto number=[](const json& v){return v.is_number()?std::to_string(v.get<long long>()):std::string("---");};
    const auto dashes=[](const std::string& s){return s.empty()?std::string("--------"):s;};
    const auto hint=[&](const char* key){return "<div class='im-hint' style='left:0; top:"+px(224)+"; width:"+px(320)+"; font-size:"+px(6.5f)+";'>"+label(key)+"</div>";};
    const auto art_img=[&](const json& owner,float size){
        if(!owner.contains("art") || !owner.at("art").contains("path"))return std::string();
        const float w=owner.at("art").value("width",96.f),h=owner.at("art").value("height",96.f),scale=std::min(size/w,size/h);
        return picture_or_gap(image_async(portrait_path(owner.at("art")),int(w*scale*u+.5f)),"width:"+px(w*scale)+"; height:"+px(h*scale)+"; margin:auto;");
    };
    const std::string screen=next.value("screen",std::string());
    std::string body="<div class='im-root' id='ability' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    if(screen=="units" || screen=="pilots") {
        const bool pilots=screen=="pilots";
        const auto& rows=next.at("rows");const unsigned cursor=next.value("cursor",0u);
        std::string list;
        for(unsigned n=0;n<rows.size();++n) {
            const auto& r=rows[n];
            list+="<button id='ability:"+std::to_string(n)+"' class='im-row "+(n==cursor?"on":"")+"' style='height:"+px(16)+"; line-height:"+px(16)+"; padding:0 "+px(3)+";'>"+
                (pilots?span(r.value("name",std::string()),70)+span(dashes(r.value("unit",std::string())),150)+span(label_of("level"),34,"im-dim",lfit(label_of("level"),32))+span(number(r.value("level",json())),16,"im-right")
                       :span(r.value("name",std::string()),126)+span(dashes(r.value("pilot",std::string())),80)+span(label_of("hp"),24,"im-dim")+span(number(r.value("hp",json())),40,"im-right"))+"</button>";
        }
        const auto page=std::to_string(next.value("page",0u)+1)+"/"+std::to_string(next.value("pages",1u));
        const auto& sub=next.value("sub",json::object());
        body+=box(21,21,299,219,
            "<div class='im-row' style='height:"+px(22)+"; line-height:"+px(22)+"; border-bottom-width:"+px(line)+"; border-bottom-color:#3a78e0;'>"+span(page,44,"im-right")+"<span style='width:"+px(2)+"; height:100%; border-left-width:"+px(line)+"; border-left-color:#3a78e0; margin-left:"+px(2)+";'></span><span style='width:"+px(228)+"; text-align:center;'>"+escape(label_of(pilots?"pilot_list":"unit_list"))+"</span></div>"
            "<div id='ability-list' style='margin-top:"+px(3)+";'>"+list+"</div>"
            "<div class='im-row' style='position:absolute; left:0; top:"+px(175)+"; width:100%; box-sizing:border-box; height:"+px(22)+"; line-height:"+px(22)+"; padding:0 "+px(3)+"; border-top-width:"+px(line)+"; border-top-color:#3a78e0;'>"+
                span(label_of("sub"),40,"im-dim",lfit(label_of("sub"),38))+span(dashes(sub.value("name",std::string())),150)+span(label_of("level"),34,"im-dim",lfit(label_of("level"),32))+span(sub.contains("level")?number(sub.at("level")):std::string("--"),16,"im-right")+"</div>",
            face,"ability-panel");
        body+=hint("ability_list_hint");
    } else if(screen=="unit") {
        const auto& unit=next.at("unit");
        std::string parts;
        for(const auto& p:next.value("parts",json::array()))parts+="<div style='padding:0 "+px(3)+"; line-height:"+px(16)+";'>"+escape(p.get<std::string>())+"</div>";
        std::string types;
        // 陸空 run together as the original's glyphs do; English abbreviations need a separator (Lnd/Air).
        for(const auto& tname:next.value("types",json::array())) {
            const auto name=tname.get<std::string>();
            if(!types.empty() && !name.empty() && uint8_t(name[0])<0x80)types+="/";
            types+=escape(name);
        }
        // Side by side, wrapping, as the original lays them from (25,188): the box holds two
        // lines, and a unit shows up to three (ビルバイン: 変形, 分身, オーラバリア).
        // More than the two lines hold at 10.5 sets them all smaller, rather than losing one.
        std::string abilities;
        const auto& ability_names=next.value("abilities",json::array());
        float ability_units=0;for(const auto& a:ability_names)ability_units+=text_units(a.get<std::string>())+.8f;
        const float ability_font=std::max(7.f,std::min(10.5f,220/std::max(1.f,ability_units)));
        for(const auto& a:ability_names) {
            const auto name=a.get<std::string>();   // one that alone overruns a line (128 less its 8 margin) gets smaller still
            abilities+="<span style='display:inline-block; white-space:nowrap; margin-right:"+px(8*ability_font/10.5f)+"; font-size:"+px(std::min(ability_font,118/std::max(1.f,text_units(name))))+";'>"+escape(name)+"</span> ";
        }
        const long long hp=next.value("hp",0ll),hp_max=std::max(1ll,next.value("hp_max",1ll)),en=next.value("en",0ll),en_max=std::max(1ll,next.value("en_max",1ll));
        const std::string terrain=next.value("terrain",std::string("----"));
        const auto stat=[&](const char* key,const json& v,float y){return at(3,y,"<span class='im-dim'>"+escape(label_of(key))+"</span>")+at(60,y,number(v),"im-right",0,40);};
        body+=box(21,10,175,35,"<div style='padding:0 "+px(8)+"; line-height:"+px(24)+"; font-size:"+px(fit(unit.value("name",std::string()),140))+";'>"+escape(unit.value("name",std::string()))+"</div>",10.f,"ability-name")+
            box(21,36,175,58,"<div class='im-row' style='height:"+px(21)+"; line-height:"+px(21)+"; padding:0 "+px(3)+";'>"+span(label_of("size"),34,"im-dim")+span(next.value("size",std::string()),22)+span(label_of("repair"),48,"im-dim",fit(label_of("repair"),46),4)+span(number(next.value("repair",json())),40,"im-right")+"</div>",10.f,"ability-size")+
            box(21,59,175,131,"<div style='margin-top:"+px(3)+";'>"+parts+"</div>",10.f,"ability-parts")+
            box(21,132,155,163,at(6,2,"<span style='color:#ffd75e;'>"+escape(label_of("hp"))+"</span>","",9)+at(36,2,std::to_string(hp)+"/ "+std::to_string(hp_max),"",10)+
                "<div class='im-bar-back' style='left:"+px(32)+"; top:"+px(15)+"; width:"+px(89)+";'></div><div class='im-bar' style='left:"+px(32)+"; top:"+px(15)+"; width:"+px(89.f*float(hp)/float(hp_max))+";'></div>"+
                at(6,16,"<span style='color:#ffd75e;'>"+escape(label_of("en"))+"</span>","",9)+at(36,16,std::to_string(en)+"/ "+std::to_string(en_max),"",10)+
                "<div class='im-bar-back' style='left:"+px(93)+"; top:"+px(22)+"; width:"+px(28)+";'></div><div class='im-bar' style='left:"+px(93)+"; top:"+px(22)+"; width:"+px(28.f*float(en)/float(en_max))+";'></div>",10.f,"ability-gauges")+
            box(21,164,155,219,at(3,3,"<span class='im-dim'>"+escape(label_of("abilities"))+"</span>","",fit(label_of("abilities"),76))+at(83,3,escape(next.value("shield",std::string())),"",10)+"<div style='margin-top:"+px(22)+"; padding:0 "+px(3)+"; line-height:"+px(16*ability_font/10.5f)+"; white-space:normal;'>"+abilities+"</div>",10.5f,"ability-abilities")+
            box(156,132,259,219,at(3,4,"<span class='im-dim'>"+escape(label_of("type"))+"</span>")+at(60,4,types,"im-right fit",0,40)+stat("move",next.value("move",json()),20)+stat("mobility",next.value("mobility",json()),36)+stat("armor",next.value("armor",json()),52)+stat("limit",next.value("limit",json()),68),10.f,"ability-stats")+
            box(260,132,299,219,at(3,4,"<span class='im-dim'>"+escape(label_of("terrain"))+"</span>","",fit(label_of("terrain"),34))+at(3,20,"<span class='im-dim'>"+escape(label_of("air"))+"</span>")+at(24,20,terrain.substr(0,1))+at(3,36,"<span class='im-dim'>"+escape(label_of("land"))+"</span>")+at(24,36,terrain.substr(1,1))+
                at(3,52,"<span class='im-dim'>"+escape(label_of("sea"))+"</span>")+at(24,52,terrain.substr(2,1))+at(3,68,"<span class='im-dim'>"+escape(label_of("space"))+"</span>")+at(24,68,terrain.substr(3,1)),10.f,"ability-terrain")+
            box(176,8,302,132,art_img(unit,original_side(unit,118)),10.f,"ability-art",std::string("display:flex; align-items:center; justify-content:center; background-color:")+kLinesPanel+";");
        body+=hint("ability_unit_hint");
    } else if(screen=="weapons") {
        const auto page=std::to_string(next.value("page",0u)+1)+"/ "+std::to_string(next.value("pages",1u));
        body+=box(21,21,299,219,weapon_table(next,"ability:",u,line,page),10.5f,"ability-panel","padding:0;");
        body+=hint("ability_weapons_hint");
    } else if(screen=="pilot") {
        // Layout 0x7B: portrait, the hint bar, the name block, six stats, spirits,
        // skills and the terrain grid, on the original rectangles.
        const auto& p=next.at("pilot");const auto& unit=next.value("unit",json::object());const auto& stats=next.at("stats");const auto& over=next.value("over",json::object());
        const bool hidden=p.value("hidden",false);const int mobility=next.value("mobility",-1);
        const auto stat_value=[&](const char* key){return hidden?std::string("---"):number(stats.value(key,json()));};
        const auto plus_value=[&](const char* key){return hidden?std::string("---"):mobility<0?number(stats.value(key,json())):number(stats.value(key,json()))+"+ "+std::to_string(mobility);};
        const auto cls=[&](const char* key){return std::string("im-right ")+(over.value(key,false)?"im-down":"");};
        const float spirit_at[6][2]={{136,144},{192,144},{24,162},{80,162},{136,162},{192,162}},skill_at[3][2]={{96,184},{96,202},{168,202}};
        std::string spirits;
        const auto& sp=next.value("spirits",json::array());
        // Cells 56 apart; the last column has only the 36 left before the frame.
        // Learned by name; learned at a later level dark with that level small and yellow
        // beside it; nothing in the learning table --- (user, 2026-10-17).
        const auto& later=next.value("spirits_later",json::array());
        for(unsigned n=0;n<6;++n) {
            const float x=spirit_at[n][0]-18,y=spirit_at[n][1]-138,w=std::min(54.f,208-x);
            if(n<sp.size())spirits+=at(x,y,escape(sp[n].get<std::string>()),"fit' data-fit-min='0.45",10.5f,w);
            else if(n-sp.size()<later.size()) {
                const auto& l=later[n-sp.size()];
                // The level small and raised right after the name, as on the map's pilot page
                // (enemy_pilot_page.hpp): the name narrows to what the level leaves.
                const std::string name=l.value("name",std::string()),level="Lv"+std::to_string(l.value("level",0));
                const float lw=float(level.size())*4+1,nw=std::min(w-lw-1,text_units(name)*10.5f);
                spirits+=at(x,y,"<span class='im-later'>"+escape(name)+"</span>","fit",10.5f,w-lw-1);
                spirits+=at(x+nw+1,y-4,level,"im-level",6.5f,lw);
            } else spirits+=at(x,y,"---","fit",10.5f,w);
        }
        std::string skills;
        const auto& sk=next.value("skills",json::array());
        // Three slots as the original (no pilot has more): one wide line, then two halves.
        const float skill_w[3]={130,70,58};
        for(unsigned n=0;n<sk.size() && n<3;++n)skills+=at(skill_at[n][0]-18,skill_at[n][1]-178,escape(sk[n].get<std::string>()),"fit",10.5f,skill_w[n]);
        const std::string terrain=next.value("terrain",std::string("----"));
        const auto dim=[&](const char* key){return "<span class='im-dim'>"+escape(label_of(key))+"</span>";};
        body+=box(18,10,110,101,art_img(p,88),10.f,"ability-art","display:flex; align-items:center; justify-content:center;")+
            box(111,10,299,35,"<div style='padding:0 "+px(6)+"; line-height:"+px(24)+"; text-align:right; font-size:"+px(fit(label_of("pilot"),176))+";' class='im-dim'>"+escape(label_of("pilot"))+"</div>",10.f,"ability-title")+
            box(111,36,299,101,at(9,4,escape(p.value("full_name",std::string())),"",fit(p.value("full_name",std::string()),170))+
                at(17,28,dim("morale"),"fit",10,27)+at(46,28,number(next.value("morale",json())),"im-right",10.5f,28)+at(81,28,dim("level"),"fit",10,22)+at(100,28,number(p.value("level",json())),"im-right",10.5f,16)+
                // The 二回行動 crown right after the level, as the map's unit window puts it
                // (user, 2026-10-30); NEXT moves 4 right to leave it the 14 it needs.
                (p.value("double_move",false)?at(117,28,double_move_crown(next.value("icons",json::object()),u),"",0,14):std::string())+
                at(133,28,dim("next"),"fit",10,22)+at(156,28,next.contains("next")?number(next.at("next")):std::string("---"),"im-right",10.5f,30)+
                // SP's value moves left to leave the row's right end to the kills, which
                // the original page does not show (user, 2026-10-19).
                at(17,46,dim("sp"),"",10)+at(80,46,number(next.value("sp",json()))+"/ "+number(next.value("sp_max",json())),"im-right",10.5f,44)+
                at(128,46,"<span class='im-dim'>"+label("ability_kills")+"</span>","fit",10,32)+at(162,46,number(next.value("kills",json())),"im-right",10.5f,22),10.f,"ability-name")+
            box(18,102,299,137,at(6,4,dim("melee"),"fit",10,46)+at(40,4,stat_value("melee"),"im-right",0,32)+at(94,4,dim("evade"),"fit",10,58)+at(126,4,plus_value("evade"),cls("evade"),0,70)+at(214,4,dim("reaction"),"fit",10,46)+at(248,4,stat_value("reaction"),"im-right",0,32)+
                at(6,20,dim("ranged"),"fit",10,46)+at(40,20,stat_value("ranged"),"im-right",0,32)+at(94,20,dim("hit"),"fit",10,58)+at(126,20,plus_value("hit"),cls("hit"),0,70)+at(214,20,dim("skill"),"fit",10,46)+at(248,20,stat_value("skill"),"im-right",0,32),10.f,"ability-stats")+
            box(18,138,230,177,at(6,6,dim("spirits"),"",fit(label_of("spirits"),86))+spirits,10.f,"ability-spirits")+
            box(18,178,230,219,at(6,6,dim("skills"),"",fit(label_of("skills"),70))+skills,10.f,"ability-skills")+
            box(231,138,299,167,"<div style='text-align:center; line-height:"+px(28)+";' class='im-dim'>"+escape(label_of("terrain"))+"</div>",10.f,"ability-terrain-title")+
            // Each cell is 33 wide: the label shrinks to the 17 in front of the rank ("Lnd A").
            box(231,168,264,193,at(3,4,dim("air"),"",std::min(10.f,17.f/text_units(label_of("air"))))+at(22,4,terrain.substr(0,1)),10.f)+
            box(265,168,299,193,at(3,4,dim("land"),"",std::min(10.f,17.f/text_units(label_of("land"))))+at(22,4,terrain.substr(1,1)),10.f)+
            box(231,194,264,219,at(3,4,dim("sea"),"",std::min(10.f,17.f/text_units(label_of("sea"))))+at(22,4,terrain.substr(2,1)),10.f)+
            box(265,194,299,219,at(3,4,dim("space"),"",std::min(10.f,17.f/text_units(label_of("space"))))+at(22,4,terrain.substr(3,1)),10.f);
        body+=hint("ability_pilot_hint");
    }
    body+="</div>";
    cost.mark(cost.build);refresh(ability_doc,body,true);cost.mark(cost.refreshed);ability_doc->SetClass("modal",false);
}
void mini_sync() {
    // Off the title menu and with no stage being entered there is nothing to show: no snapshot
    // (a JSON object, with a campaign's every stage) on those frames.
    if(intro::title_major()!=3 && !mini_stage::armed()){document_close(mini_doc);mini_stamp.clear();return;}
    const auto state=mini_stage::snapshot();
    const bool entering=state.value("entering",false);
    const bool available=state.value("available",false) && !state.value("applied",0u) && intro::title_major()==3;
    if(!entering && !available){document_close(mini_doc);mini_stamp.clear();return;}
    const bool touch=touch_active();
    const auto stamp=state.dump()+localization::catalog().locale+(touch?"t":"");
    if(mini_doc && stamp==mini_stamp)return;
    document_close(mini_doc);mini_stamp=stamp;
    // Only this box takes the pointer while the entry waits: the page beneath stays open to
    // clicks, such as the title's DLC and settings entries. Entering covers the screen.
    // Bottom left, across from the Library and MOD entries (home_sync), clear of the ring's
    // START below the logo; with touch controls the window's corner is the stick's, so the
    // box keeps to the title picture's, as the entries do.
    std::string left="24dp";
    if(touch) {
        const float pw=frame::width(pixels_w,pixels_h)*frame::scale(pixels_w,pixels_h);
        left=std::to_string(int((pixels_w-pw)/2+pw*.06f))+"px";
    }
    std::string body="<div style='position:absolute; bottom:32dp; left:"+left+"; text-align:left; pointer-events:auto;'>";
    // A campaign (DLC) starts from here: its name, not a mini stage's file name.
    const auto info=campaign::info();
    body+=entering?"<h2>"+label("mini_entering")+"</h2>":button("mini-enter",label(info?"dlc_start":"mini_enter"));
    body+="<p>"+escape(info?campaign_library::text(info->name,localization::catalog().locale):state.value("name",std::string{}))+"</p></div>";
    mini_doc=document(body,entering,true);
}
// PRESS START and the ring menu (title 主状態 2 and 3): the settings window's entry, for
// players with no menu bar. A controller shows the View button; a tap or click opens it.
// Beside it, the additional scenarios (DLC): installed campaigns in the main game, the
// way back to it in a campaign (campaign_library.hpp).
bool touch_active();
void home_sync() {
    const bool settings_entry=pad_mode || !app_menu::available();
    // Not while the opening's works fly past or the logo comes in, nor in a demo, nor once a
    // Battle Viewer battle is under way: the title is still waiting while the screen goes
    // black, and the corner stayed on it for half a second (Seeker, 2026-11-20).
    if(!intro::title_waiting() || settings_open || battle_viewer::busy()){document_close(home_doc);document_close(home_chrome_doc);home_stamp.clear();return;}
    // An HD pack with pictures missing plays with the game's own in their place: said once a run.
    static bool told_incomplete=false;
    if(const auto s=update::status("en");s.hd.missing && !told_incomplete) {
        told_incomplete=true;
        auto text=localization::catalog().ui("update_notice_hd_incomplete");
        if(const auto at=text.find("{count}");at!=std::string::npos)text.replace(at,7,std::to_string(s.hd.missing));
        notices::post("update",text);
    }
    // With touch controls the settings are a touch button along the top; the corner stays.
    const bool touch=touch_active();
    // The catalog's revision too: a text update or F5 changes labels within a language.
    const auto stamp=localization::catalog().locale+localization::catalog().revision+(pad_mode && !touch?"+pad":"")+(settings_entry && !touch?"s":"")+(touch?"t":"")+frame_stamp()+
        (update::status("en").state==update::State::Available && !launcher_env::active()?"u"+update::status("en").latest.version:std::string())+
        (update::status("en").hd.available?"h"+update::status("en").hd.latest:std::string());
    if((home_doc || home_chrome_doc) && stamp==home_stamp)return;
    document_close(home_doc);document_close(home_chrome_doc);home_stamp=stamp;
    // With touch controls the corner below is the stick's: a newer release (or HD pack) is
    // told once a run as a notice instead, pointing at the About page.
    if(touch) {
        static std::string told;
        const auto s=update::status(update::site_language(localization::catalog().locale));
        const auto news=s.state==update::State::Available && !launcher_env::active()?"u"+s.latest.version:s.hd.available?"h"+s.hd.latest:std::string();
        if(!news.empty() && news!=told) {
            told=news;
            auto text=localization::catalog().ui(news[0]=='u'?"update_notice":"update_notice_hd");
            if(const auto at=text.find("{version}");at!=std::string::npos)text.replace(at,9,news.substr(1));
            notices::post("update",text);
        }
    }
    // Library and MOD bottom right, lettered like the ring (menu_style: 14 game pixels, a
    // 1-pixel outline, a 0.8-pixel shadow); the settings entry top left.
    const float u=frame::scale(pixels_w,pixels_h);
    const auto px=[&](float v){return std::to_string(std::max(1,int(v*u+0.5f)))+"px";};
    const auto lettered=[&](const char* id,const char* key) {
        return "<button id='"+std::string(id)+"' class='home-mod' style='font-size:"+px(14)+"; font-effect:outline("+px(1)+" #0a0d17), shadow("+
            px(.8f)+" "+px(.8f)+" #00000073);'>"+label(key)+"</button>";
    };
    // The lettering belongs to the title picture: its corner is the picture's, so a 4:3
    // picture keeps it inside (under a bezel's frame otherwise), and a filter reaches it.
    const float pw=frame::width(pixels_w,pixels_h)*u,ph=frame::kHeight*u;
    // Inside the page's border (document()), which already keeps a 4:3 picture's bars out.
    const auto corner="right:"+std::to_string(int((pixels_w-pw)/2-page_area().x+pw*.06f))+"px; bottom:"+std::to_string(int((pixels_h-ph)/2-page_area().y+ph*.06f))+"px;";
    home_doc=document("<div class='home-corner' style='"+corner+"'>"+lettered("library-open","library_open")+lettered("viewer-open","viewer_open")+(mod_entry_shown()?lettered("mod-open","mod_open"):std::string())+"</div>",false);
    std::string chrome="<div class='home-version'>v"+escape(SRW64_VERSION)+"</div>";
    if(settings_entry && !touch)chrome+="<button id='settings-open' class='home-entry'>"+label("settings_open")+"</button>";
    // A newer release, found by the update check: a word in the corner that opens the About page.
    // A newer HD pack says so in the same place when the program itself is current. RecompLauncher
    // updates the program, not the pack, so under it only the pack is told.
    if(const auto s=update::status("en");s.state==update::State::Available && !touch && !launcher_env::active())
        chrome+="<button id='update-open' class='home-update'>"+update_words("update_title_hint",s)+"</button>";
    else if(s.hd.available && !touch)
        chrome+="<button id='update-open' class='home-update'>"+update_hd_words("update_title_hint_hd",s)+"</button>";
    home_chrome_doc=document(chrome,false,true);
}
// The HD original (battle_ui "hd"): the original screen redrawn in its own 320x240
// coordinates, like the intermission pages. Two panels (window layout 0x45, frame 1196;
// 801D4660 / 801E7A28), the player's on the right; when an enemy attacks, the menu
// (0x46, frame 1197; 801D51A8). The same words, figures and ??? for an unknown enemy.
std::string battle_hd_page(const json& next) {
    const float u=frame::scale(pixels_w,pixels_h),ox=(pixels_w-320*u)/2,oy=(pixels_h-240*u)/2;
    const auto px=[&](float v){return std::to_string(int(v*u+0.5f))+"px";};
    const float line=std::max(1.f,float(int(u+0.5f)))/u;   // one original pixel
    const auto box=[&](float x,float y,float w,float h){return "left:"+px(x)+"; top:"+px(y)+"; width:"+px(w)+"; height:"+px(h)+";";};
    const auto& words=next.at("words");
    const auto word=[&](const char* key){return words.value(key,std::string());};
    // A 14-pixel ROM text row whose cell starts at (x, y). The ROM's kana are half as wide
    // as the font's, so a long row is first narrowed (to 70%, English 80%, as the original
    // screen's text in ui_text.cpp) and only then set smaller.
    const auto text=[&](float x,float y,float w,const std::string& s,bool right=false) {
        const float natural=std::max(1.f,text_units(s))*12.5f;
        const bool ascii=std::all_of(s.begin(),s.end(),[](unsigned char c){return c<0x80;});
        const float squeeze=std::clamp(w/natural,ascii?.8f:.7f,1.f),font=std::min(12.5f,12.5f*w/(natural*squeeze)),inner=w/squeeze;
        return "<div class='bh-text' style='"+box(x,y-1,w,16)+"'><div class='fit' style='position:absolute; top:0; left:"+px(right?w-inner:0)+"; width:"+px(inner)+"; height:"+px(16)+
            "; line-height:"+px(16)+"; font-size:"+px(font)+"; text-align:"+(right?"right":"left")+"; transform-origin:"+(right?"right":"left")+" center; transform:scale("+
            std::to_string(squeeze)+", 1);'>"+escape(s)+"</div></div>";
    };
    // The number pool's 8x8 cells (white, grey shadow), right-aligned in `cells` of them.
    const auto figure=[&](float x,float y,float cells,const std::string& s,const char* cls="bh-num") {
        return "<div class='"+std::string(cls)+"' style='"+box(x,y-1,cells*8,10)+" line-height:"+px(10)+"; font-size:"+px(10.5f)+
            "; font-effect:shadow("+px(1)+" "+px(1)+" #848484);'>"+escape(s)+"</div>";
    };
    const auto gauge=[&](float x,float y,float w,const json& value,const json& maximum_value) {
        const int maximum=maximum_value.get<int>();
        const int filled=maximum>0?std::clamp(value.get<int>(),0,maximum)*int(w)/maximum:0;
        return "<div class='bh-bar' style='"+box(x,y,w,2)+"'><div style='width:"+px(float(filled))+";'></div></div>";
    };
    const auto frame=[&](float x,float y,float w,float h) {
        return "<div class='bh-frame' style='"+box(x,y,w,h)+" border-width:"+px(line)+";'><div class='bh-fill' style='border-width:"+px(line)+";'></div></div>";
    };
    const int response=next.value("response",0);
    const auto panel=[&](const json& c,float x,bool defender) {
        const bool known=c.value("known",true),armed=c.at("weapon").get<int>()>=0;
        const auto shown=[&](const char* key,const char* unknown){return known?std::to_string(c.at(key).get<int>()):std::string(unknown);};
        std::string b=frame(x+19,19,138,122);
        b+="<div class='bh-rule blue' style='"+box(x+20,51,136,line)+"'></div><div class='bh-rule dark' style='"+box(x+20,52,136,line)+"'></div>";
        b+=figure(x+36,26,2,"HP","bh-num key")+figure(x+53,26,5,shown("hp","?????"))+figure(x+91,26,1,"/","bh-num slash")+figure(x+102,26,5,shown("max_hp","?????"));
        b+=gauge(x+52,35,88,c.at("hp"),c.at("max_hp"));
        b+=figure(x+36,39,2,"EN","bh-num key")+figure(x+53,39,3,shown("en","???"))+figure(x+74,39,1,"/","bh-num slash")+figure(x+86,39,3,shown("max_en","???"));
        b+=gauge(x+112,42,28,c.at("en"),c.at("max_en"));
        b+=text(x+24,56,130,c.at("unit_name").get<std::string>());
        b+=text(x+24,72,74,c.at("pilot_name").get<std::string>())+text(x+100,72,35,word("level"),true);
        b+=text(x+137,72,16,c.value("level_known",true)?std::to_string(c.at("level").get<int>()):std::string("??"),true);
        // 回避／防御 once the defender has chosen it, else its weapon or 反撃不能.
        const auto weapon=defender && response==1?word("evade"):defender && response==2?word("defending"):armed?c.at("weapon_name").get<std::string>():word("no_counter");
        b+=text(x+24,88,130,weapon);
        b+=text(x+24,104,32,word("morale"))+text(x+56,104,24,std::to_string(c.at("morale").get<int>()),true);
        // 命中率    %: the figure goes in the blank run, whatever the words around it.
        auto hit=word("hit");std::string after="%";
        if(const auto gap=hit.find("  ");gap!=std::string::npos) {
            const auto rest=hit.find_first_not_of(' ',gap);
            after=rest==std::string::npos?std::string():hit.substr(rest);
            hit.resize(gap);
        } else if(!hit.empty() && hit.back()=='%')hit.pop_back();
        b+=text(x+24,122,46,hit)+text(x+72,122,24,armed?std::to_string(c.at("hit").get<int>()):std::string("---"),true)+text(x+96,122,16,after);
        return b;
    };
    const bool player_attacks=next.at("attacker").at("side")==0;
    std::string body="<div class='im-root' id='battle-hd' style='left:"+px((ox-page_area().x)/u)+"; top:"+px((oy-page_area().y)/u)+"; width:"+px(320)+"; height:"+px(240)+";'>";
    body+="<div id='battle-card-left'>"+panel(next.at(player_attacks?"defender":"attacker"),0,player_attacks)+"</div>";
    body+="<div id='battle-card-right'>"+panel(next.at(player_attacks?"attacker":"defender"),144,!player_attacks)+"</div>";
    if(next.value("mode",0)==2) {
        body+=frame(123,147,74,74);
        const std::pair<const char*,const char*> items[]={{"battle-confirm","start"},{"battle-weapon","weapon"},{"battle-evade","evade"},{"battle-defend","defend"}};
        for(unsigned n=0;n<4;++n) {
            const auto name=word(items[n].second);
            body+="<button id='"+std::string(items[n].first)+"' class='bh-item' style='"+box(124,150+16.f*n,71,17)+" line-height:"+px(17)+"; padding:0 0 0 "+px(4)+
                "; font-size:"+px(std::min(12.5f,63/std::max(1.f,text_units(name))))+";'>"+escape(name)+"</button>";
        }
    }
    body+="</div>";
    // The animation switch, as on the original screen (battle_sync).
    return body+"<div class='bp-original'><div><span class='key'>"+escape(text::expand_prompts("{Anim}",prompt_context(pad_mode)))+"</span> "+
        label("battle_animation")+" \xc2\xb7 <b>"+label(next.value("animation",true)?"battle_on":"battle_off")+"</b></div></div>";
}
// Its keys follow the original screen: A starts (or takes the menu entry), B goes back
// to the target, or to the weapon list when an enemy attacks; C-down the animation.
void battle_hd_buttons(uint32_t pressed) {
    const bool menu=battle_request.value("mode",0)==2;
    if(pressed&(0x0004|input::pad_animation)){choose("battle-animation");return;}
    if(pressed&0x4000){choose(menu?"battle-weapon":"battle-back");return;}
    static constexpr const char* items[]={"battle-confirm","battle-weapon","battle-evade","battle-defend"};
    auto* focus=context->GetFocusElement();
    const auto at=std::find_if(std::begin(items),std::end(items),[&](const char* id){return focus && focus->GetId()==id;});
    const int index=at==std::end(items)?0:int(at-std::begin(items));
    if(menu && (pressed&(0x0F00|(0xFu<<16)))) {
        const bool up=pressed&(0x0800|0x0200|(1u<<16)|(1u<<18));
        if(auto* e=battle_doc->GetElementById(items[(index+(up?3:1))%4]))e->Focus();
        return;
    }
    if(pressed&(0x8000|0x1000))choose(menu?items[index]:"battle-confirm");
}
bool touch_battle_layout();
touch_pad::Layout touch_layout();
// The spirit list's pilots: the crew seats that have commands, in seat order.
std::vector<unsigned> battle_spirit_crews(const json& options) {
    std::vector<unsigned> crews;
    for(const auto& o:options)if(const unsigned crew=o.at("crew");crews.empty() || crews.back()!=crew)crews.push_back(crew);
    return crews;
}
// The commands of the pilot shown, as their buttons' ids.
std::vector<std::string> battle_spirit_rows() {
    std::vector<std::string> rows;
    const auto& options=battle_request.at("spirit_options");
    const auto crews=battle_spirit_crews(options);
    if(crews.empty())return rows;
    const unsigned crew=crews[std::clamp(battle_spirit_crew,0,int(crews.size())-1)];
    for(const auto& o:options)if(o.at("crew")==crew)rows.push_back("battle-cast:"+std::to_string(crew)+":"+std::to_string(o.at("slot").get<unsigned>()));
    return rows;
}
// Another pilot's commands (battle_sync draws them: the stamp carries the pilot). The cursor
// keeps its row.
void battle_spirit_switch(int to,bool relative) {
    const int count=int(battle_spirit_crews(battle_request.at("spirit_options")).size());
    if(count<2)return;
    const auto rows=battle_spirit_rows();
    if(auto* focus=context->GetFocusElement())
        if(auto it=std::find(rows.begin(),rows.end(),focus->GetId());it!=rows.end())battle_spirit_row=int(it-rows.begin());
    battle_spirit_crew=relative?(battle_spirit_crew+to+count)%count:std::clamp(to,0,count-1);
}
// Under the list: what the command the cursor is on does (the map menu's own description)
// and what casting it leaves of the pilot's SP. `again` after the page was drawn anew.
void battle_spirit_detail(bool again=false) {
    static std::string shown;
    auto* box=battle_doc?battle_doc->GetElementById("spirit-detail"):nullptr;
    if(!box){shown.clear();return;}
    auto* focus=context->GetFocusElement();
    const std::string id=focus && focus->GetOwnerDocument()==battle_doc?focus->GetId():std::string();
    if(!again && id==shown)return;
    shown=id;
    std::string body;
    for(const auto& o:battle_request.at("spirit_options")) {
        if(id!="battle-cast:"+std::to_string(o.at("crew").get<unsigned>())+":"+std::to_string(o.at("slot").get<unsigned>()))continue;
        auto text=escape(o.value("description",std::string()));
        for(const char* br:{"&lt;BR&gt;","\n"})for(size_t at;(at=text.find(br))!=std::string::npos;)text.replace(at,std::strlen(br),"<br/>");
        const int sp=o.at("sp"),cost=o.at("cost");
        body="<div class='top'><div class='name'>"+escape(o.at("name").get<std::string>())+"</div>"
            "<div class='sp'>SP "+std::to_string(sp)+(o.at("enabled").get<bool>()?" → "+std::to_string(sp-cost):std::string())+"</div></div><div class='text'>"+text+"</div>";
    }
    box->SetInnerRML(body);
}
// The pre-battle page's pictures of every unit on the map, read ahead (image_async above):
// each pilot's face at the page's size and each unit's whole pose with its bounds.
void prefetch_map_art() {
    static unsigned frames=0;
    static uint64_t seen=0;
    if(pictures::at_once || ++frames%30 || battle_page::map_art_revision()==seen || battle_page::state().value("visible",false))return;
    seen=battle_page::map_art_revision();
    for(const auto& row:battle_page::map_art()) {
        if(const auto face=row.value("portrait",json::object());face.contains("path"))image_async(portrait_path(face),dp_pixels(96),true);
        if(const auto unit=row.value("unit_art",json::object());unit.contains("path"))art_bounds_async(portrait_path(unit),true);
    }
}
void battle_sync() {
    // The state is copied only when it changed (battle_page::state_key): a copy, a second copy
    // and a dump of it every frame were most of the UI thread on a phone while the page was up.
    static std::string state_seen;static json next;
    if(auto key=battle_page::state_key();key!=state_seen || !next.is_object()){state_seen=std::move(key);next=battle_page::state();battle_request=next;}
    if(!next.value("visible",false)) {
        document_close(battle_doc);battle_stamp.clear();
        // Original HUD: only the animation state and its toggle key, top centre.
        const std::string stamp=next.value("original",false)?"original"+std::to_string(next.value("animation",true))+localization::catalog().locale:"";
        if(stamp!=original_stamp) {
            document_close(original_doc);original_stamp=stamp;
            if(!stamp.empty())original_doc=document("<div class='bp-original'><div><span class='key'>"+escape(text::expand_prompts("{Anim}",prompt_context(pad_mode)))+"</span> "+label("battle_animation")+" \xc2\xb7 <b>"+label(next.value("animation",true)?"battle_on":"battle_off")+"</b></div></div>",false,true);
        }
        return;
    }
    document_close(original_doc);original_stamp.clear();
    if(battle_doc) {
        // The cursor (the yellow frame) stays on the page's controls: a tap beside them, on a
        // pilot panel or a picture, gives it back to the control it was on (user, 2026-10-12).
        auto* f=context->GetFocusElement();
        const auto control=[](Rml::Element* e){
            if(!e)return false;
            const auto& id=e->GetId();
            return e->GetTagName()=="button" || id=="battle-confirm" || id=="battle-weapon" || id=="battle-evade" || id=="battle-defend";
        };
        if(f && f->GetOwnerDocument()==battle_doc && control(f))battle_focus=f->GetId();
        else if(!f || f->GetOwnerDocument()==battle_doc) {
            auto* back=battle_focus.empty()?nullptr:battle_doc->GetElementById(battle_focus);
            if(!control(back))back=battle_doc->GetElementById(next.value("spirit_menu",false)?"battle-spirit-back":"battle-confirm");
            if(back)back->Focus();
        }
    }
    // With touch the page is laid out for it whatever the style (docs/design/touch-controls.md).
    const bool touch=touch_battle_layout();
    const bool hd_original=next.value("style",std::string())=="hd" && !touch;
    // The window and the interface size set the unit pictures' room (ui_density).
    const auto stamp=state_seen+localization::catalog().locale+std::to_string(hd_portraits())+frame_stamp()+"@"+std::to_string(ui_density)+(hd_original && pad_mode?"+pad":"")+(touch?"+touch":"")+"#"+std::to_string(pictures::serial)+"c"+std::to_string(battle_spirit_crew);
    if(battle_doc && battle_stamp==stamp){battle_spirit_detail();return;}
    if(hd_original) {
        // The menu cursor stays where it was when the same encounter redraws.
        auto* focus=battle_doc && context->GetFocusElement() && context->GetFocusElement()->GetOwnerDocument()==battle_doc?context->GetFocusElement():nullptr;
        const auto kept=focus && battle_request_serial==next.value("serial",uint64_t{})?focus->GetId():std::string("battle-confirm");
        battle_stamp=stamp;battle_request_serial=next.value("serial",uint64_t{});
        refresh(battle_doc,battle_hd_page(next),true);battle_doc->SetClass("modal",false);
        if(auto* e=battle_doc->GetElementById(kept))e->Focus();
        return;
    }
    // A redraw of the same encounter (the hints turning to the controller's, the language,
    // the window) keeps the focused button; a new one, a new response or the spirit list
    // opening or closing starts again.
    static bool spirit_menu_before=false;
    auto* focus=battle_doc && context->GetFocusElement() && context->GetFocusElement()->GetOwnerDocument()==battle_doc?context->GetFocusElement():nullptr;
    const bool same=battle_request_serial==next.value("serial",uint64_t{}) && spirit_menu_before==next.value("spirit_menu",false);
    const auto kept=focus && same?focus->GetId():std::string();
    // The list opens on the first pilot; coming back from a cast (the page again, the list still
    // open) it stays on the pilot who cast and the row. (The stamp was made with the pilot
    // shown before: the next frame draws once more, the same page.)
    if(!spirit_menu_before){battle_spirit_crew=0;battle_spirit_row=-1;}
    battle_request_serial=next.value("serial",uint64_t{});spirit_menu_before=next.value("spirit_menu",false);
    battle_stamp=stamp;
    // Keep our unit on the right, matching the original battle HUD. Direction
    // follows screen position, not attacker/defender role or faction arithmetic.
    const bool player_attacks=next.at("attacker").at("side")==0,responding=next.value("mode",0)==2;
    const auto& enemy=next.at(player_attacks?"defender":"attacker");const auto& player=next.at(player_attacks?"attacker":"defender");
    const int response=next.value("response",0);
    const auto player_response=label(response==1?"battle_evade":response==2?"battle_defend":player.at("weapon").get<int>()<0?"battle_none":"battle_counter");
    const auto enemy_response=label(enemy.at("weapon").get<int>()<0?"battle_none":"battle_counter");
    const bool selecting_spirit=next.value("spirit_menu",false);
    // Under 1000 dp wide (a larger interface size on a small screen) the pilots' faces and
    // the buttons' padding shrink, so the figures keep one line.
    const bool narrow=page_area().w/ui_density<1000;
    // Touch: the top strip for settings and the animation, the bottom corners for the stick
    // and the buttons, which take over the page's own (touch_pad.hpp BattlePage).
    std::string page_style,bottom_style;
    if(touch) {
        const float mm=touch_layout().mm;
        page_style=" style='padding-top:"+std::to_string(int(8*mm))+"px;'";
        bottom_style=" style='padding-left:"+std::to_string(int(26*mm))+"px; padding-right:"+std::to_string(int(32*mm))+"px;'";
    }
    std::string body="<div class='bp-dim'></div><div class='bp-tint left'></div><div class='bp-tint right'></div><div class='battle-page"+std::string(narrow?" narrow":"")+(touch?" touch":"")+"'"+page_style+"><div class='bp-row'>";
    body+=battle_banner(enemy,true,!player_attacks,enemy_response)+"<div class='bp-center bp-phase'><div class='enemy"+std::string(player_attacks?"":" on")+"'>"+label("battle_phase_enemy")+"</div><div class='player"+std::string(player_attacks?" on":"")+"'>"+label("battle_phase_player")+"</div></div>"+battle_banner(player,false,player_attacks,player_response)+"</div>";
    body+="<div id='battle-mid' class='bp-row bp-mid'>"+battle_unit(enemy,true)+battle_clash(enemy,player,player_attacks,player_response,responding)+battle_unit(player,false)+"</div>";
    const auto room=battle_pilot_room(enemy,player,narrow);
    body+="<div class='bp-row bp-bottom'"+bottom_style+">"+battle_pilot(enemy,true,room)+"<div class='bp-center battle-actions'>";
    if(!touch)body+="<div>"+button("battle-confirm",label("battle_confirm"),false,selecting_spirit)+"</div>";
    if(responding) {
        body+="<div class='bp-segment'><div>"+button("battle-counter",label("battle_counter"),response==0,selecting_spirit);
        body+=button("battle-evade",label("battle_evade"),response==1,selecting_spirit);
        body+=button("battle-defend",label("battle_defend"),response==2,selecting_spirit)+"</div></div>";
    }
    if(!touch) {
        body+="<div>"+button("battle-weapon",label("battle_change_weapon"),false,selecting_spirit);
        body+=button("battle-spirits",label("battle_spirits"),false,selecting_spirit);
        body+=button("battle-animation",label("battle_animation")+" · "+label(next.value("animation",true)?"battle_on":"battle_off"),false,selecting_spirit);
        if(next.value("can_cancel",false))body+=button("battle-back",label("battle_back"),false,selecting_spirit);
        body+="</div>";
    }
    body+="</div>"+battle_pilot(player,false,room)+"</div><div class='bp-hints'>";
    // The bound keys or the controller's buttons (battle_buttons below), as the hints elsewhere.
    const auto hint=[&](const char* token,const std::string& text){body+="<span><b>"+escape(text::expand_prompts(token,prompt_context(pad_mode)))+"</b> "+text+"</span>";};
    // With touch the buttons name themselves.
    if(!touch) {
        hint("{A}",label("battle_confirm"));hint("{L}",label("battle_change_weapon"));
        hint("{R}",label("battle_spirits"));
        if(responding)hint("{CLeft}",label("battle_guard_switch"));
        hint("{Anim}",label("battle_animation"));
        if(next.value("can_cancel",false))hint("{B}",label("battle_back"));
    }
    body+="</div></div>";
    if(selecting_spirit) {
        // One pilot at a time, whatever the crew's size: a tab each (five at most, around the one
        // shown), the pilot's card, the six commands at most, and the focused command's description.
        const auto& options=next.at("spirit_options");
        const auto crews=battle_spirit_crews(options);
        const int count=int(crews.size());
        battle_spirit_crew=count?std::clamp(battle_spirit_crew,0,count-1):0;
        const auto of=[&](unsigned crew)->const json& {for(const auto& o:options)if(o.at("crew")==crew)return o;return options.at(0);};
        const auto face=[&](const json& o,int dp) {
            const auto art=o.value("portrait",json::object());
            return art.contains("path")?"<img src='"+escape(image_async(portrait_path(art),dp_pixels(dp)))+"'/>":std::string();
        };
        const auto prompt=[&](const char* token){return escape(text::expand_prompts(token,prompt_context(pad_mode)));};
        // Centred. 64% of the page on a screen up to 800 pixels high (720p, the Deck), where
        // the page is small; above that 460 dp at most (user, 2026-11-16: narrower, larger type).
        // The larger type wherever the page has the height for it.
        const float page_dp=page_area().w/ui_density,panel_dp=page_area().h<=800?page_dp*.64f:std::min(460.f,page_dp*.64f);
        const bool big=page_area().h/ui_density>=640;
        body+="<div class='spirit-shade'></div><div class='spirit-overlay"+std::string(big?" big":"")+(panel_dp<500?" slim":"")+"' style='left:"+std::to_string(int((page_dp-panel_dp)/2))+"dp; width:"+std::to_string(int(panel_dp))+"dp;'><div class='spirit-head'><h2>"+label("battle_spirits")+" · "+escape(player.at("unit_name").get<std::string>())+"</h2>";
        if(count>1)body+="<div class='count'>"+std::to_string(battle_spirit_crew+1)+" / "+std::to_string(count)+"</div>";
        body+="</div><p>"+label("battle_spirit_hint")+"</p>";
        if(count>1) {
            const int shown=std::min(count,5),first=std::clamp(battle_spirit_crew-shown/2,0,count-shown);
            body+="<div class='spirit-tabs'>"+button("battle-crew:prev","<span>"+prompt("{L}")+"</span>",false,false,"pager");
            for(int n=first;n<first+shown;++n) {
                const auto& o=of(crews[n]);
                body+=button("battle-crew:"+std::to_string(n),"<div class='spirit-tab'>"+face(o,26)+"<div class='sp'>"+battle_number(o.at("sp"))+"</div></div>"
                    "<div class='n fit' data-fit-min='0.4'>"+escape(o.at("pilot_name").get<std::string>())+"</div>",n==battle_spirit_crew,false,"tab");
            }
            body+=button("battle-crew:next","<span>"+prompt("{R}")+"</span>",false,false,"pager")+"</div>";
        }
        if(count) {
            const auto& o=of(crews[battle_spirit_crew]);
            const int sp=o.at("sp"),max_sp=std::max(1,o.at("max_sp").get<int>());
            body+="<div class='spirit-card'>"+face(o,64)+"<div class='info'><div class='who'><div class='n fit'>"+escape(o.at("pilot_name").get<std::string>())+"</div>"
                "<div class='level'>Lv "+battle_number(o.value("level",0))+"</div><div class='sp'>SP "+std::to_string(sp)+" / "+battle_number(o.at("max_sp"))+"</div></div>"
                "<div class='bar'><div style='width:"+std::to_string(std::clamp(sp*100/max_sp,0,100))+"%;'></div></div></div></div>";
        }
        body+="<div id='spirit-list' class='spirit-options'>";
        for(const auto& o:options) {
            if(!count || o.at("crew")!=crews[battle_spirit_crew])continue;
            const bool used=(player.at("spirits").get<uint32_t>()>>o.at("id").get<unsigned>())&1,ready=o.at("enabled").get<bool>();
            // Not `disabled`: the cursor goes on a command that cannot be cast too, for its
            // description and the reason; casting it is refused (battle_page.cpp).
            auto content="<div class='spirit-row'><span class='name'>"+escape(o.at("name").get<std::string>())+"</span><span class='status'>"+
                (used?label("battle_effect_active"):ready?std::string():label("battle_spirit_"+o.at("reason").get<std::string>()))+"</span><span class='cost'>SP "+battle_number(o.at("cost"))+"</span></div>";
            body+=button("battle-cast:"+battle_number(o.at("crew"))+":"+battle_number(o.at("slot")),content,used,false,ready?"":"off");
        }
        body+="</div><div id='spirit-detail' class='spirit-detail'></div><div class='spirit-footer'><div class='hint'>"+
            (count>1?"<b>"+prompt("{L}")+" "+prompt("{R}")+"</b> "+label("battle_spirit_switch"):std::string())+"</div>"+button("battle-spirit-back",label("battle_spirit_back"))+"</div></div>";
    }
    refresh(battle_doc,body,true);battle_doc->SetClass("modal",false);
    Rml::Element* first=kept.empty()?nullptr:battle_doc->GetElementById(kept);
    if(selecting_spirit && (!first || first->GetId().starts_with("battle-crew:"))) {
        // Opened: the first command that can be cast. Another pilot: the row the cursor was on.
        const auto rows=battle_spirit_rows();
        first=nullptr;
        if(battle_spirit_row>=0 && !rows.empty())first=battle_doc->GetElementById(rows[std::min(size_t(battle_spirit_row),rows.size()-1)]);
        else for(const auto& id:rows)if(auto* e=battle_doc->GetElementById(id);e && !e->IsClassSet("off") && !e->IsClassSet("on")){first=e;break;}
        if(!first && !rows.empty())first=battle_doc->GetElementById(rows.front());
    }
    if(first)first->Focus();
    else if(auto* first=battle_doc->GetElementById(selecting_spirit?"battle-spirit-back":touch?(responding?"battle-counter":""):"battle-confirm"))first->Focus();
    battle_doc->UpdateDocument();battle_fit_units(battle_doc);
    // A rebuilt spirit list starts at its top; show the command the focus is on.
    if(selecting_spirit)if(auto* focus=context->GetFocusElement();focus && focus->GetId().rfind("battle-cast:",0)==0)
        focus->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
    battle_spirit_detail(true);
}

void touch_edit_choose(const std::string& id);
void choose(const std::string& id) {
    if(id=="touch-layout-open" || id.starts_with("touch-edit-")){touch_edit_choose(id);return;}
    if(id=="mini-enter"){mini_stage::hotkey();return;}
    if(id=="speed-toggle"){toggle_speed();return;}
    if(id=="screenshot"){srw64_request_screenshot();return;}
    if(id=="intermission-funds" || id=="upgrade-funds"){funds_editing=id.substr(0,id.size()-6);return;}
    if(id.ends_with("-funds-input"))return;
    funds_editing.clear();
    // The update check (update_check.hpp): the start-up question, the About page, the title's hint.
    // A quick load: asked first, refused at once without a suspend save of this stage.
    if(id=="quick-load-ask") {
        const auto saved=quick_load::saved();
        if(!quick_load::usable()){notices::post("quick-load",localization::catalog().ui("quick_load_unavailable"));return;}
        if(!saved.exists){notices::post("quick-load",localization::catalog().ui("quick_load_none"));return;}
        if(!saved.this_stage){notices::post("quick-load",localization::catalog().ui("quick_load_other_stage"));return;}
        viewer_open=false;library_open=false;mod_open=false;stage_open=false;update_ask_open=false;title_return_ask_open=false;quit_ask_open=false;quick_load_ask_open=true;
        settings_open=true;settings_stamp.clear();settings_release.hold();input.clear();return;
    }
    // Back to the title screen: asked first, refused at once where the game would not take it.
    if(id=="title-return-ask") {
        if(!quick_load::usable_title()){notices::post("quick-load",localization::catalog().ui("title_return_unavailable"));return;}
        viewer_open=false;library_open=false;mod_open=false;stage_open=false;update_ask_open=false;quick_load_ask_open=false;quit_ask_open=false;title_return_ask_open=true;
        settings_open=true;settings_stamp.clear();settings_release.hold();input.clear();return;
    }
    if(id=="quit-ask") {
        quit_from_game=false;
        viewer_open=false;library_open=false;mod_open=false;stage_open=false;update_ask_open=false;title_return_ask_open=false;quick_load_ask_open=false;quit_ask_open=true;
        settings_open=true;settings_stamp.clear();settings_release.hold();input.clear();return;
    }
    if(id.starts_with("web-link:") || (web_link_ask_open && id=="settings-close")) {
        web_link::answer(web_link_ask_id,id=="web-link:yes");
        web_link_ask_open=false;physical_held=held();settings_open=false;return;
    }
    if(id.starts_with("quit:") || (quit_ask_open && id=="settings-close")) {
        quit_ask_open=false;
        const bool back_to_game=quit_from_game;quit_from_game=false;
        if(id=="quit:yes" || back_to_game){if(id=="quit:yes")debug_ui::close_game_window();physical_held=held();settings_open=false;return;}
        settings_stamp.clear();settings_built=-1;settings_focus="quit-ask";settings_release.hold();input.clear();return;
    }
    if(id.starts_with("title-return:") || (title_return_ask_open && id=="settings-close")) {
        if(id=="title-return:yes")quick_load::request_title();
        title_return_ask_open=false;quit_ask_open=false;physical_held=held();settings_open=false;return;
    }
    if(id.starts_with("quick-load:") || (quick_load_ask_open && id=="settings-close")) {
        if(id=="quick-load:yes")quick_load::request();
        quick_load_ask_open=false;physical_held=held();settings_open=false;return;
    }
    if(id.starts_with("resume:") || (resume_ask_open && id=="settings-close")) {
        // Closed without an answer, it is asked again at the next start.
        if(id!="settings-close")autosave::answer(id=="resume:yes");
        resume_ask_open=false;physical_held=held();settings_open=false;return;
    }
    if(id.starts_with("update-ask:") || (update_ask_open && id=="settings-close")) {
        update::set_automatic(id=="update-ask:on");
        update_ask_open=false;physical_held=held();settings_open=false;return;
    }
    if(id=="update-check"){update::check(true);settings_focus=id;return;}
    if(id.starts_with("update-auto:")){update::set_automatic(id.ends_with(":on"));settings_focus=id;return;}
    if(id.starts_with("text-update:")){text_update::set_bypassed(id.ends_with(":off"));settings_focus=id;return;}
    if(id=="update-download" || id=="update-notes") {
        const auto s=update::status(update::site_language(localization::catalog().locale));
        open_page(id=="update-download"?s.latest.download:s.latest.notes);settings_focus=id;return;
    }
#ifdef __ANDROID__
    // The second press quits as the window would; the activity then opens the launcher's
    // HD picker in a new process (SRW64Activity.importHdAfterQuit).
    if(id=="update-hd-import") {
        if(!hd_import_confirm){hd_import_confirm=true;settings_focus=id;return;}
        hd_import_confirm=false;
        if(android_call("importHdAfterQuit")){SDL_Event quit{};quit.type=SDL_QUIT;SDL_PushEvent(&quit);}
        return;
    }
#endif
    if(id=="update-hd-download"){open_page(update::status(update::site_language(localization::catalog().locale)).hd.download);settings_focus=id;return;}
    if(id.starts_with("about-link:")) {
        const auto which=id.substr(11);
        open_page(which=="site"?std::string(update::kSite)+"/"+update::site_language(localization::catalog().locale)+"/":
                  which=="issues"?std::string(update::kIssues):std::string(update::kSource));
        settings_focus=id;return;
    }
    if(id=="update-open"){open_about(update::status("en").state==update::State::Available?"update-download":"update-hd-download");return;}
    // The spirit list's pilot tabs are the page's own.
    if(id.starts_with("battle-crew:")) {
        const auto which=id.substr(12);
        if(which=="prev" || which=="next")battle_spirit_switch(which=="prev"?-1:1,true);else battle_spirit_switch(std::atoi(which.c_str()),false);
        return;
    }
    if(id.starts_with("battle-") && !id.starts_with("battle-ui:") && battle_request.value("visible",false) && !settings_open){battle_page::answer(battle_request.at("serial"),id.substr(7));return;}
    // From the Library, the battle viewer or MOD (the menu bar's Settings…, Ctrl/Cmd+,), which
    // share the settings window's frame: its own pages, as closing would leave the viewer.
    if(id=="settings-open"){
        if(library_open || viewer_open || mod_open || stage_open){library_open=false;viewer_open=false;mod_open=false;stage_open=false;viewer_picker.clear();battle_viewer::listen_song(-1);}
        settings_open=true;settings_release.hold();input.clear();return;
    }
    // The MOD manager. Its campaign page switches campaign (or back to the main game) on the
    // title screen: a switch asks the launcher for the next start and closes the game as
    // the window would.
    if(id=="library-open"){viewer_open=false;library_open=true;mod_open=false;stage_open=false;settings_open=true;settings_release.hold();input.clear();return;}
    // The stage info page: Y / I on the map or in the intermission, the touch controls' button, the General page.
    if(id=="stage-info-open"){viewer_open=false;library_open=false;mod_open=false;update_ask_open=false;stage_open=true;stage_column=0;
        settings_open=true;settings_stamp.clear();settings_release.hold();input.clear();return;}
    if(library_open && id.starts_with("lib-tab:")){library_tab=std::min(2u,unsigned(id.back()-'0'));library_tab_focus=true;return;}
    // A map movie plays (or pauses) when its entry is chosen again (A, Enter, a click).
    if(library_open && id.starts_with("lib-item:")) {
        const auto index=unsigned(std::stoul(id.substr(9)));
        if(library_tab==2 && index==library_index[2])library_movie_toggle();
        else {library_select(index,true);if(library_tab==2 && pointer_mode)library_movie_toggle();}
        return;
    }
    if(library_open && id.starts_with("mv-")){library_movie_control(id);return;}
    if(id=="settings-close" && library_on_controls()){library_focus_list();return;}   // B on the controls: back to the list
    if(id=="viewer-open"){viewer_open=true;library_open=false;mod_open=false;stage_open=false;viewer_picker.clear();settings_open=true;settings_release.hold();input.clear();return;}
    if(viewer_open && id=="settings-close" && !viewer_picker.empty()){viewer_cancel_picker();return;}   // B in a box: back to the page as it was
    if(viewer_open && id.starts_with("vw-")){viewer_choose(id);return;}
    if(id=="mod-open"){
        viewer_open=false;library_open=false;stage_open=false;mod_open=true;settings_open=true;settings_focus="first";settings_release.hold();input.clear();
#ifdef __ANDROID__
        mod_inbox_sync();
#elif defined(__SWITCH__)
        ++mod_revision;   // packages put on the card since: installed as the list is read again
#endif
        return;
    }
#ifdef __ANDROID__
    if(mod_open && id=="mod-refresh"){mod_inbox_sync();settings_focus=id;return;}
    if(mod_open && id=="mod-inbox-open"){if(const auto shown=android_player_folder();!shown.empty())open_folder(shown+"/mods");settings_focus=id;return;}
    if(mod_open && id=="mod-pick"){if(!mod_pick_pending && android_call("pickMod"))mod_pick_pending=true;settings_focus=id;return;}
#endif
    if(mod_open && id.starts_with("mod-page:")) {
        for(unsigned i=0;i<std::size(mod_pages);++i)if(id.substr(9)==mod_pages[i]){mod_page=i;settings_focus=id;}
        return;
    }
    if(mod_open && id=="mod-dialogue-reload"){dialogue::request_reload();settings_focus=id;return;}
    // The installed packages (mod_installed_page): a switch, a removal asked twice, the folder.
    if(mod_open && id=="mod-folder"){mod_open_folder();settings_focus=id;return;}
    if(mod_open && id.starts_with("mod-toggle:")) {
        const auto pid=id.substr(11);
        for(const auto& p:installed_mods())if(p.id()==pid) {
            srw64::mods::set_enabled(pid,!p.enabled);
            if(!p.contents.languages.empty())notices::post("mod",localization::catalog().ui("mod_language_restart"));
        }
        mod_remove_pending.clear();++mod_revision;settings_focus=id;return;
    }
    // A file that did not install: the n-th failure the page listed, removed on the second press.
    if(mod_open && id.starts_with("mod-remove-file:")) {
        const unsigned n=unsigned(std::strtoul(id.c_str()+16,nullptr,10));
        std::string file;
        unsigned i=0;
        for(const auto& r:srw64::mods::loose_results())if(!r.result.ok && i++==n){file=r.file.filename().string();break;}
        if(file.empty()){mod_remove_pending.clear();++mod_revision;return;}
        if(mod_remove_pending!="file:"+file){mod_remove_pending="file:"+file;settings_focus=id;return;}
        mod_remove_pending.clear();
        notices::post("mod",filled(srw64::mods::remove_failed(file)?"mod_removed":"mod_remove_failed",{{"{id}",file}}));
        ++mod_revision;settings_focus="first";return;
    }
    if(mod_open && id.starts_with("mod-remove:")) {
        const auto pid=id.substr(11);
        if(mod_remove_pending!=pid){mod_remove_pending=pid;settings_focus=id;return;}
        mod_remove_pending.clear();
        bool languages=false;
        for(const auto& p:installed_mods())if(p.id()==pid)languages=!p.contents.languages.empty();
        auto text=filled(srw64::mods::remove(pid)?"mod_removed":"mod_remove_failed",{{"{id}",pid}});
        if(languages)text+=" "+localization::catalog().ui("mod_language_restart");
        notices::post("mod",text);
        ++mod_revision;settings_focus="first";return;
    }
    // Entering or leaving swaps the game's saves for the campaign's (campaign_switch.hpp)
    // and closes the manager on the title, where the campaign starts.
    const auto switched=[&](const std::function<void()>& change,const std::string& notice) {
        if(!campaign_switch::available() || !on_title())return;
        try{change();settings_open=false;notices::post("campaign",notice);}
        catch(const std::exception& error){notices::post("campaign",error.what());}
    };
    if(id=="dlc-leave" && mod_open && campaign::active()){switched(campaign_switch::leave,localization::catalog().ui("dlc_left"));return;}
    if(id.starts_with("dlc-enter:") && mod_open) {
        const auto index=std::stoul(id.substr(10));
        if(index<installed_campaigns().size()) {
            const auto& entry=installed_campaigns()[index];
            auto notice=localization::catalog().ui("dlc_entered");
            if(const auto at=notice.find("{name}");at!=std::string::npos)notice.replace(at,6,campaign_library::text(entry.name,localization::catalog().locale));
            switched([&]{campaign_switch::enter(entry);},notice);
        }
        return;
    }
    // The Controls page (controls_page): a capture, restore.
    if(id.starts_with("controls-bind:")){start_capture(id.substr(14));settings_focus=id;return;}
    if(id=="controls-cancel"){capture.queue.clear();return;}
    if(id=="controls-reset"){input::live_bindings().set(input::default_bindings());return;}
    if(id=="settings-close"){physical_held=held();settings_open=false;return;}
    if(id.starts_with("upgrade") && upgrade_request.value("visible",false) && !settings_open) {
        const auto serial=upgrade_request.at("serial").get<uint64_t>();const auto screen=upgrade_request.value("screen",std::string());const bool list=screen=="list" || screen=="weapons";
        if(id=="upgrade-less" || id=="upgrade-more"){upgrade_page::answer(serial,id.substr(8));return;}
        if(id=="upgrade-go"){upgrade_page::answer(serial,"choose");return;}
        if(id.starts_with("upgrade:")) {
            // A click on the cursor row confirms, elsewhere it moves the cursor.
            const unsigned n=unsigned(std::atoi(id.c_str()+8));
            if(n==upgrade_request.value("cursor",0u))upgrade_page::answer(serial,list?"choose":"choose:"+std::to_string(n));
            else upgrade_page::answer(serial,"move:"+std::to_string(n));
        } else if(id=="upgrade-confirm" || id=="upgrade-cancel" || id=="upgrade-dismiss")upgrade_page::answer(serial,id.substr(8));
        return;
    }
    if(id.starts_with("swap") && swap_request.value("visible",false) && !settings_open) {
        const auto serial=swap_request.at("serial").get<uint64_t>();const auto screen=swap_request.value("screen",std::string());
        const bool window=screen=="confirm" || (screen=="fairy_targets" && swap_request.value("mode",0u));
        if(id=="swap-yes")swap_page::answer(serial,window && swap_request.value(screen=="confirm"?"cursor":"window_cursor",0u)==0?"choose":"move:0");
        else if(id=="swap-no")swap_page::answer(serial,window && swap_request.value(screen=="confirm"?"cursor":"window_cursor",0u)==1?(screen=="confirm"?"back":"cancel"):"move:1");
        else if(id.starts_with("swap:") && !window) {
            const unsigned n=unsigned(std::atoi(id.c_str()+5));
            swap_page::answer(serial,n==swap_request.value("cursor",0u)?"choose":"move:"+std::to_string(n));
        }
        return;
    }
    if(id.starts_with("save") && save_request.value("visible",false) && !settings_open) {
        const auto serial=save_request.at("serial").get<uint64_t>();const auto screen=save_request.value("screen",std::string());
        const unsigned mode=save_request.value("mode",0u);
        if(screen=="choice" && save_request.value("waiting",false))return;
        if(mode==2)return;
        const bool window=mode==1 || mode==3;
        if(id=="save-yes")save_page::answer(serial,window && save_request.value("window_cursor",0u)==0?"choose":"move:0");
        else if(id=="save-no")save_page::answer(serial,window && save_request.value("window_cursor",0u)==1?"cancel":"move:1");
        else if(id.starts_with("save:") && mode==0) {
            const unsigned n=unsigned(std::atoi(id.c_str()+5));
            save_page::answer(serial,n==save_request.value("cursor",0u)?"choose":"move:"+std::to_string(n));
        }
        return;
    }
    if(id.starts_with("tp-") && title_request.value("visible",false) && !settings_open) {
        const auto serial=title_request.at("serial").get<uint64_t>();
        if(id.starts_with("tp-option:")) {
            const unsigned n=unsigned(std::atoi(id.c_str()+10));
            title_page::answer(serial,n==title_request.value("cursor",0u)?"choose":"move:"+std::to_string(n));
        } else if(id.starts_with("tp-song:"))title_page::answer(serial,"jump:"+id.substr(8));
        else if(id=="tp-exit")title_page::answer(serial,"exit");
        return;
    }
    if(id.starts_with("ability:") && ability_request.value("visible",false) && !settings_open) {
        const auto serial=ability_request.at("serial").get<uint64_t>();const auto screen=ability_request.value("screen",std::string());
        const unsigned n=unsigned(std::atoi(id.c_str()+8));
        if(n==ability_request.value("cursor",0u))ability_page::answer(serial,screen=="weapons"?"back":"choose");
        else ability_page::answer(serial,"move:"+std::to_string(n));
        return;
    }
    if(id.starts_with("parts") && parts_request.value("visible",false) && !settings_open) {
        const auto serial=parts_request.at("serial").get<uint64_t>();const auto screen=parts_request.value("screen",std::string());
        const unsigned mode=parts_request.value("mode",0u);
        if(id.starts_with("parts-slot:")) {
            // A click on a slot row moves the slot cursor; on the cursor row it opens
            // the inventory; with the inventory open it goes back to the slots first.
            const unsigned n=unsigned(std::atoi(id.c_str()+11));
            if(mode)parts_page::answer(serial,"cancel");
            else parts_page::answer(serial,n==parts_request.value("cursor",0u)?"choose":"move:"+std::to_string(n));
        } else if(id.starts_with("parts:")) {
            const unsigned n=unsigned(std::atoi(id.c_str()+6));
            if(screen=="slots" && !mode)parts_page::answer(serial,"choose");
            else {
                const unsigned at=screen=="slots"?parts_request.at("inventory").value("cursor",0u):parts_request.value("cursor",0u);
                parts_page::answer(serial,n==at?"choose":"move:"+std::to_string(n));
            }
        }
        return;
    }
    if(id.starts_with("intermission") && intermission_request.value("visible",false) && !settings_open) {
        // Item ids are "intermission:N" and "intermission-swap:N"; a click confirms.
        const auto serial=intermission_request.at("serial").get<uint64_t>();
        if(id.starts_with("intermission:"))intermission_page::answer(serial,"choose:"+id.substr(13));
        else if(id.starts_with("intermission-swap:"))intermission_page::answer(serial,"swap:"+id.substr(18));
        return;
    }
    if(id.starts_with("link") && link_request.visible && !link_waiting && !settings_open){
        if(id=="link-back" || id=="link-next"){
            unsigned selected=0;for(unsigned i=0;i<3;++i)if(ticked[i] && !link_request.joined[i])selected|=1u<<i;
            link_page::answer(link_request.serial,selected,id=="link-next");link_waiting=true;
        } else if(id.size()==6 && id.starts_with("link:") && id[5]>='0' && id[5]<='2'){
            const unsigned i=id[5]-'0';link_focus=i;if(!link_request.joined[i] && !link_request.scheduled[i])ticked[i]=!ticked[i];
        }
        return;
    }
    if(!settings_open)return;
    if(id.starts_with("settings-page:")){for(unsigned i=0;i<std::size(settings_pages);++i)if(id.substr(14)==settings_pages[i])settings_show(i,id);return;}
    try {
        if(id.starts_with("rule:"))for(const auto& entry:rules::catalog)if(entry.id==id.substr(5))rules::set_fixes(rules::active_fixes()^entry.fix);
        if(id=="cheat-levels")cheat_levels_open=!cheat_levels_open;
        if(id=="bezel-off"){settings::set_bezel("");browse_kind.clear();}
        if(id=="filter-off"){settings::set_filter("");browse_kind.clear();}
        if(id.starts_with("filter-scale:"))settings::set_filter_scale(unsigned(std::stoul(id.substr(13))));
        if(id.starts_with("browse:")) {
            const auto kind=id.substr(7);browse_kind=browse_kind==kind?std::string():kind;browse_dir.clear();
#ifdef __ANDROID__
            if(!browse_kind.empty())android_call("syncLooks");   // what the player put in the folder's filters/ or bezels/
#endif
        }
        if(id.starts_with("open-folder:")){std::error_code error;std::filesystem::create_directories(id.substr(12),error);open_folder(id.substr(12));}
        if(id.starts_with("browse-dir:")){browse_dir=std::filesystem::path(id.substr(11));std::error_code error;std::filesystem::create_directories(browse_dir,error);}
        if(id=="browse-up") {
            const auto roots=browse_kind=="bezel"?settings::bezel_roots():settings::filter_roots();
            browse_dir=std::any_of(roots.begin(),roots.end(),[](const auto& root){return root.path==browse_dir;})?std::filesystem::path():browse_dir.parent_path();
        }
        if(id.starts_with("browse-pick:")) {
            const auto path=id.substr(12);
            if(browse_kind=="bezel")settings::set_bezel(path);else settings::set_filter(path);
            browse_kind.clear();
        }
        if(id.starts_with("cheat:"))for(const auto& entry:cheats::catalog)if(entry.id==id.substr(6))settings::set_cheats(settings::cheats()^entry.bit);
        if(id.starts_with("cheat-level-base:")) {
            const auto mode=id.substr(17);
            settings::set_cheats((settings::cheats()&~cheats::level_modes)|(mode=="curve"?cheats::level_curve:mode=="party"?cheats::level_party:0u));
        }
        if(id.starts_with("cheat-exp:") || id.starts_with("cheat-money:")) {
            const bool exp=id.starts_with("cheat-exp:");
            const auto mode=id.substr(id.find(':')+1);
            // "x1.5" is the id "exp1.5" / "money1.5"; x1 none.
            const unsigned bit=mode=="x1"?0u:cheats::bits_of((exp?"exp":"money")+mode.substr(1));
            settings::set_cheats((settings::cheats()&~(exp?cheats::exp_modes:cheats::money_modes))|bit);
        }
        if(id.starts_with("cheat-morale-cap:")) {
            const auto mode=id.substr(17);
            settings::set_cheats((settings::cheats()&~cheats::morale_modes)|(mode=="999"?cheats::morale_999:mode=="300"?cheats::morale_300:mode=="200"?cheats::morale_200:0u));
        }
        if(id.starts_with("cheat-level:"))if(const auto colon=id.find(':',12);colon!=std::string::npos)cheats::request_level(unsigned(std::stoul(id.substr(12,colon-12))),unsigned(std::stoul(id.substr(colon+1))));
        if(id.starts_with("preset:"))for(const auto& preset:rules::presets)if(preset.key==id.substr(7))rules::set_fixes(preset.fixes);
        if(id.starts_with("locale:") && !input.has_composition())settings::request_locale(id.substr(7));
        if(id.starts_with("map-unit-icons:") && presentation::image_mode.enabled() && presentation::image_mode.requested())settings::set_hd_map_unit_icons(id=="map-unit-icons:hd");
        if(id.starts_with("images:") && presentation::image_mode.enabled())presentation::image_mode.request(id=="images:hd");
        if(id.starts_with("battle-ui:"))settings::set_battle_ui(settings::battle_ui_from(id.substr(10)));
        if(id.starts_with("aspect:"))settings::set_wide_picture(id=="aspect:wide");
        if(id.starts_with("msaa:"))settings::set_msaa(id=="msaa:on");
        if(id.starts_with("picture-scale:"))settings::set_picture_scale(unsigned(std::stoul(id.substr(14))));
        if(id.starts_with("window:") && (id=="window:fullscreen")!=bool(SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN))toggle_fullscreen();
        if(id.starts_with("window-size:"))scale_window(std::stoi(id.substr(12)));
        if(id.starts_with("launch-fullscreen:"))settings::set_fullscreen_on_launch(id=="launch-fullscreen:on");
        if(id.starts_with("ui-size:"))for(const auto size:{settings::UiSize::Standard,settings::UiSize::Large,settings::UiSize::Largest})
            if(id.substr(8)==settings::ui_size_name(size))settings::set_ui_size(size);
        if(id.starts_with("intermission-ui:"))settings::set_native_intermission_ui(id=="intermission-ui:native");
        if(id.starts_with("weapon-upgrade:"))settings::set_unified_weapon_upgrades(id=="weapon-upgrade:unified");
        if(id.starts_with("name-entry-ui:"))settings::set_native_name_entry_ui(id=="name-entry-ui:native");
        if(id.starts_with("title-ui:"))settings::set_native_title_ui(id=="title-ui:native");
        if(id.starts_with("fps:"))settings::set_show_fps(id=="fps:on");
        if(id.starts_with("refresh:"))settings::set_refresh_rate(settings::refresh_rate_from(id.substr(8)));
        if(id.starts_with("speed:"))settings::set_game_speed_level(unsigned(id[6]-'0'));
        if(id.starts_with("dialogue-font:"))settings::set_dialogue_font_size(unsigned(std::stoul(id.substr(14))));
        if(id.starts_with("dialogue-hints:"))settings::set_dialogue_hints_always(id=="dialogue-hints:always");
        if(id.starts_with("mouse:"))settings::set_mouse_controls(id=="mouse:on");
        if(id.starts_with("mod-music:"))settings::set_mod_music(id=="mod-music:on");
        if(id.starts_with("mod-music-volume:"))settings::set_mod_music_volume(unsigned(std::stoul(id.substr(17))));
        if(id.starts_with("mod-voice:"))settings::set_mod_voice(id=="mod-voice:on");
        if(id.starts_with("mod-voice-volume:"))settings::set_mod_voice_volume(unsigned(std::stoul(id.substr(17))));
        if(id.starts_with("mod-voice-speed:"))settings::set_mod_voice_speed(id.substr(16));
        if(id.starts_with("mod-voice-wait:"))settings::set_mod_voice_wait(id=="mod-voice-wait:on");
        if(id.starts_with("debug:"))settings::set_debug_interface(id=="debug:on");
        if(id.starts_with("web-link-switch:"))settings::set_web_link(id=="web-link-switch:on");
        if(id=="debug-copy-run")SDL_SetClipboardText(settings::debug_endpoint().run.c_str());
        if(id=="report-export") {
#ifdef __ANDROID__
            if(report_export_pending)return;
#endif
            const auto result=bug_report::write(settings::data_folder(),output,report_facts());
#ifdef __ANDROID__
            if(!result.zip.empty()) {
                report_zip.clear();
                report_export_pending=android_export_file("exportReport",result.zip.string());
                report_message=localization::catalog().ui(report_export_pending?"settings_save_export_choose":"settings_save_export_failed");
                return;
            }
#endif
            report_zip=result.zip;
            auto text=localization::catalog().ui(result.zip.empty()?"settings_report_failed":"settings_report_done");
            const std::string mark=result.zip.empty()?"{error}":"{path}";
            if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),result.zip.empty()?result.error:short_path(result.zip.string()));
            report_message=text;
        }
        if(id=="report-open" && !report_zip.empty()) {
#ifdef __ANDROID__
            if(report_zip.string().starts_with("content://"))SDL_OpenURL(report_zip.string().c_str());
            else
#endif
            open_folder(report_zip.parent_path().string());
        }
        if(id=="report-copy" && !report_zip.empty())SDL_SetClipboardText(report_zip.string().c_str());
        if(id=="report-issue")open_page(std::string(update::kIssues)+"/new/choose");
        if(id=="info-copy") {
            const auto text=bug_report::summary(report_facts());
            SDL_SetClipboardText(text.c_str());
            info_message=localization::catalog().ui("settings_info_copied")+"\n"+text;
        }
        if(id=="feedback-text")open_page("https://srw64.dreamquest.club/"+update::site_language(localization::catalog().locale)+"/story/");
        if(id.starts_with("autosave")) {
            auto c=save_store::settings();
            if(id.starts_with("autosave:"))c.autosave=id=="autosave:on";
            else if(id.starts_with("autosave-intermission:"))c.intermission=unsigned(std::stoi(id.substr(22)));
            else if(id.starts_with("autosave-turn:"))c.turn=unsigned(std::stoi(id.substr(14)));
            save_store::set_settings(c);
        }
        if(id=="save-export") {
#ifdef __ANDROID__
            if(save_export_pending)return;
#endif
            std::string error;const auto files=save_store::export_all(error);
#ifdef __ANDROID__
            if(error.empty() && files.size()==4) {
                save_export_pending=android_export_saves(files.front().parent_path().string());
                save_message=localization::catalog().ui(save_export_pending?"settings_save_export_choose":"settings_save_export_failed");
            } else save_message=error.empty()?localization::catalog().ui("settings_save_export_failed"):error;
#else
            save_message=error.empty()?localization::catalog().ui("settings_save_exported"):error;
            if(const auto at=save_message.find("{n}");at!=std::string::npos)save_message.replace(at,3,std::to_string(files.size()));
#endif
        }
        if(id=="save-import-refresh") {
#ifdef __ANDROID__
            android_call("syncImport");   // the player's folder's import/ into the library's
#endif
            // Read it now: the list is part of the window's stamp, so a rebuild follows only
            // when it changed.
            save_candidates=save_store::import_candidates();save_candidates_read=true;save_message.clear();save_force.clear();
        }
#ifdef __ANDROID__
        if(id=="save-folder-choose")android_call("choosePlayerFolder");
        if(id=="save-folder-open")open_folder(android_player_folder());
#endif
        if(id.starts_with("save-import:") && id.size()>14) {
            const unsigned index=unsigned(id[12]-'0');const auto file=id.substr(14);
            bool intact=false;
            for(const auto& f:save_candidates)if(f.value("file",std::string())==file && index<f.value("slots",nlohmann::json::array()).size())
                intact=f.at("slots")[index].value("intact",false);
            if(!intact && save_force!=id){save_force=id;save_message=localization::catalog().ui("settings_save_import_warning");return;}
            std::string error;
            const auto number=save_store::import_slot(file,index,!intact,error);
            save_force.clear();
            save_message=number?localization::catalog().ui("settings_save_imported"):error;
            if(const auto at=save_message.find("{n}");number && at!=std::string::npos)save_message.replace(at,3,std::to_string(*number));
        }
    } catch(const std::exception& error){notices::post("settings-error",error.what());}
}
// Newly pressed N64 buttons on the battle page, from the keyboard table in
// dispatch() or from the controller. One binding for both:
// pad/stick move the focus by rows (Tab through every control), A or START activates
// it, B goes back, L opens the weapon list, R the spirits, C-down toggles the battle
// animation, C-left swaps 回避 and 防御.
void battle_buttons(uint32_t pressed,bool tab) {
    if(!battle_doc || !battle_request.value("visible",false) || settings_open)return;
    if(battle_request.value("style",std::string())=="hd" && !touch_battle_layout()){battle_hd_buttons(pressed);return;}
    const bool spirits=battle_request.value("spirit_menu",false);
    if(pressed&0x4000){choose("battle-back");return;}
    // The touch layout: the stick's left and right pick the response; the page's other
    // buttons are touch buttons now (touch_pad.hpp BattlePage).
    if(touch_battle_layout() && !spirits && (pressed&(0x0F00|(0xFu<<16)))) {
        if(battle_request.value("mode",0)==2 && (pressed&(0x0300|(0xCu<<16)))) {
            static constexpr const char* responses[]={"battle-counter","battle-evade","battle-defend"};
            const int now=battle_request.value("response",0),step=(pressed&(0x0200|(4u<<16)))?-1:1;
            choose(responses[std::clamp(now+step,0,2)]);
        }
        return;
    }
    if(!spirits) {
        if(pressed&0x0020){choose("battle-weapon");return;}
        if(pressed&0x0010){choose("battle-spirits");return;}
        if(pressed&(0x0004|input::pad_animation)){choose("battle-animation");return;}
        // C-left (the Deck's X) swaps 回避 and 防御 when an enemy attacks, as the modern
        // games' one-button guard switch; from 反撃 it goes to 回避. It never goes back to
        // 反撃, which opens the weapon list.
        if((pressed&0x0002) && battle_request.value("mode",0)==2) {
            choose(battle_request.value("response",0)==1?"battle-defend":"battle-evade");return;
        }
    }
    // The spirit list: left and right, or L and R, show another pilot of the crew; up and
    // down go through that pilot's commands and 戻る.
    if(spirits && !tab && (pressed&(0x0030|0x0300|(0xCu<<16)))) {
        battle_spirit_switch(pressed&(0x0020|0x0200|(1u<<18))?-1:1,true);return;
    }
    if(pressed&(0x0F00|(0xFu<<16))) {
        auto* focus=context->GetFocusElement();
        if(spirits || tab) {
            // The spirit list, and Tab anywhere, go through the controls in order.
            std::vector<Rml::Element*> items;
            if(spirits) {
                for(const auto& id:battle_spirit_rows())if(auto* e=battle_doc->GetElementById(id))items.push_back(e);
                items.push_back(battle_doc->GetElementById("battle-spirit-back"));
            } else for(const char* id:{"battle-confirm","battle-counter","battle-evade","battle-defend","battle-weapon","battle-spirits","battle-animation","battle-back"})
                if(auto* e=battle_doc->GetElementById(id))items.push_back(e);
            auto it=std::find(items.begin(),items.end(),focus);
            const int index=it==items.end()?0:int(it-items.begin());
            const bool reverse=pressed&(0x0800|0x0200|(1u<<16)|(1u<<18));
            auto* next=items[(index+(reverse?int(items.size())-1:1))%items.size()];
            next->Focus();
            if(spirits && next!=items.back())battle_spirit_row=(index+(reverse?int(items.size())-1:1))%int(items.size());
            // A crew's list can be longer than its box: the box follows the focus, and on
            // 戻る (below the box) it shows its end, where commands that cannot be cast may be.
            if(spirits) {
                if(next!=items.back())next->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
                else if(auto* list=battle_doc->GetElementById("spirit-list"))list->SetScrollTop(list->GetScrollHeight());
            }
            return;
        }
        // The page's rows: 開始, then 反撃｜回避｜防御 when an enemy attacks, then the other
        // commands. Up and down change row (up from any response reaches 開始), left and
        // right move along one. Down into the responses lands on the one chosen.
        static constexpr const char* response_ids[]={"battle-counter","battle-evade","battle-defend"};
        std::vector<std::vector<Rml::Element*>> rows;
        const auto row=[&](std::initializer_list<const char*> ids) {
            std::vector<Rml::Element*> r;
            for(const char* id:ids)if(auto* e=battle_doc->GetElementById(id))r.push_back(e);
            if(!r.empty())rows.push_back(std::move(r));
        };
        row({"battle-confirm"});row({"battle-counter","battle-evade","battle-defend"});
        row({"battle-weapon","battle-spirits","battle-animation","battle-back"});
        if(rows.empty())return;
        // Up stops at 開始 and down at the last row; a focus off the buttons goes on from the
        // button last focused (battle_sync keeps it there), not from the first row.
        size_t y=0,x=0;bool found=false;
        for(size_t r=0;r<rows.size();++r)for(size_t c=0;c<rows[r].size();++c)if(rows[r][c]==focus){y=r;x=c;found=true;}
        if(!found)for(size_t r=0;r<rows.size();++r)for(size_t c=0;c<rows[r].size();++c)if(rows[r][c]->GetId()==battle_focus){y=r;x=c;}
        const auto focus_at=[&](size_t r,size_t c){battle_focus=rows[r][c]->GetId();rows[r][c]->Focus();};
        const int dy=pressed&(0x0800|(1u<<16))?-1:pressed&(0x0400|(1u<<17))?1:0;
        const int dx=dy?0:pressed&(0x0200|(1u<<18))?-1:1;
        if(dy) {
            if((dy<0 && y==0) || (dy>0 && y+1==rows.size())){focus_at(y,x);return;}
            y+=dy;x=0;
            if(rows[y][0]->GetId()==response_ids[0])
                if(auto* chosen=battle_doc->GetElementById(response_ids[std::clamp(battle_request.value("response",0),0,2)]))
                    x=size_t(std::find(rows[y].begin(),rows[y].end(),chosen)-rows[y].begin())%rows[y].size();
        } else x=size_t(std::clamp(int(x)+dx,0,int(rows[y].size())-1));
        focus_at(y,x);return;
    }
    if(pressed&(0x8000|0x1000)) {
        auto* focus=context->GetFocusElement();
        choose(focus && focus->GetId().starts_with("battle-")?focus->GetId():"battle-confirm");
    }
}
// The frame-rate readout (settings show_fps): the game's frames per second and the longest
// frame over the last half second (frame_rate.hpp), in the top right corner.
// A player's screenshot (graphics.hpp): the touch controls and the frame-rate readout leave
// the screen first. Once a draw has gone by without them the shot is armed, and they come
// back when the present has taken it.
enum class Shot : uint8_t {None, Clearing, Armed} shot_stage=Shot::None;
uint64_t shot_draws_at=0;
std::atomic<uint64_t> ui_draws{0};
bool shot_clearing(){return shot_stage!=Shot::None;}
void shot_sync() {
    if(shot_stage==Shot::None && srw64_take_screenshot_request()){shot_stage=Shot::Clearing;shot_draws_at=ui_draws.load();}
    // Two draws: one may have begun before the controls were closed.
    else if(shot_stage==Shot::Clearing && ui_draws.load()>=shot_draws_at+2){srw64_arm_screenshot();shot_stage=Shot::Armed;}
    else if(shot_stage==Shot::Armed && !srw64_screenshot_armed())shot_stage=Shot::None;
}
Rml::ElementDocument* fps_doc{};
// Each time the readout's document is made or closed: the screen keeper (graphics.cpp) draws
// once more then, the readout not counting as a page that is up (shown()).
std::atomic<uint64_t> fps_changes{0};
std::string fps_stamp;
struct {double at=-1;uint64_t lists=0,presents=0;std::string text;} fps_window;
void fps_sync() {
    if(!settings::show_fps()){if(fps_doc)++fps_changes;document_close(fps_doc);fps_stamp.clear();fps_window.at=-1;return;}
    if(shot_clearing()){if(fps_doc)++fps_changes;document_close(fps_doc);fps_stamp.clear();return;}
    const double now=system.GetElapsedTime();
    const uint64_t lists=frame_rate::lists.load(),presents=frame_rate::presents.load();
    if(fps_window.at<0){fps_window={now,lists,presents,""};frame_rate::longest_us.exchange(0);}
    else if(now-fps_window.at>=0.5) {
        const double fps=double(lists-fps_window.lists)/(now-fps_window.at);
        const double shown=double(presents-fps_window.presents)/(now-fps_window.at);
        const unsigned longest=unsigned(std::lround(frame_rate::longest_us.exchange(0)/1000.0));
        char text[64];
        // The frames shown: the game's own 30, or more when RT64 interpolates (settings_refresh).
        std::snprintf(text,sizeof text,"%.0f FPS · %u ms",std::max(shown,fps),longest);
        fps_window={now,lists,presents,text};
    }
    const std::string stamp=fps_window.text+frame_stamp();
    if(stamp!=fps_stamp){document_close(fps_doc);fps_stamp=stamp;if(!fps_window.text.empty())fps_doc=document("<div id='fps'>"+escape(fps_window.text)+"</div>",false,true);++fps_changes;}
    if(fps_doc)fps_doc->PullToFront();
}
// The corner tag (corner_toast), 1.5 s after each toggle. The phone's own 2x button shows the state.
Rml::ElementDocument* speed_doc{};
std::string speed_stamp;
double speed_toast_until=0;
bool touch_active();
void speed_sync() {
    const double now=system.GetElapsedTime();
    if(speed_toast_pending){speed_toast_pending=false;speed_toast_until=now+1.5;}
    const bool shown=now<speed_toast_until && !touch_active();
    const std::string text=shown && !speed_toast_key.empty()?localization::catalog().ui(speed_toast_key):std::string();
    const std::string stamp=text+frame_stamp();
    if(stamp!=speed_stamp){document_close(speed_doc);speed_stamp=stamp;if(!text.empty())speed_doc=document("<div id='speed-toast'>"+escape(text)+"</div>",false,true);}
    if(speed_doc)speed_doc->PullToFront();
}
// Touch controls by scene on a phone (touch_pad.hpp, docs/design/touch-controls.md), or
// with SRW64_TOUCH_PAD=1 on a touch screen anywhere (finger events only: the mouse does not
// press them; a Windows test can inject touches). They show from the first touch and hide when
// a controller or the keyboard plays. Android's back key (SDL_ANDROID_TRAP_BACK_BUTTON,
// graphics.cpp) is B while held.
bool touch_supported() {
#ifdef __ANDROID__
    return true;
#else
    static const bool on=std::getenv("SRW64_TOUCH_PAD") && std::string(std::getenv("SRW64_TOUCH_PAD"))=="1";
    return on;
#endif
}
bool touch_shown=true,touch_back=false,touch_mouse_eaten=false;
touch_pad::SceneId touch_scene_id=touch_pad::SceneId::Other;
touch_pad::Scene touch_controls=touch_pad::scene(touch_pad::SceneId::Other);
uint64_t touch_controls_revision{};
touch_pad::Fingers touch_fingers;
std::atomic<uint32_t> touch_held{0};
Rml::ElementDocument* touch_doc{};
std::string touch_stamp;
// A press shorter than a frame still reaches the game: what a quick tap or the back key
// let go stays pressed until 80 ms after it went down.
constexpr uint64_t touch_min_ms=80;
std::map<int64_t,uint64_t> touch_down_at;
uint64_t touch_back_at=0;
std::atomic<uint32_t> touch_linger{0};
std::atomic<uint64_t> touch_linger_until{0};
void touch_keep(uint32_t bits,uint64_t down_at) {
    const uint64_t now=SDL_GetTicks64();
    const uint64_t until=down_at+touch_min_ms;
    if(!bits || now>=until)return;
    const auto previous_until=touch_linger_until.load();
    const auto previous=now<previous_until?touch_linger.load():0u;
    touch_linger=previous|bits;
    touch_linger_until=std::max(until,previous_until);
}
bool touch_active(){return touch_supported() && touch_shown && touch_scene_id!=touch_pad::SceneId::Hidden;}
void set_pad_mode(bool on);
// Touch play hints the controller in the Steam Deck's names; a real controller's family
// comes back when it plays.
bool touch_family=false;
uint8_t touch_saved_family=0;
void touch_hints(bool touching) {
    if(touching) {
        if(!touch_family){touch_saved_family=input::pad_family;input::pad_family=1;touch_family=true;}
        set_pad_mode(true);
    } else if(touch_family){input::pad_family=touch_saved_family;touch_family=false;}
}
// The layout screen (docs/design/touch-controls.md §8): its working copy while it is open.
std::optional<touch_pad::Editor> touch_editor;
bool touch_edit_on(){return touch_editor.has_value();}
touch_pad::Layout touch_layout() {
    float ddpi=0;
    const float mm=SDL_GetDisplayDPI(0,&ddpi,nullptr,nullptr)==0 && ddpi>0?ddpi/25.4f:pixel_ratio*96/25.4f;
    return touch_pad::layout(float(pixels_w),float(pixels_h),mm,touch_editor?touch_editor->customs():settings::touch_customs());
}
// The scene: our all-touch windows, our pages, or the game's own; with fixed buttons
// (touch_pad::by_scene off) its fixed counterpart.
touch_pad::SceneId touch_scene_by_kind() {
    if(settings_open || library_open)return touch_pad::SceneId::Hidden;
    if(battle_request.value("visible",false))
        return battle_request.value("spirit_menu",false)?touch_pad::SceneId::BattleSpirits:touch_pad::SceneId::BattlePage;
    if(names::request().visible || link_request.visible ||
       intermission_request.value("visible",false) || upgrade_request.value("visible",false) || parts_request.value("visible",false) ||
       ability_request.value("visible",false) || swap_request.value("visible",false) || save_request.value("visible",false) ||
       title_request.value("visible",false))return touch_pad::SceneId::Page;
    // The game's own scene, as the input callback saw it (touch_scene.hpp).
    return touch_pad::SceneId(touch_scene::current().load());
}
touch_pad::SceneId touch_scene_now() {
    const auto id=touch_scene_by_kind();
    return touch_pad::by_scene?id:touch_pad::fixed(id);
}
void touch_publish(){touch_held=touch_fingers.buttons()|(touch_back?touch_pad::bits::B:0);}
// Our pre-battle page lays itself out for touch while the touch controls show (buttons by scene only).
bool touch_battle_layout(){return touch_pad::by_scene && touch_supported() && touch_shown;}
// Does the mouse SDL makes from a finger belong to the controls (not to a page under them)?
bool touch_owns_point(float x,float y) {
    const auto layout=touch_layout();const auto& scene=touch_controls;
    return touch_pad::hit(layout,scene,x,y) || touch_pad::in_stick_area(layout,scene,x,y) || scene.tap_primary;
}
// The title's entries (Library, the battle viewer, MOD; the campaign box) sit in the title
// picture's corners, where on a wide phone the default controls overlap them: the B button
// covered most of MOD at 16:9 (Seeker, 2026-11-20). A finger on one of them is the page's,
// whatever control is drawn over it.
bool title_entry_at(float x,float y) {
    for(auto* doc:{home_doc,mini_doc}) {
        if(!doc || !doc->IsVisible())continue;
        for(auto* e=context->GetElementAtPoint({x,y},nullptr,doc);e && e!=doc;e=e->GetParentNode())
            if(e->GetTagName()=="button")return true;
    }
    return false;
}
// Through sdl2-compat the back key has no scancode and SDL3's keycode (0x4000011A, SDL2's
// SDLK_AC_BACK is 0x4000010E).
bool touch_back_key(const SDL_Event& event) {
    return event.key.keysym.scancode==SDL_SCANCODE_AC_BACK || event.key.keysym.sym==SDLK_AC_BACK || event.key.keysym.sym==SDL_Keycode(0x4000011A);
}
Rml::ElementDocument* touch_bar_doc{};
std::string touch_bar_stamp,touch_edit_ask;   // the question up: "save", "cancel", "reset" or none
bool touch_edit_folded=false,touch_edit_pressed=false;
unsigned touch_bar_serial=0;
void touch_edit_back(){touch_edit_ask=touch_edit_ask.empty()?"cancel":"";++touch_bar_serial;}
// The pointer SDL makes from the first finger moves the controls, as a mouse does on a
// desktop with SRW64_TOUCH_PAD=1. What lands on the bar is the bar's.
bool touch_edit_event(const SDL_Event& event) {
    switch(event.type) {
    case SDL_FINGERDOWN: case SDL_FINGERMOTION: case SDL_FINGERUP:
        return true;
    case SDL_MOUSEBUTTONDOWN: {
        const int x=int(event.button.x*pixel_ratio),y=int(event.button.y*pixel_ratio);
        const auto* over=context->GetElementAtPoint({float(x),float(y)});
        if(touch_bar_doc && over && over!=touch_bar_doc && over->GetOwnerDocument()==touch_bar_doc)return false;
        if(event.button.button==SDL_BUTTON_LEFT && touch_edit_ask.empty()){touch_editor->press(touch_layout(),float(x),float(y));touch_edit_pressed=true;}
        return true;
    }
    case SDL_MOUSEMOTION:
        if(!touch_edit_pressed)return false;
        touch_editor->move(touch_layout(),event.motion.x*pixel_ratio,event.motion.y*pixel_ratio);
        return true;
    case SDL_MOUSEBUTTONUP:
        if(!touch_edit_pressed)return false;
        touch_edit_pressed=false;touch_editor->release();
        return true;
    case SDL_KEYDOWN:
        if(!event.key.repeat && (touch_back_key(event) || event.key.keysym.sym==SDLK_ESCAPE))touch_edit_back();
        return true;
    case SDL_KEYUP:
        return true;
    default:
        return false;
    }
}
// The controls' events; true when they took them.
bool touch_event(const SDL_Event& event) {
    if(!touch_supported())return false;
    if(touch_editor)return touch_edit_event(event);
    switch(event.type) {
    case SDL_FINGERDOWN: {
        touch_shown=true;touch_hints(true);
        if(!touch_active() || title_entry_at(event.tfinger.x*pixels_w,event.tfinger.y*pixels_h) || !touch_fingers.down(touch_layout(),touch_controls,event.tfinger.fingerId,
                                                  event.tfinger.x*pixels_w,event.tfinger.y*pixels_h))return false;
        touch_down_at[event.tfinger.fingerId]=SDL_GetTicks64();
        touch_publish();return true;
    }
    case SDL_FINGERMOTION:
        if(!touch_fingers.move(touch_layout(),touch_controls,event.tfinger.fingerId,event.tfinger.x*pixels_w,event.tfinger.y*pixels_h))return false;
        touch_publish();return true;
    case SDL_FINGERUP: {
        const uint32_t before=touch_fingers.buttons();
        // A button that opens one of our pages does it when let go on it.
        if(const auto* finger=touch_fingers.find(event.tfinger.fingerId);finger && finger->kind==touch_pad::Fingers::Kind::Button) {
            const auto& action=touch_controls[finger->slot];
            if(!action.command.empty() && touch_pad::hit(touch_layout(),touch_controls,event.tfinger.x*pixels_w,event.tfinger.y*pixels_h)==finger->slot)
                choose(std::string(action.command));
        }
        // A button with a long press, let go before it: its own keys now, briefly.
        const auto* lifted=touch_fingers.find(event.tfinger.fingerId);
        const uint32_t short_press=lifted?lifted->on_release:0;
        if(!touch_fingers.up(event.tfinger.fingerId))return false;
        touch_keep(before&~touch_fingers.buttons(),touch_down_at[event.tfinger.fingerId]);
        if(short_press)touch_keep(short_press,SDL_GetTicks64());
        touch_down_at.erase(event.tfinger.fingerId);
        touch_publish();return true;
    }
    // The mouse SDL makes from the first finger: not for the pages under the controls.
    case SDL_MOUSEBUTTONDOWN:
        if(event.button.which!=SDL_TOUCH_MOUSEID || !touch_active() || !touch_owns_point(event.button.x*pixel_ratio,event.button.y*pixel_ratio) ||
           title_entry_at(event.button.x*pixel_ratio,event.button.y*pixel_ratio))return false;
        touch_mouse_eaten=true;return true;
    case SDL_MOUSEMOTION:
        return event.motion.which==SDL_TOUCH_MOUSEID && touch_mouse_eaten;
    case SDL_MOUSEBUTTONUP:
        if(event.button.which!=SDL_TOUCH_MOUSEID || !touch_mouse_eaten)return false;
        touch_mouse_eaten=false;return true;
    case SDL_KEYDOWN: case SDL_KEYUP:
        if(touch_back_key(event)) {
            if(event.type==SDL_KEYDOWN && !event.key.repeat)touch_back_at=SDL_GetTicks64();
            if(event.type==SDL_KEYUP && touch_back)touch_keep(touch_pad::bits::B,touch_back_at);
            touch_back=event.type==SDL_KEYDOWN;touch_publish();return true;
        }
        if(event.type==SDL_KEYDOWN && event.key.windowID)touch_shown=false;
        break;
    case SDL_CONTROLLERBUTTONDOWN:
        touch_shown=false;break;
    case SDL_CONTROLLERAXISMOTION:
        if(std::abs(int(event.caxis.value))>input::axis_threshold)touch_shown=false;
        break;
    default:break;
    }
    if(!touch_shown){touch_hints(false);if(!touch_fingers.empty()){touch_fingers.clear();touch_publish();}}
    return false;
}
// A label's size in a button: CJK a whole em, Latin about half, so it fits the width.
float touch_label_size(const std::string& text,float room,float largest) {
    float ems=0,widest=0;
    for(size_t i=0;i<text.size();){const auto c=uint8_t(text[i]);const int n=c<0x80?1:c<0xE0?2:c<0xF0?3:4;
        if(c=='\n'){widest=std::max(widest,ems);ems=0;}else ems+=n==1?.58f:1.f;i+=n;}
    widest=std::max(widest,ems);
    return std::min(largest,widest>0?room/widest:largest);
}
std::string touch_px(float v){return std::to_string(int(std::lround(v)))+"px";}
// Physical sizes: pixels, whatever the interface size.
std::string touch_face(bool down,float mm) {
    char fill[16];std::snprintf(fill,sizeof fill,"#ffffff%02x",int((down?.44f:.18f)*255));
    return std::string("background-color:")+fill+";box-sizing:border-box;border-width:"+touch_px(.35f*mm)+";border-color:#ffffff99;color:#ffffffe0;text-align:center;font-weight:bold;";
}
// The fixed D-pad (user, 2026-10-09); `more` is style for the layout screen.
std::string touch_dpad_rml(const touch_pad::Layout& layout,uint32_t held,const std::string& more={}) {
    const float cell=layout.dpad_cell,mm=layout.mm;
    const struct {uint32_t bit;float dx,dy;int turn;} arrows[]={{touch_pad::bits::Up,0,-1,0},{touch_pad::bits::Down,0,1,180},
        {touch_pad::bits::Left,-1,0,270},{touch_pad::bits::Right,1,0,90},{0,0,0,0}};
    std::string body;
    for(const auto& a:arrows) {
        const float x=layout.rest_x+(a.dx-.5f)*cell,y=layout.rest_y+(a.dy-.5f)*cell;
        body+="<div style='position:absolute;left:"+touch_px(x)+";top:"+touch_px(y)+";width:"+touch_px(cell)+";height:"+touch_px(cell)+";border-radius:"+touch_px(mm)+";"+
            touch_face(a.bit && (held&a.bit),mm)+"font-size:"+touch_px(cell*.4f)+";line-height:"+touch_px(cell-.7f*mm)+";"+more+"'>";
        if(a.bit)body+="<div style='transform:rotate("+std::to_string(a.turn)+"deg);'>&#x25B2;</div>";
        body+="</div>";
    }
    return body;
}
std::string touch_slot_text(const touch_pad::Action& action) {
    // The speed button names the speed now (1×, 2×, ...).
    std::string text=action.command=="speed-toggle"?std::to_string(settings::game_speed_level())+"×":label(std::string(action.label));
    if(action.command=="battle-animation")text+=" "+label(battle_request.value("animation",true)?"battle_on":"battle_off");
    return text;
}
std::string touch_slot_rml(const touch_pad::Layout& layout,const touch_pad::Scene& scene,size_t i,bool down,const std::string& more={},const std::string& also={}) {
    const auto& action=scene.slots[i];
    const auto& place=layout.slots[i];
    const float mm=layout.mm,w=place.round?2*place.r:place.w,h=place.round?2*place.r:place.h;
    const auto text=touch_slot_text(action)+(also.empty()?"":"\n"+also);
    const float size=touch_label_size(text,w*(place.round?.76f:.86f),(place.round?(i==size_t(touch_pad::Slot::Primary)?3.8f:2.8f)*mm*place.scale:std::min(2.4f*mm*place.scale,h*.5f)));
    const auto lines=1+std::count(text.begin(),text.end(),'\n');
    std::string caption=escape(text);
    if(lines>1) {
        for(size_t at=0;(at=caption.find('\n',at))!=std::string::npos;at+=5)caption.replace(at,1,"<br/>");
        caption="<div style='padding-top:"+touch_px((h-lines*size*1.15f)/2)+";line-height:"+touch_px(size*1.15f)+";'>"+caption+"</div>";
    }
    return "<div style='position:absolute;left:"+touch_px(place.x-w/2)+";top:"+touch_px(place.y-h/2)+";width:"+touch_px(w)+";height:"+touch_px(h)+";border-radius:"+touch_px(h/2)+";"+
           touch_face(down,mm)+(action.command=="battle-confirm"?"background-color:#1fb85ac0;":"")+
           // The speed button is amber while above 1x.
           (action.command=="speed-toggle" && settings::game_speed_double()?"background-color:#d89a1ec0;":"")+"font-size:"+touch_px(size)+";line-height:"+touch_px(h-.7f*mm)+";white-space:nowrap;"+more+"'>"+caption+"</div>";
}
void touch_edit_size(unsigned percent,Rml::Element* slider) {
    // The slider also says its value when it is built: that changes nothing.
    if(!touch_editor || touch_editor->scale()==percent)return;
    touch_editor->set_scale(percent);
    if(auto* value=slider->GetOwnerDocument()->GetElementById("touch-edit-size-value"))value->SetInnerRML(std::to_string(touch_editor->scale())+"%");
}
void touch_edit_close(bool keep) {
    if(keep)settings::set_touch_customs(touch_editor->customs());
    touch_editor.reset();touch_edit_ask.clear();touch_edit_folded=touch_edit_pressed=false;
    settings_focus="touch-layout-open";settings_release.hold();input.clear();
}
void touch_edit_choose(const std::string& id) {
    if(id=="touch-layout-open"){touch_editor.emplace(settings::touch_customs());touch_edit_ask.clear();touch_edit_folded=touch_edit_pressed=false;input.clear();return;}
    if(!touch_editor)return;
    ++touch_bar_serial;
    if(id=="touch-edit-save")touch_edit_ask="save";
    else if(id=="touch-edit-cancel")touch_edit_ask="cancel";
    else if(id=="touch-edit-reset")touch_edit_ask="reset";
    else if(id=="touch-edit-no")touch_edit_ask.clear();
    else if(id=="touch-edit-yes") {
        if(touch_edit_ask=="reset"){touch_editor->reset();touch_edit_ask.clear();}
        else touch_edit_close(touch_edit_ask=="save");
    }
    else if(id=="touch-edit-grid")touch_editor->grid=!touch_editor->grid;
    else if(id=="touch-edit-fold")touch_edit_folded=!touch_edit_folded;
}
// The name of what the size slider changes.
std::string touch_edit_name() {
    const auto chosen=touch_editor->selected();
    if(!chosen)return label("touch_edit_all");
    if(*chosen==touch_pad::dpad_control)return label("touch_edit_dpad");
    const auto also=touch_pad::dialogue_label(*chosen);
    return touch_slot_text(touch_pad::edit_scene().slots[*chosen])+(also.empty()?"":" / "+label(std::string(also)));
}
// The bar in the middle of the screen: save, cancel and defaults, white so they cannot be
// missed, each asked again first (a player, 2026-11-07), and the chosen control's size. It
// gets out of the way while a control is dragged, or folded up, for a control left under it.
void touch_edit_bar(const touch_pad::Layout& layout) {
    const auto& edit=*touch_editor;
    const auto chosen=edit.selected();
    const float mm=layout.mm;
    const std::string stamp=frame_stamp()+"/"+std::to_string(touch_bar_serial)+"/"+touch_edit_ask+"/"+std::to_string(edit.dragging())+"/"+std::to_string(touch_edit_folded)+"/"+
        std::to_string(chosen?int(*chosen):-1)+"/"+std::to_string(edit.grid)+"/"+localization::catalog().locale+"/"+std::to_string(mm);
    if(stamp==touch_bar_stamp){if(touch_bar_doc)touch_bar_doc->PullToFront();return;}
    touch_bar_stamp=stamp;document_close(touch_bar_doc);
    if(edit.dragging())return;
    const float em=2.7f*mm;
    const auto box=[&](float w,float h){
        return "style='font-size:"+touch_px(em)+";left:"+touch_px((layout.width-w)/2)+";top:"+touch_px((layout.height-h)/2)+";width:"+touch_px(w)+";height:"+touch_px(h)+";'";
    };
    const float wide=std::min(layout.width-4*mm,31*em);
    std::string body;
    if(!touch_edit_ask.empty()) {
        body="<div class='tl-bar' "+box(std::min(wide,24*em),8.5f*em)+"><p class='tl-ask'>"+label("touch_edit_ask_"+touch_edit_ask)+"</p><div class='tl-main'>"+
            button("touch-edit-yes",label("touch_edit_yes"))+button("touch-edit-no",label("touch_edit_no"))+"</div></div>";
    } else if(touch_edit_folded) {
        body="<div class='tl-bar' style='font-size:"+touch_px(em)+";left:"+touch_px((layout.width-9*em)/2)+";top:0;width:"+touch_px(9*em)+";height:"+touch_px(4*em)+";'><div class='tl-tools' style='margin-top:0;'>"+
            button("touch-edit-fold",label("touch_edit_unfold"),false,false,"tl-unfold")+"</div></div>";
    } else {
        const std::string percent=std::to_string(edit.scale());
        body="<div class='tl-bar' "+box(wide,9.8f*em)+"><p>"+label("touch_edit_hint")+"</p><div class='tl-main'>"+
            button("touch-edit-save",label("touch_edit_save"))+button("touch-edit-cancel",label("touch_edit_cancel"))+button("touch-edit-reset",label("touch_edit_reset"))+
            "</div><div class='tl-tools'><div class='tl-name fit'>"+escape(touch_edit_name())+"</div>"
            "<input id='touch-edit-size' type='range' min='"+std::to_string(touch_pad::min_scale)+"' max='"+std::to_string(touch_pad::max_scale)+"' step='"+std::to_string(touch_pad::scale_step)+"' value='"+percent+"'/>"
            "<span id='touch-edit-size-value'>"+percent+"%</span>"+
            button("touch-edit-grid",label("touch_edit_grid"),edit.grid)+button("touch-edit-fold",label("touch_edit_fold"))+"</div></div>";
    }
    touch_bar_doc=document(body,false,true);
    touch_bar_doc->PullToFront();
}
// Every control at once, on a dim screen, whatever the scene.
void touch_edit_sync() {
    const auto& edit=*touch_editor;
    const auto layout=touch_layout();
    const auto scene=touch_pad::edit_scene();
    const auto chosen=edit.selected();
    const float mm=layout.mm;
    std::string stamp=frame_stamp()+"/"+std::to_string(mm)+"/"+localization::catalog().locale+"/"+std::to_string(chosen?int(*chosen):-1)+"/"+std::to_string(edit.grid)+"/"+std::to_string(settings::game_speed_level());
    for(const auto& c:edit.customs())stamp+="/"+std::to_string(c.moved)+","+std::to_string(int(c.x*layout.width))+","+std::to_string(int(c.y*layout.height))+","+std::to_string(c.scale);
    if(stamp!=touch_stamp) {
        touch_stamp=stamp;document_close(touch_doc);
        std::string body="<div style='position:absolute;left:0;top:0;width:100%;height:100%;background-color:#070a16a0;'>";
        if(edit.grid) {
            const float step=touch_pad::grid_mm*mm;
            for(float x=step;x<layout.width;x+=step)body+="<div style='position:absolute;left:"+touch_px(x)+";top:0;width:1px;height:100%;background-color:#ffffff24;'></div>";
            for(float y=step;y<layout.height;y+=step)body+="<div style='position:absolute;left:0;top:"+touch_px(y)+";width:100%;height:1px;background-color:#ffffff24;'></div>";
        }
        const auto look=[&](size_t control) {
            return chosen==control?"border-color:#ffd75e;border-width:"+touch_px(.7f*mm)+";":std::string();
        };
        body+=touch_dpad_rml(layout,0,look(touch_pad::dpad_control));
        for(size_t i=0;i<touch_pad::slot_count;++i) {
            const auto also=touch_pad::dialogue_label(i);
            body+=touch_slot_rml(layout,scene,i,false,look(i),also.empty()?std::string():label(std::string(also)));
        }
        touch_doc=document(body+"</div>",false,true);
    }
    if(touch_doc)touch_doc->PullToFront();
    touch_edit_bar(layout);
}
void touch_sync() {
    // Something closed the settings under the layout screen: nothing kept.
    if(touch_editor && !settings_open)touch_editor.reset();
    if(touch_editor){touch_edit_sync();return;}
    if(touch_bar_doc || !touch_bar_stamp.empty()){document_close(touch_bar_doc);touch_bar_stamp.clear();touch_stamp.clear();}
    touch_scene_id=touch_scene_now();
    // Off the screen for a screenshot; the fingers keep their state.
    if(touch_active() && shot_clearing()){document_close(touch_doc);touch_stamp.clear();return;}
    if(!touch_active()) {
        if(!touch_fingers.empty()){touch_fingers.clear();touch_publish();}
        document_close(touch_doc);touch_stamp.clear();return;
    }
    const auto reader=dialogue::reading_controls();
    auto reading=reader.skipping?touch_pad::Reading::Skipping:!reader.active?touch_pad::Reading::Inactive:
        reader.history_open?touch_pad::Reading::History:touch_pad::Reading::Active;
    // A skip runs through closed boxes and map transitions too.
    if(reader.skipping)touch_scene_id=touch_pad::SceneId::FixedDialogue;
    // Hold to fast-forward runs across lines: between two of them the box closes, for a few
    // frames or for seconds while the script moves units, and the scene falls to the map's
    // controls, whose button in that place is another; reconcile() then blocked the held
    // finger and fast-forward stopped after one line (a player, 2026-10-15). While that
    // finger stays down and the story still runs, the dialogue controls stay; once the
    // player has the map again the finger is blocked as before, so R2 never reaches it.
    const bool holding_fast=touch_fingers.pressed(touch_pad::Slot::Arc3) &&
        touch_controls[touch_pad::Slot::Arc3].label=="touch_hold_fast";
    if(holding_fast && touch_scene::story_running().load() &&
       !(touch_scene_id==touch_pad::SceneId::FixedDialogue && reading!=touch_pad::Reading::Inactive)) {
        touch_scene_id=touch_pad::SceneId::FixedDialogue;reading=touch_pad::Reading::Active;
    }
    auto next_controls=touch_pad::scene(touch_scene_id,reading);
    // The quick load key only where the game takes it: on the map and in a battle.
    if(!quick_load::usable())next_controls.slots[size_t(touch_pad::Slot::Load)]={};
    if(!(next_controls==touch_controls)) {
        touch_fingers.reconcile(touch_controls,next_controls);touch_controls=next_controls;
        touch_linger=0;touch_linger_until=0;++touch_controls_revision;touch_publish();
    }
    // A button held long_press_ms holds its long keys instead (touch_pad::Action).
    for(const auto& [id,down_at]:touch_down_at)
        if(SDL_GetTicks64()>=down_at+touch_pad::long_press_ms && touch_fingers.lengthen(touch_controls,id))touch_publish();
    const auto layout=touch_layout();
    const auto& scene=touch_controls;
    const auto* stick=touch_fingers.stick();
    const float mm=layout.mm;
    std::string stamp=frame_stamp()+"/"+std::to_string(mm)+"/"+std::to_string(int(touch_scene_id))+"/"+localization::catalog().locale+"/"+
        std::to_string(touch_fingers.buttons())+"/"+std::to_string(settings::touch_opacity())+"/"+std::to_string(touch_controls_revision)+"/"+
        std::to_string(settings::game_speed_level());
    for(size_t i=0;i<touch_pad::slot_count;++i)stamp+=touch_fingers.pressed(touch_pad::Slot(i))?'1':'0';
    if(stick)stamp+="/"+std::to_string(int(stick->cx))+","+std::to_string(int(stick->cy))+","+std::to_string(int(stick->x/mm))+","+std::to_string(int(stick->y/mm));
    if(stamp==touch_stamp){if(touch_doc)touch_doc->PullToFront();return;}
    touch_stamp=stamp;document_close(touch_doc);
    std::string body="<div style='position:absolute;left:0;top:0;width:100%;height:100%;opacity:"+std::to_string(settings::touch_opacity()/100.f)+";'>";
    if(scene.stick!=touch_pad::Stick::None)body+=touch_dpad_rml(layout,touch_fingers.buttons());
    for(size_t i=0;i<touch_pad::slot_count;++i)
        if(scene.slots[i].filled())body+=touch_slot_rml(layout,scene,i,touch_fingers.pressed(touch_pad::Slot(i)));
    body+="</div>";
    touch_doc=document(body,false,true);
    touch_doc->PullToFront();
}
void notices_sync() {
    const double now=system.GetElapsedTime();
    while(!banners.empty() && banners.front().until<=now)banners.pop_front();
    {std::lock_guard lock(notice_mutex);while(!notices_pending.empty() && banners.size()<3){banners.push_back({notices_pending.front().at("text"),now+6});notices_pending.pop_front();}}
    std::string stamp,body="<div id='notices'>";
    for(const auto& b:banners){stamp+=b.text+std::to_string(b.until);body+="<div class='banner'>"+escape(b.text)+"</div>";}
    body+="</div>";
    if(stamp!=notice_stamp){document_close(notice_doc);notice_stamp=stamp;if(!banners.empty())notice_doc=document(body,false,true);}
    if(notice_doc)notice_doc->PullToFront();
}
void initialize() {
    // The update check's state and, if the player chose it, the day's check (update_check.hpp).
    static const bool update_started=[]{update::init(SRW64_VERSION);game_version();update::check_on_start();return true;}();
    (void)update_started;
    layered=std::make_unique<LayeredRender>(rml_renderer());
    Rml::SetSystemInterface(&system);Rml::SetRenderInterface(layered.get());
    if(!Rml::Initialise())throw std::runtime_error("Cannot initialize shared UI");
    initialized=true;
    Rml::RegisterPlugin(&sheet_plugin);
    Rml::Factory::RegisterElementInstancer("layer-mark",&layer_mark_instancer);
    slant_instancer=std::make_unique<SlantInstancer>();Rml::Factory::RegisterDecoratorInstancer("slant",slant_instancer.get());
    const auto bytes=[](const std::filesystem::path& file){std::ifstream input(file,std::ios::binary);return std::vector<Rml::byte>{std::istreambuf_iterator<char>(input),{}};};
    std::filesystem::path path;
    const char* font_dir=std::getenv("SRW64_FONT_DIR");
    if(const char* explicit_font=std::getenv("SRW64_UI_FONT"))path=explicit_font;
    else if(font_dir && *font_dir) {
        // The packaged fonts (tools/content/prepare_fonts.py): SC for every
        // language, TC for Traditional Chinese, SRW64 Sans JP for Japanese and Condensed
        // for English documents, the symbol font last. The text files are variable; RmlUi opens the
        // named instance of the requested weight (Normal: Regular).
        const std::filesystem::path dir(font_dir);
        path=dir/"HarmonyOS_Sans_SC.ttf";
        for(const auto* name:{"HarmonyOS_Sans_SC.ttf","HarmonyOS_Sans_TC.ttf","SRW64SansJP.ttf","HarmonyOS_Sans_Condensed.ttf","SRW64Symbols.ttf","SRW64Prompts.ttf"})
            if(!std::filesystem::is_regular_file(dir/name))throw std::runtime_error("Missing font "+(dir/name).string()+": run tools/content/prepare_fonts.py");
    }
    else for(const auto* candidate:{"/System/Library/Fonts/Supplemental/Arial Unicode.ttf","C:/Windows/Fonts/msyh.ttc","/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"})
        if(std::filesystem::is_regular_file(candidate)){path=candidate;break;}
    font=bytes(path);
    if(font.empty() || !Rml::LoadFontFace(font,"srw64-ui",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,true))
        throw std::runtime_error("Shared UI needs a CJK font: set SRW64_UI_FONT to a local TTF/OTF/TTC file");
    if(!std::getenv("SRW64_UI_FONT") && font_dir && *font_dir) {
        const std::filesystem::path dir(font_dir);
        english_font=bytes(dir/"HarmonyOS_Sans_Condensed.ttf");symbol_font=bytes(dir/"SRW64Symbols.ttf");
        if(Rml::LoadFontFace(english_font,"srw64-ui-en",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,false))
            english_font_family()="srw64-ui-en";
        traditional_font=bytes(dir/"HarmonyOS_Sans_TC.ttf");
        if(Rml::LoadFontFace(traditional_font,"srw64-ui-tc",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,false))
            traditional_font_family()="srw64-ui-tc";
        japanese_font=bytes(dir/"SRW64SansJP.ttf");
        if(Rml::LoadFontFace(japanese_font,"srw64-ui-ja",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,false))
            japanese_font_family()="srw64-ui-ja";
        if(!Rml::LoadFontFace(symbol_font,"srw64-ui-symbols",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,true))
            throw std::runtime_error("Cannot load the symbol font");
        // Button icons (tools/content/build_prompt_font.py), reached only through the tokens' PUA characters.
        prompt_font=bytes(dir/"SRW64Prompts.ttf");
        if(!Rml::LoadFontFace(prompt_font,"srw64-ui-prompts",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,true))
            throw std::runtime_error("Cannot load the button prompt font");
    }
    else if(!std::getenv("SRW64_UI_FONT") && path.filename()=="Arial Unicode.ttf")
        for(const auto* chinese:{"/System/Library/Fonts/Hiragino Sans GB.ttc"})
            if(std::filesystem::is_regular_file(chinese)) {
                chinese_font=bytes(chinese);
                if(!chinese_font.empty() && Rml::LoadFontFace(chinese_font,"srw64-ui-zh",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,false))
                    chinese_font_family()="srw64-ui-zh";
                break;
            }
    context=Rml::CreateContext("game-ui",{pixels_w,pixels_h},nullptr,&input);
    if(!context)throw std::runtime_error("Cannot create shared UI context");input.bind(*context);
    name_page=std::make_unique<NamePage>(*context,NameActions{names::select,names::choose,names::review,
        [](const std::string& path,int dp){return image_async(path,dp_pixels(dp),true);},fit_lines,wrap_element,randomizer::offer,randomizer::choose,touch_active});
    std::ofstream(output/"shared-ui.json")<<json({{"schema","srw64.shared-ui.v1"},{"backend","SDL2/RmlUi/RT64"},{"font",path.string()},{"chinese_font",chinese_font_family()},{"traditional_font",traditional_font_family()},{"japanese_font",japanese_font_family()},{"english_font",english_font_family()}}).dump(2)<<'\n';
}
bool held() {
    int count=0;const auto* keys=SDL_GetKeyboardState(&count);
    for(int i=0;i<count;++i)if(keys[i])return true;
    return debug::keyboard().held()!=0;
}
bool dispatch(SDL_Event& event);
std::array<std::string*,14> all_stamps();
// Hints follow the last input device. Switching rebuilds every page once, the way
// a language change does, so no page shows the other device's keys.
void set_pad_mode(bool on) {
    if(pad_mode==on)return;
    pad_mode=on;input::pad_hints=on;
    // The title's corner and campaign box show no keys to touch controls, and the first touch
    // turns the hints on: rebuilt then, they would lose the tap that did it.
    for(auto* stamp:all_stamps())if((stamp!=&home_stamp && stamp!=&mini_stamp) || !touch_active())stamp->clear();
}
void set_pointer_mode(bool on) {
    if(pointer_mode==on)return;
    pointer_mode=on;
    for(int i=0;i<context->GetNumDocuments();++i)context->GetDocument(i)->SetClass("pointer",on);
}
// Controller presses, with held directions repeating like a held key (400 ms, then
// every 80 ms); `repeats` marks the repeated directions.
uint32_t pad_presses(uint32_t now,uint32_t pressed,uint32_t& repeats) {
    static constexpr uint32_t directions[]={0x0800|(1u<<16),0x0400|(1u<<17),0x0200|(1u<<18),0x0100|(1u<<19)};
    static std::array<uint64_t,4> next{};
    const uint64_t ms=SDL_GetTicks64();repeats=0;
    for(size_t i=0;i<std::size(directions);++i) {
        if(pressed&directions[i])next[i]=ms+400;
        else if((now&directions[i]) && ms>=next[i]){repeats|=directions[i];next[i]=ms+80;}
    }
    return pressed|repeats;
}
void send_key(SDL_Keycode key,bool repeat,Uint16 mod=KMOD_NONE) {
    // windowID 0 marks a key the controller sent: it keeps the controller hints.
    SDL_Event e{};e.type=SDL_KEYDOWN;e.key.state=SDL_PRESSED;e.key.repeat=repeat;
    e.key.keysym.sym=key;e.key.keysym.scancode=SDL_GetScancodeFromKey(key);e.key.keysym.mod=mod;
    dispatch(e);
    e.type=SDL_KEYUP;e.key.state=SDL_RELEASED;e.key.repeat=0;dispatch(e);
}
// The other native pages read the keyboard in the classic key map (Z = A,
// X = B, Enter = START, Space = Z, arrows = pad and stick, Q/E = L/R, IJKL = C;
// input::classic_keys), which follow_bindings turns the player's keys into.
// A controller drives them with the same keys, so a Steam Deck needs no keyboard.
// Funds entry and the name page take A as Enter and B as Esc.
// The title's corner (Library, the battle viewer, MOD) for a controller, which the ring
// menu's directions never reach: Down from PRESS START or the ring takes the cursor there, Left and Right
// move along it, A or START opens, B or Up gives the ring back. The game sees none of it
// meanwhile (settings_window::filter_input).
int home_focus=-1;
bool home_pad(uint32_t pressed) {
    const uint32_t up=0x0800|(1u<<16),down=0x0400|(1u<<17),left=0x0200|(1u<<18),right=0x0100|(1u<<19);
    std::vector<Rml::Element*> buttons;
    // Wherever the corner shows (home_sync): PRESS START as well as the ring, or a controller on
    // the first screen had only the touch screen or the mouse for it (the Switch, 2026-11-07).
    if(home_doc && home_doc->IsVisible() && intro::title_waiting())
        for(const char* id:{"library-open","viewer-open","mod-open"})if(auto* e=home_doc->GetElementById(id))buttons.push_back(e);
    if(buttons.empty()){home_focus=-1;return false;}
    if(home_focus<0) {
        if(!(pressed&down))return false;
        home_focus=0;
    } else if(pressed&(up|0x4000)) {
        home_focus=-1;
        if(auto* f=context->GetFocusElement())f->Blur();
        settings_release.hold();
        return true;
    } else if(pressed&(0x8000|0x1000)) {
        const std::string id=buttons[std::min<size_t>(size_t(home_focus),buttons.size()-1)]->GetId();
        home_focus=-1;
        choose(id);
        return true;
    } else if(pressed&left)home_focus=std::max(0,home_focus-1);
    else if(pressed&right)home_focus=std::min(int(buttons.size())-1,home_focus+1);
    buttons[std::min<size_t>(size_t(home_focus),buttons.size()-1)]->Focus();
    return true;
}
void pad_keys(uint32_t now,uint32_t pressed) {
    const bool text=names::request().visible || !funds_editing.empty();
    const std::pair<uint32_t,SDL_Keycode> keys[]={{0x8000,text?SDLK_RETURN:SDLK_z},{0x4000,text?SDLK_ESCAPE:SDLK_x},
        {0x1000,SDLK_RETURN},{0x2000,SDLK_SPACE},{0x0020,SDLK_q},{0x0010,SDLK_e},{0x0008,SDLK_i},{0x0004,SDLK_k},
        {0x0002,SDLK_j},{0x0001,SDLK_l},{0x0800|(1u<<16),SDLK_UP},
        {0x0400|(1u<<17),SDLK_DOWN},{0x0200|(1u<<18),SDLK_LEFT},{0x0100|(1u<<19),SDLK_RIGHT}};
    uint32_t repeats=0;const uint32_t presses=pad_presses(now,pressed,repeats);
    for(const auto& [mask,key]:keys)if(presses&mask)send_key(key,(repeats&mask) && !(pressed&mask));
}
// The focused settings control, pressed by A, START, Enter, Z or Space.
void settings_press() {
    auto* focus=context->GetFocusElement();
    if(focus && settings_doc && (focus->GetOwnerDocument()==settings_doc || library_on_controls()) && focus->GetTagName()=="button")focus->Click();
}
// The settings window on a controller: L1/R1 turn the page, the directions move as in
// settings_move, A presses the focused control, B (or View again) closes the window.
void settings_pad(uint32_t now,uint32_t pressed) {
    if(!settings_doc)return;
    if(pressed&0x4000){choose("settings-close");return;}
    if(pressed&(0x8000|0x1000)){settings_press();return;}
    if(pressed&(0x0020|0x0010)){settings_turn(pressed&0x0020?-1:1);return;}
    if((pressed&0x0002) && viewer_open && viewer_kind()=="song"){viewer_choose("vw-listen");return;}   // C-left (the Deck's X)
    if(library_open && (now&(0x0008|0x0004))){library_scroll(now&0x0008?-9.f:9.f);return;}      // C-up / C-down held: the details scroll
    if(stage_open && (now&(0x0008|0x0004))){stage_scroll_by(now&0x0008?-9.f:9.f);return;}
    uint32_t repeats=0;const uint32_t presses=pad_presses(now,pressed,repeats);
    const int dy=presses&(0x0800|(1u<<16))?-1:presses&(0x0400|(1u<<17))?1:0;
    const int dx=presses&(0x0200|(1u<<18))?-1:presses&(0x0100|(1u<<19))?1:0;
    if(dy || dx)settings_move(dy,dy?0:dx);
}
// The menus after the application menu (app_menu.hpp): View, Tools and Language. Each entry
// shows the key that does the same, a host button's as it is bound now.
std::string bound_key(const input::Bindings& bindings,input::Action action){
    const auto& keys=bindings.keys[size_t(action)];
    return keys.empty()?std::string():settings::key_display_name(keys.front());
}
std::vector<app_menu::Menu> menu_bar(const auto& language){
    using app_menu::Item;
    const auto size=window_menu_state();
    const auto bindings=input::live_bindings().get();
    std::vector<Item> view{{"fullscreen",language->ui("menu_fullscreen"),"F11","f",app_menu::Command|app_menu::Control,size.fullscreen},{}};
    for(int n=1;n<=app_menu::kScales;++n){
        std::string title=language->ui("menu_window_scale");
        if(const size_t at=title.find("{n}");at!=std::string::npos)title.replace(at,3,std::to_string(n));
        view.push_back({"scale:"+std::to_string(n),title,"",std::to_string(n),app_menu::Command,size.scale==n,!size.fullscreen && n<=size.largest});
    }
    view.push_back({});
    view.push_back({"images",language->ui("menu_images_hd"),"F6","F6",0,presentation::image_mode.requested(),presentation::image_mode.enabled()});
    // The stage info where its key opens it: not on the pre-battle screens (there the key
    // is the battle animation's), the name page or the Link Battler page.
    const bool battle=battle_request.value("visible",false) || battle_page::original_screen();
    const bool stage=stage_open || (!battle && !names::request().visible && !link_request.visible);
    std::vector<Item> tools{
        {"screenshot",language->ui("menu_screenshot"),bound_key(bindings,input::Action::Screenshot)},
        {"speed",language->ui("menu_speed"),bound_key(bindings,input::Action::Speed),"",0,settings::game_speed_double()},
        {"pause",language->ui("menu_pause"),bound_key(bindings,input::Action::Pause),"",0,game_pause::on()},
        {},
        {"stage-info",language->ui("stage_info_title"),bound_key(bindings,input::Action::Animation),"",0,bool(stage_open),stage},
        {"quick-load",language->ui("menu_quick_load"),bound_key(bindings,input::Action::QuickLoad),"",0,false,quick_load::usable() && !settings_open},
        {},
        {"export-logs",language->ui("menu_export_logs")},
    };
    // Each language by its own name, the current one checked, under a globe that reads the
    // same in every language before the title.
    // A language with regions (繁體中文) has them in a submenu, each by the UI's region_<code>.
    std::vector<Item> languages;
    for(const auto& [locale,name]:localization::language_options()) {
        const bool current=localization::family(locale)==localization::family(language->locale);
        Item item{"locale:"+locale,name,"","",0,current};
        for(const auto& region:localization::regions(locale)) {
            auto code=localization::region(region);
            std::transform(code.begin(),code.end(),code.begin(),[](unsigned char c){return char(std::tolower(c));});
            item.items.push_back({"locale:"+region,language->ui("region_"+code),"","",0,region==language->locale});
        }
        if(!item.items.empty())item.checked=false;  // the region in it is checked instead
        languages.push_back(std::move(item));
    }
    // The About page's links; Windows also has About and Check for Updates here, where a Mac
    // has them in the application menu.
    std::vector<Item> help{
        {"about-link:site",language->ui("about_link_site")},
        {"about-link:source",language->ui("about_link_source")},
        {"about-link:issues",language->ui("about_link_issues")},
        {},
        {"info-copy",language->ui("settings_info_copy")},
    };
#ifdef _WIN32
    help.push_back({});
    help.push_back({"update-check",language->ui("menu_check_updates"),"","",0,false,update::supported()});
    help.push_back({"about",language->ui("menu_about")});
#endif
    app_menu::Menu help_menu{language->ui("menu_help"),help};
    help_menu.help=true;
    return {{language->ui("menu_view"),view},{language->ui("menu_tools"),tools},{language->ui("settings_language"),languages,"globe"},help_menu};
}
void sync() {
    // An update over 20 ms says where its time went (SRW64_UI_SLOW): it holds the UI lock the
    // render thread's draw waits for.
    struct Parts {
        UiClock::time_point start=UiClock::now(),last=start;std::string text;
        void mark(const char* name){const auto now=UiClock::now();char part[48];std::snprintf(part,sizeof part," %s=%.1f",name,ui_ms(last,now));text+=part;last=now;}
        ~Parts(){const double total=ui_ms(start,UiClock::now());if(total>20)std::fprintf(stderr,"SRW64_UI_SLOW %.1fms%s\n",total,text.c_str());}
    } parts;
    physical_held=held();
    // The pages follow the window, measured in points (the screen after the system's scaling):
    // each Interface size gives them a height in dp, Standard 720, Large 620, Largest 540, and
    // at least 800 dp of width. A Steam Deck's 1280 x 800 at Largest is the reference (1.48
    // pixels a dp); a 1080p screen shows the same pages at 1.5 / 1.74 / 2, a 2160-point one
    // at twice that, instead of the dp staying a point and the pages shrinking to a corner.
#ifdef __ANDROID__
    // An SDL point is a screen pixel there: lay out in Android's density-independent pixels
    // (160 per inch) instead, 3 screen pixels on the Seeker's 480 dpi.
    float ddpi=0;
    const float layout_ratio=SDL_GetDisplayDPI(0,&ddpi,nullptr,nullptr)==0 && ddpi>0?ddpi/160.f:pixel_ratio;
#else
    const float layout_ratio=pixel_ratio;
#endif
    // Measured on the pages' room (page_area), so a 4:3 picture keeps them 800 dp wide too.
    const auto room=page_area();
    const float points_w=room.w/layout_ratio,points_h=room.h/layout_ratio;
    const auto size=settings::ui_size();
    const float page_h=size==settings::UiSize::Largest?540.f:size==settings::UiSize::Large?620.f:720.f;
    ui_density=layout_ratio*std::min(points_h/page_h,points_w/800.f);
    context->SetDimensions({pixels_w,pixels_h});context->SetDensityIndependentPixelRatio(ui_density);input.set_scale(pixel_ratio);
    const auto language=localization::snapshot();localization::Scope scope(language);
    auto request=names::request();
    // Name page (name_page.cpp): it sizes and resolves its own images through the
    // action above; every name is a default, shown in the reading language
    // (docs/native/default-names.md).
    const auto shown=[&](names::Field field,std::u16string& name){name=utf16(names::default_names().display(field,utf8(name),language->locale));};
    for(auto& choice:request.choices)for(auto& person:choice.names){shown(names::Field::Name,person[0]);shown(names::Field::Surname,person[1]);}
    for(auto& person:request.names){shown(names::Field::Name,person[0]);shown(names::Field::Surname,person[1]);shown(names::Field::Nick,person[2]);}
    name_page->set_hd(presentation::image_mode.current()==1);
    {const auto a=page_area();name_page->set_area(a.x,a.y,a.w,a.h);}
    // Catalog owns all labels. No duplicate translation table in the frontend. The name page's
    // copy, with the controller wording and the button prompts filled in, is made again only
    // when one of those changes: copying and expanding all ~850 every frame was most of the
    // UI thread on a phone (with the name page's own copy, about half a Seeker core at the
    // title and on the map, 2026-10-23).
    static std::map<std::string,std::string> labels;
    static std::tuple<const void*,bool,int,uint64_t> labels_for{};
    if(const auto key=std::make_tuple(static_cast<const void*>(language.get()),pad_mode,int(pad_family()),hint_generation);key!=labels_for || labels.empty()) {
        labels_for=key;labels=language->ui_labels();
        if(pad_mode)for(auto& [key,text]:labels)if(auto pad=labels.find(key+"_pad");pad!=labels.end())text=pad->second;
        for(auto& [key,value]:labels)value=text::expand_prompts(value,prompt_context(pad_mode));
    }
    name_page->sync(request,labels,language->locale);
    parts.mark("name");
    {
        // Controller edges; a button already down when a page opens is not a press.
        static uint32_t pad_before=0;
        const uint32_t pad_now=srw64_pad_state(),pad_pressed=pad_now&~pad_before;pad_before=pad_now;
        if(pad_pressed){set_pad_mode(true);set_pointer_mode(false);}
        // New bindings from the Controls page: every hint is rebuilt with them. The first
        // sync always takes them: input.json was loaded after hint_bindings got the defaults.
        static uint64_t bindings_seen=~uint64_t{};
        if(const auto revision=input::live_bindings().revision();revision!=bindings_seen) {
            bindings_seen=revision;hint_bindings=input::live_bindings().get();++hint_generation;
            for(auto* stamp:all_stamps())stamp->clear();
        }
        // The host's buttons, from the controller or keys bound to them (the keyboard state
        // holds both): the settings window, the next language, Original / HD.
        static uint32_t host_before=0;
        const uint32_t host_now=srw64_keyboard_state()&(input::pad_view|input::pad_language|input::pad_images|input::pad_speed|input::pad_animation|input::pad_quick_load|input::pad_title_return|input::pad_pause);
        const uint32_t host_pressed=host_now&~host_before;host_before=host_now;
        const bool view_pressed=host_pressed&input::pad_view;
        // Page requests stay null until their page first reports.
        const auto shown=[](const json& request){return request.is_object() && request.value("visible",false);};
        // The battle animation's button (Y, I) opens and closes the stage info page where it
        // has nothing else to do: not on either pre-battle screen, where it is the animation.
        // The page opened there (the touch key) closes with it all the same.
        const bool info_pressed=(host_pressed&input::pad_animation) && (stage_open ||
            (!shown(battle_request) && !battle_page::original_screen() && !names::request().visible && !link_request.visible));
        // A capture takes the controller's presses itself (capture_event), and once it has one
        // the page ignores the controller until it is let go.
        if(capture.release && !pad_now)capture.release=false;
        if(!capture.queue.empty() && SDL_GetTicks64()-capture.since>6000)capture.queue.clear();
        const bool capturing=!capture.queue.empty() || capture.release;
        if(!capturing && (host_pressed&input::pad_language))settings::request_locale(localization::next_locale(localization::catalog().locale));
        if(!capturing && (host_pressed&input::pad_images))presentation::image_mode.toggle();
        // 2x speed: not while the settings window or one of our pages is up, as those use
        // Tab themselves and keep the original speed anyway.
        const bool page_up=settings_open || library_open || mod_open || viewer_open || names::request().visible || link_request.visible ||
            shown(battle_request) || shown(intermission_request) || shown(upgrade_request) || shown(parts_request) || shown(ability_request) ||
            shown(swap_request) || shown(save_request) || shown(title_request);
        if(!capturing && !page_up && (host_pressed&input::pad_speed))toggle_speed();
        // The pause: over the game's own screens only (our pages wait for the player anyway);
        // it ends wherever it was started.
        if(!capturing && (host_pressed&input::pad_pause) && (game_pause::on() || !page_up))toggle_pause();
        // START in the battle animation (game_pause.hpp start_filter): alone, on its press.
        {
            static bool start_before=false;
            const uint32_t all=srw64_keyboard_state();
            const bool start_now=(all&game_pause::start_button)!=0;
            const bool alone=!(all&(game_pause::start_combination|input::pad_l2|input::pad_r2));
            if(start_now && !start_before && alone && !capturing && !page_up && game_pause::start_pauses.load())toggle_pause();
            start_before=start_now;
        }
        // The quick load's key (F9): the same question as its touch key and the stage info page's button.
        if(!capturing && !settings_open && (host_pressed&input::pad_quick_load))choose("quick-load-ask");
        if(!capturing && !settings_open && (host_pressed&input::pad_title_return))choose("title-return-ask");
        if(touch_edit_on()){if(view_pressed || (pad_pressed&0x4000))touch_edit_back();}
        else if(capturing && settings_open){}
        else if(view_pressed){home_focus=-1;choose(settings_open?"settings-close":"settings-open");}
        else if(!settings_open && home_pad(pad_pressed)){}
        else if(info_pressed && (!settings_open || stage_open))choose(stage_open?"settings-close":"stage-info-open");
        else if(settings_open)settings_pad(pad_now,pad_pressed);
        else if(shown(battle_request)){if(pad_pressed)battle_buttons(pad_pressed);}
        else if(!settings_open && (names::request().visible || link_request.visible || shown(intermission_request) || shown(upgrade_request) || shown(parts_request) || shown(ability_request) || shown(swap_request) || shown(save_request) || shown(title_request)))
            pad_keys(pad_now,pad_pressed);
    }
    if((funds_editing=="intermission" && !intermission_page::state().value("visible",false)) || (funds_editing=="upgrade" && !upgrade_page::state().value("visible",false)))funds_editing.clear();
    if(title_row::take_chosen() && !settings_open)choose("title-return-ask");
    if(quit_asked.exchange(false) && !settings_open){choose("quit-ask");quit_from_game=true;}
    parts.mark("input");
    image_drain();parts.mark("drain");prefetch_map_art();
    parts.mark("art");
    link_sync();battle_sync();parts.mark("battle");intermission_sync();upgrade_sync();parts_sync();ability_sync();swap_sync();save_sync();parts.mark("pages");
    title_sync();mini_sync();home_sync();bezel_sync();parts.mark("title");
#if defined(__APPLE__) || defined(_WIN32)
    // The menu bar, rebuilt in full every frame; Linux and Android have none, where building it
    // anyway was a fifth of the UI thread on a phone (2026-10-23).
    app_menu::update({language->ui("settings_open"),language->ui("dialogue_reload"),language->ui("menu_about"),language->ui("menu_check_updates"),
                      language->ui("menu_game"),language->ui("menu_exit"),language->ui("menu_title_return"),quick_load::usable_title() && !settings_open},menu_bar(language),window && (SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN));
#endif
    for(auto id=app_menu::take_request();!id.empty();id=app_menu::take_request()){
        if(id=="fullscreen")toggle_fullscreen();
        else if(id.starts_with("scale:"))scale_window(std::stoi(id.substr(6)));
        else if(id=="images")presentation::image_mode.toggle();
        else if(id=="screenshot")srw64_request_screenshot();
        else if(id=="speed")toggle_speed();
        else if(id=="pause")toggle_pause();
        else if(id=="stage-info")choose(stage_open?"settings-close":"stage-info-open");
        else if(id=="quick-load")choose("quick-load-ask");
        else if(id=="title-return")choose("title-return-ask");
        else if(id.starts_with("locale:"))settings::request_locale(id.substr(7));
        else if(id.starts_with("about-link:"))choose(id);
        else if(id=="info-copy") {
            SDL_SetClipboardText(bug_report::summary(report_facts()).c_str());
            notices::post("info",localization::catalog().ui("menu_info_copied"));
        }
        else if(id=="about")open_about("");
        else if(id=="update-check"){open_about("update-check");update::check(true);}
        // The About page's report (logs and settings, bug_report.hpp), shown selected in its folder.
        else if(id=="export-logs") {
            const auto result=bug_report::write(settings::data_folder(),output,report_facts());
            auto text=localization::catalog().ui(result.zip.empty()?"settings_report_failed":"settings_report_done");
            const std::string mark=result.zip.empty()?"{error}":"{path}";
            if(const auto at=text.find(mark);at!=std::string::npos)text.replace(at,mark.size(),result.zip.empty()?result.error:short_path(result.zip.string()));
            notices::post("report",text);
            if(!result.zip.empty()){report_zip=result.zip;if(!app_menu::reveal(result.zip))open_folder(result.zip.parent_path().string());}
        }
    }
    if(app_menu::take_settings_request())choose("settings-open");
    if(app_menu::take_about_request())open_about("");
    if(app_menu::take_update_request()){open_about("update-check");update::check(true);}
    // A game the system closed in the background: offered once the title's ring is up.
    if(!resume_asked && !settings_open && intro::title_major()==3 && autosave::offer()) {
        resume_asked=true;resume_ask_open=true;settings_open=true;settings_release.hold();input.clear();
    }
    // The first time the title waits, the question whether to check for updates on start-up.
    if(!update_asked && !settings_open && intro::title_waiting() && update::should_ask()) {
        update_asked=true;update_ask_open=true;settings_open=true;settings_release.hold();input.clear();
    }
    if(app_menu::take_reload_request())srw64::dialogue::request_reload();
    // The web maker link (web_link.hpp): a page asking to pair is asked about at once.
    if(!web_link_ask_open)
        if(const auto asking=web_link::prompt()) {
            web_link_ask_id=asking->id;web_link_ask_origin=asking->origin;
            viewer_open=false;library_open=false;mod_open=false;stage_open=false;update_ask_open=false;quick_load_ask_open=false;quit_ask_open=false;title_return_ask_open=false;
            web_link_ask_open=true;settings_open=true;settings_stamp.clear();settings_release.hold();input.clear();
        }
    // A viewer battle a linked page asked for starts as the page's 開始 would, from the title only.
    web_link::run_view([&](const nlohmann::json& choice)->std::string {
        if(!viewer_title())return localization::catalog().ui("web_link_not_title");
        if(battle_viewer::busy())return localization::catalog().ui("web_link_busy");
        battle_viewer::request({{"choice",choice}});
        physical_held=held();viewer_open=false;library_open=false;mod_open=false;stage_open=false;settings_open=false;
        return {};
    });
    // A viewer battle back on the title opens the page again with the same choices.
    if(viewer_title() && battle_viewer::take_returned()){viewer_open=true;library_open=false;mod_open=false;settings_open=true;settings_release.hold();input.clear();}
    battle_viewer::set_page_open(settings_open && viewer_open);
    // Any page in the settings window's frame (the Library, MOD, the settings themselves)
    // holds the title still under it: no attract demo, no opening story.
    battle_viewer::hold_title(settings_open || home_focus>=0);
    parts.mark("menus");
    settings_sync();parts.mark("settings");notices_sync();shot_sync();fps_sync();speed_sync();touch_sync();parts.mark("hud");
    context->Update();parts.mark("layout");input.update_rectangle();
    names::window_claim_input(request.visible || (names::owns_input() && held()));
    link_page::window_claim_input(link_request.visible || (link_page::owns_input() && held()));
    battle_page::window_claim_input(battle_request.value("visible",false) || (battle_page::owns_input() && held()));
    intermission_page::window_claim_input(intermission_request.value("visible",false) || (intermission_page::owns_input() && held()));
    upgrade_page::window_claim_input(upgrade_request.value("visible",false) || (upgrade_page::owns_input() && held()));
    parts_page::window_claim_input(parts_request.value("visible",false) || (parts_page::owns_input() && held()));
    ability_page::window_claim_input(ability_request.value("visible",false) || (ability_page::owns_input() && held()));
    swap_page::window_claim_input(swap_request.value("visible",false) || (swap_page::owns_input() && held()));
    save_page::window_claim_input(save_request.value("visible",false) || (save_page::owns_input() && held()));
    title_page::window_claim_input(title_request.value("visible",false) || (title_page::owns_input() && held()));
}
// A file or folder dropped on the window (window thread).
void dropped(const std::string& path) {
    // A MOD package (a .srw64mod file or a folder with mod.json) installs, and the MOD
    // manager opens on its list.
    if(mod_package_path(std::filesystem::path(path))) {
        mod_install(std::filesystem::path(path));
        viewer_open=false;library_open=false;stage_open=false;mod_open=true;mod_page=0;settings_open=true;settings_focus="first";
        return;
    }
    // Debug aid: a mini-stage file dropped on the title menu loads and enters, only while
    // the debug interface is on; otherwise mini stages come in through it (mini_stage.load).
    if(!settings::debug_interface() && !settings::debug_interface_forced())return;
    try {notices::post("mini-stage",mini_stage::load_file(path));}
    catch(const std::exception& error){notices::post("mini-stage-error",error.what());}
}
bool dispatch(SDL_Event& event) {
    if(!context)return false;
    if(touch_event(event))return true;
    if(event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_CLOSE)return false;
    // A capture on the Controls page takes the next key or controller input.
    if(!capture.queue.empty() && settings_open && capture_event(event))return true;
    if(event.type==SDL_DROPFILE) {
        const std::string path=event.drop.file?event.drop.file:"";SDL_free(event.drop.file);
        dropped(path);
        return true;
    }
    // The keyboard (window keys, not the controller bridge's) and the mouse or touch
    // screen bring the keyboard hints back.
    // The mouse SDL makes from a finger keeps the controller hints (the on-screen controller's).
    const bool finger_mouse=(event.type==SDL_MOUSEMOTION && event.motion.which==SDL_TOUCH_MOUSEID) ||
        ((event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP) && event.button.which==SDL_TOUCH_MOUSEID) ||
        (event.type==SDL_MOUSEWHEEL && event.wheel.which==SDL_TOUCH_MOUSEID);
    if((event.type==SDL_KEYDOWN && event.key.windowID) || (!finger_mouse && (event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEWHEEL ||
       (event.type==SDL_MOUSEMOTION && std::abs(event.motion.xrel)+std::abs(event.motion.yrel)>6))))set_pad_mode(false);
    if(event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEWHEEL || (event.type==SDL_MOUSEMOTION && std::abs(event.motion.xrel)+std::abs(event.motion.yrel)>6))set_pointer_mode(true);
    else if(event.type==SDL_KEYDOWN && event.key.windowID)set_pointer_mode(false);
    // A right click on our pages and the settings window goes back, as Esc does there
    // (docs/design/mouse-controls.md §2), on its release; its press goes nowhere.
    if((event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP) && event.button.button==SDL_BUTTON_RIGHT && !finger_mouse &&
       (settings_open || names::request().visible || link_request.visible || battle_request.value("visible",false) || intermission_request.value("visible",false) ||
        upgrade_request.value("visible",false) || parts_request.value("visible",false) || ability_request.value("visible",false) ||
        swap_request.value("visible",false) || save_request.value("visible",false) || title_request.value("visible",false))) {
        if(event.type==SDL_MOUSEBUTTONUP && !input.has_composition()) {
            // No window: the pointer's hover look stays (a window key would turn it off).
            SDL_Event back{};back.type=SDL_KEYDOWN;
            back.key.keysym.sym=SDLK_ESCAPE;back.key.keysym.scancode=SDL_SCANCODE_ESCAPE;
            dispatch(back);back.type=SDL_KEYUP;dispatch(back);
        }
        return true;
    }
    if(input.event(event))return true;
    if(event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_F7 && !input.has_composition() &&
       !(event.key.keysym.mod&(KMOD_GUI|KMOD_ALT|KMOD_CTRL|KMOD_SHIFT))){
        if(!event.key.repeat)settings::request_locale(localization::next_locale(localization::catalog().locale));return true;
    }
    // F5 reads the dialogue text files again on every screen, native pages included.
    if(event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_F5 && !input.has_composition() &&
       !(event.key.keysym.mod&(KMOD_GUI|KMOD_ALT|KMOD_CTRL|KMOD_SHIFT))){
        if(!event.key.repeat)srw64::dialogue::request_reload();return true;
    }
#ifndef __APPLE__
    // F11 or Alt + Enter toggles full screen (Windows names F11 in View > Full Screen; a Mac
    // has ⌃⌘F there).
    const bool alt_enter=(event.key.keysym.sym==SDLK_RETURN || event.key.keysym.sym==SDLK_KP_ENTER) &&
        (event.key.keysym.mod&KMOD_ALT) && !(event.key.keysym.mod&(KMOD_GUI|KMOD_CTRL|KMOD_SHIFT));
    if(event.type==SDL_KEYDOWN && !on_steam_deck() && (alt_enter || (event.key.keysym.sym==SDLK_F11 &&
       !(event.key.keysym.mod&(KMOD_GUI|KMOD_ALT|KMOD_CTRL|KMOD_SHIFT))))){
        if(!event.key.repeat)toggle_fullscreen();return true;
    }
#endif
    if(event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_COMMA && (event.key.keysym.mod&(KMOD_CTRL|KMOD_GUI))){choose("settings-open");return true;}
    // After a modal closes, game keys must not activate stale UI focus.
    if(!settings_open && !names::request().visible && !link_request.visible && !battle_request.value("visible",false) && !intermission_request.value("visible",false) && !upgrade_request.value("visible",false) && !parts_request.value("visible",false) && !ability_request.value("visible",false) && !swap_request.value("visible",false) && !save_request.value("visible",false) && !title_request.value("visible",false) &&
       (event.type==SDL_KEYDOWN || event.type==SDL_KEYUP))return false;
    // The stage info page's key (the battle animation's, I) on our intermission and title
    // pages: while one of them has the keyboard the host buttons get no keys (graphics.cpp),
    // so the key is taken here as an event. On the pre-battle pages it stays the animation
    // (K), and the name and Link Battler pages do not open the stage info.
    if(funds_editing.empty() && event.type==SDL_KEYDOWN && event.key.windowID) {
        const auto* action=input::action_of_key(hint_bindings,int(event.key.keysym.scancode));
        const bool our_page=intermission_request.value("visible",false) || upgrade_request.value("visible",false) || parts_request.value("visible",false) ||
            ability_request.value("visible",false) || swap_request.value("visible",false) || save_request.value("visible",false) || title_request.value("visible",false);
        if(action && *action==input::Action::Animation && our_page && !battle_request.value("visible",false) && (!settings_open || stage_open)) {
            if(!event.key.repeat)choose(stage_open?"settings-close":"stage-info-open");
            return true;
        }
    }
    // Typing into the funds box takes the keys as they are. The name page has nothing to
    // type since the names are fixed, so it follows the bindings too.
    if(funds_editing.empty())if(const auto host=follow_bindings(event)) {
        if(event.type==SDL_KEYDOWN && !event.key.repeat) {
            if(*host==input::Action::Settings)choose(settings_open?"settings-close":"settings-open");
            else if(*host==input::Action::Language)settings::request_locale(localization::next_locale(localization::catalog().locale));
            else presentation::image_mode.toggle();
        }
        return true;
    }
    if(!funds_editing.empty() && !settings_open){
        auto* doc=funds_editing=="intermission"?intermission_doc:upgrade_doc;
        auto* field=doc?dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(funds_editing+"-funds-input")):nullptr;
        const bool page_up=funds_editing=="intermission"?intermission_request.value("visible",false):upgrade_request.value("visible",false);
        if(!field || !page_up){funds_editing.clear();return true;}
        if(event.type==SDL_KEYDOWN && !event.key.repeat){
            const auto k=event.key.keysym.sym;
            if((k==SDLK_RETURN || k==SDLK_KP_ENTER) && input.accepts_submit()){
                std::string digits;for(char c:field->GetValue())if(c>='0' && c<='9')digits+=c;
                if(!digits.empty()){
                    if(funds_editing=="intermission")intermission_page::answer(intermission_request.at("serial").get<uint64_t>(),"funds:"+digits);
                    else upgrade_page::answer(upgrade_request.at("serial").get<uint64_t>(),"funds:"+digits);
                }
                funds_editing.clear();return true;
            }
            if(k==SDLK_ESCAPE){funds_editing.clear();return true;}
        }
        // Digits, backspace and the cursor keys belong to the edit box.
    } else if(settings_open){
        // The game's own key map, as on the other pages: Z/Enter = A, X/Esc = B,
        // arrows and WASD = pad and stick, Q/E = L/R; the page keys and Ctrl+Tab turn too.
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const bool ctrl=event.key.keysym.mod&KMOD_CTRL,shift=event.key.keysym.mod&KMOD_SHIFT;
            if(k==SDLK_ESCAPE || k==SDLK_x){if(!event.key.repeat)choose("settings-close");return true;}
            if(k==SDLK_q || k==SDLK_PAGEUP || (k==SDLK_TAB && ctrl && shift)){if(!event.key.repeat)settings_turn(-1);return true;}
            if(library_open && (k==SDLK_i || k==SDLK_k)){library_scroll(k==SDLK_i?-60.f:60.f);return true;}   // C-up / C-down
            if(stage_open && (k==SDLK_i || k==SDLK_k)){stage_scroll_by(k==SDLK_i?-60.f:60.f);return true;}
            if(k==SDLK_e || k==SDLK_PAGEDOWN || (k==SDLK_TAB && ctrl)){if(!event.key.repeat)settings_turn(1);return true;}
            if(k==SDLK_j && viewer_open && viewer_kind()=="song"){if(!event.key.repeat)viewer_choose("vw-listen");return true;}   // C-left
            const int dy=k==SDLK_UP || k==SDLK_w?-1:k==SDLK_DOWN || k==SDLK_s?1:0,dx=k==SDLK_LEFT || k==SDLK_a?-1:k==SDLK_RIGHT || k==SDLK_d?1:0;
            if(dy || dx){settings_move(dy,dx);return true;}
            if(k==SDLK_RETURN || k==SDLK_KP_ENTER || k==SDLK_z || k==SDLK_SPACE){if(!event.key.repeat)settings_press();return true;}
        }
    } else if(battle_request.value("visible",false)){
        // The game's own key map, so the page reads like the rest of the game:
        // Z/Enter = A, X/Esc = B, arrows and WASD = pad and stick, Q/E = L/R, K = C-down, J = C-left.
        if(event.type==SDL_KEYDOWN && !event.key.repeat){
            const auto k=event.key.keysym.sym;uint32_t pressed=0;
            if(k==SDLK_z || k==SDLK_RETURN)pressed=0x8000;
            else if(k==SDLK_x || k==SDLK_ESCAPE)pressed=0x4000;
            else if(k==SDLK_UP || k==SDLK_w)pressed=0x0800;
            else if(k==SDLK_DOWN || k==SDLK_s)pressed=0x0400;
            else if(k==SDLK_LEFT || k==SDLK_a)pressed=0x0200;
            else if(k==SDLK_RIGHT || k==SDLK_d)pressed=0x0100;
            else if(k==SDLK_TAB)pressed=event.key.keysym.mod&KMOD_SHIFT?0x0800:0x0400;
            else if(k==SDLK_q)pressed=0x0020;
            else if(k==SDLK_e)pressed=0x0010;
            else if(k==SDLK_k)pressed=0x0004;
            else if(k==SDLK_j)pressed=0x0002;
            if(pressed){battle_buttons(pressed,k==SDLK_TAB);return true;}
        }
    } else if(upgrade_request.value("visible",false)){
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=upgrade_request.at("serial").get<uint64_t>();
            const auto screen=upgrade_request.value("screen",std::string());const bool list=screen=="list" || screen=="weapons",confirm=screen=="weapon";
            const auto window=upgrade_request.value("window",std::string());
            if(screen=="unified"){
                // Unified weapon upgrade: ←→ levels (held, they repeat), ↑↓ pages, A plans / confirms.
                if(!window.empty()){
                    if(event.key.repeat)return true;
                    const bool yes=k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE,no=k==SDLK_ESCAPE || k==SDLK_x;
                    if(window=="confirm" && (yes || no))upgrade_page::answer(serial,yes?"confirm":"cancel");
                    else if(yes || no)upgrade_page::answer(serial,"dismiss");
                    return true;
                }
                if(k==SDLK_LEFT || k==SDLK_RIGHT){upgrade_page::answer(serial,k==SDLK_LEFT?"less":"more");return true;}
                if(k==SDLK_UP || k==SDLK_DOWN){
                    const unsigned pages=upgrade_request.value("pages",1u),page=upgrade_request.value("page",0u);
                    if(pages>1)upgrade_page::answer(serial,"page:"+std::to_string((page+(k==SDLK_UP?pages-1:1))%pages));
                    return true;
                }
                if(event.key.repeat)return true;
                if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){upgrade_page::answer(serial,"choose");return true;}
                if(k==SDLK_ESCAPE || k==SDLK_x){upgrade_page::answer(serial,"back");return true;}
                return true;
            }
            const unsigned count=confirm?2:unsigned(upgrade_request.at("rows").size()),at=upgrade_request.value("cursor",0u);
            if(confirm){
                if(window=="confirm" && (k==SDLK_UP || k==SDLK_DOWN)){upgrade_page::answer(serial,"move:"+std::to_string(at^1));return true;}
                if(window=="confirm" && (k==SDLK_LEFT || k==SDLK_RIGHT)){upgrade_page::answer(serial,k==SDLK_LEFT?"less":"more");return true;}
                if(event.key.repeat)return true;
                if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){upgrade_page::answer(serial,window!="confirm"?"dismiss":at==0?"confirm":"cancel");return true;}
                if(k==SDLK_ESCAPE || k==SDLK_x){upgrade_page::answer(serial,window=="confirm"?"cancel":"dismiss");return true;}
                return true;
            }
            if(window=="bonus"){if(!event.key.repeat && (k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE || k==SDLK_ESCAPE || k==SDLK_x))upgrade_page::answer(serial,"dismiss");return true;}
            if(window.empty() && count && (k==SDLK_UP || k==SDLK_DOWN)){upgrade_page::answer(serial,"move:"+std::to_string((at+(k==SDLK_UP?count-1:1))%count));return true;}
            if(list && window.empty() && (k==SDLK_LEFT || k==SDLK_RIGHT)){
                const unsigned pages=upgrade_request.value("pages",1u),page=upgrade_request.value("page",0u);
                if(pages>1)upgrade_page::answer(serial,"page:"+std::to_string((page+(k==SDLK_LEFT?pages-1:1))%pages));return true;
            }
            // The five stats: ←→ plan levels on the cursor row (held, they repeat).
            if(screen=="stats" && window.empty() && (k==SDLK_LEFT || k==SDLK_RIGHT)){upgrade_page::answer(serial,std::string(k==SDLK_LEFT?"less:":"more:")+std::to_string(at));return true;}
            if(event.key.repeat)return true;
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){
                if(window=="confirm")upgrade_page::answer(serial,"confirm");
                else if(!window.empty())upgrade_page::answer(serial,"dismiss");
                else upgrade_page::answer(serial,list?"choose":"choose:"+std::to_string(at));
                return true;
            }
            if(k==SDLK_ESCAPE || k==SDLK_x){upgrade_page::answer(serial,window=="confirm"?"cancel":window.empty()?"back":"dismiss");return true;}
        }
    } else if(swap_request.value("visible",false)){
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=swap_request.at("serial").get<uint64_t>();
            const auto screen=swap_request.value("screen",std::string());
            const bool window=screen=="confirm" || (screen=="fairy_targets" && swap_request.value("mode",0u));
            if(window){
                const unsigned at=swap_request.value(screen=="confirm"?"cursor":"window_cursor",0u);
                if(k==SDLK_UP || k==SDLK_DOWN){swap_page::answer(serial,"move:"+std::to_string(at^1));return true;}
                if(event.key.repeat)return true;
                if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){swap_page::answer(serial,at==0?"choose":screen=="confirm"?"back":"cancel");return true;}
                if(k==SDLK_ESCAPE || k==SDLK_x){swap_page::answer(serial,screen=="confirm"?"back":"cancel");return true;}
                return true;
            }
            const unsigned count=unsigned(swap_request.at("rows").size()),at=swap_request.value("cursor",0u);
            if(count && (k==SDLK_UP || k==SDLK_DOWN)){swap_page::answer(serial,"move:"+std::to_string((at+(k==SDLK_UP?count-1:1))%count));return true;}
            if(k==SDLK_LEFT || k==SDLK_RIGHT){
                const unsigned pages=swap_request.value("pages",1u),page=swap_request.value("page",0u);
                if(pages>1)swap_page::answer(serial,"page:"+std::to_string((page+(k==SDLK_LEFT?pages-1:1))%pages));return true;
            }
            if(event.key.repeat)return true;
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){if(count)swap_page::answer(serial,"choose");return true;}
            if(k==SDLK_ESCAPE || k==SDLK_x){swap_page::answer(serial,"back");return true;}
        }
    } else if(save_request.value("visible",false)){
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=save_request.at("serial").get<uint64_t>();
            const auto screen=save_request.value("screen",std::string());const unsigned mode=save_request.value("mode",0u);
            if(screen=="choice" && save_request.value("waiting",false))return true;
            if(mode==2){
                if(event.key.repeat)return true;
                if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){save_page::answer(serial,"choose");return true;}
                if(k==SDLK_ESCAPE || k==SDLK_x){save_page::answer(serial,"back");return true;}
                return true;
            }
            const unsigned at=save_request.value(mode==1 || mode==3?"window_cursor":"cursor",0u);
            if((mode==1 || mode==3) && (k==SDLK_UP || k==SDLK_DOWN)){save_page::answer(serial,"move:"+std::to_string(at^1));return true;}
            // R deletes a slot 3+ or an autosave.
            if(screen=="slots" && mode==0 && !event.key.repeat && k==SDLK_e && save_request.value("tools",json::object()).value("delete",false)){
                save_page::answer(serial,"delete");return true;
            }
            // The slot list: up and down run through every slot, left and right turn the page.
            const unsigned count=std::max(1u,save_request.value("count",2u)),pages=(count+1)/2;
            if(k==SDLK_UP || k==SDLK_DOWN){save_page::answer(serial,"move:"+std::to_string((at+(k==SDLK_UP?count-1:1))%count));return true;}
            if(screen=="slots" && pages>1 && (k==SDLK_LEFT || k==SDLK_RIGHT)) {
                const unsigned page=(at/2+(k==SDLK_LEFT?pages-1:1))%pages;
                save_page::answer(serial,"move:"+std::to_string(std::min(page*2+at%2,count-1)));return true;
            }
            if(event.key.repeat)return true;
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){save_page::answer(serial,"choose");return true;}
            if(k==SDLK_ESCAPE || k==SDLK_x){save_page::answer(serial,mode==1 || mode==3?"cancel":"back");return true;}
        }
    } else if(title_request.value("visible",false)){
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=title_request.at("serial").get<uint64_t>();
            if(title_request.value("screen",std::string())=="options") {
                const unsigned count=unsigned(title_request.at("items").size()),at=title_request.value("cursor",0u);
                if(count && (k==SDLK_UP || k==SDLK_DOWN)){title_page::answer(serial,"move:"+std::to_string((at+(k==SDLK_UP?count-1:1))%count));return true;}
            } else {
                // Held arrows repeat like the original's auto-repeat.
                if(k==SDLK_UP){title_page::answer(serial,"move:-1");return true;}
                if(k==SDLK_DOWN){title_page::answer(serial,"move:+1");return true;}
                if(!event.key.repeat && k==SDLK_q){title_page::answer(serial,"prev");return true;}
                if(!event.key.repeat && k==SDLK_e){title_page::answer(serial,"next");return true;}
            }
            if(event.key.repeat)return true;
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){title_page::answer(serial,"choose");return true;}
            if(k==SDLK_ESCAPE || k==SDLK_x){title_page::answer(serial,"back");return true;}
        }
    } else if(ability_request.value("visible",false)){
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=ability_request.at("serial").get<uint64_t>();
            const auto screen=ability_request.value("screen",std::string());
            const bool list=screen=="units" || screen=="pilots" || screen=="weapons";
            if(list){
                const unsigned count=unsigned(ability_request.at("rows").size()),at=ability_request.value("cursor",0u);
                if(count && (k==SDLK_UP || k==SDLK_DOWN)){ability_page::answer(serial,"move:"+std::to_string((at+(k==SDLK_UP?count-1:1))%count));return true;}
                if(k==SDLK_LEFT || k==SDLK_RIGHT){
                    const unsigned pages=ability_request.value("pages",1u),page=ability_request.value("page",0u);
                    if(pages>1)ability_page::answer(serial,"page:"+std::to_string((page+(k==SDLK_LEFT?pages-1:1))%pages));return true;
                }
            }
            if(event.key.repeat)return true;
            // The unit and pilot pages: L / R (Q / E, also the arrows) step through the list.
            if(!list && (k==SDLK_q || k==SDLK_LEFT)){ability_page::answer(serial,"prev");return true;}
            if(!list && (k==SDLK_e || k==SDLK_RIGHT)){ability_page::answer(serial,"next");return true;}
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){if(screen!="weapons" && screen!="pilot")ability_page::answer(serial,"choose");return true;}
            if(k==SDLK_ESCAPE || k==SDLK_x){ability_page::answer(serial,"back");return true;}
        }
    } else if(parts_request.value("visible",false)){
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=parts_request.at("serial").get<uint64_t>();
            const auto screen=parts_request.value("screen",std::string());const unsigned mode=parts_request.value("mode",0u);
            const bool inventory=screen=="slots" && mode;
            const json& pane=inventory?parts_request.at("inventory"):parts_request;
            const unsigned count=screen=="slots" && !mode?unsigned(parts_request.at("unit").at("parts").size()):unsigned(pane.at("rows").size()),at=pane.value("cursor",0u);
            if(count && (k==SDLK_UP || k==SDLK_DOWN)){parts_page::answer(serial,"move:"+std::to_string((at+(k==SDLK_UP?count-1:1))%count));return true;}
            if((screen=="list" || inventory) && (k==SDLK_LEFT || k==SDLK_RIGHT)){
                const unsigned pages=pane.value("pages",1u),page=pane.value("page",0u);
                if(pages>1)parts_page::answer(serial,"page:"+std::to_string((page+(k==SDLK_LEFT?pages-1:1))%pages));return true;
            }
            if(event.key.repeat)return true;
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){parts_page::answer(serial,"choose");return true;}
            if(k==SDLK_ESCAPE || k==SDLK_x){parts_page::answer(serial,inventory?"cancel":"back");return true;}
        }
    } else if(intermission_request.value("visible",false)){
        // As the original: up and down wrap around and repeat while held, A confirms,
        // B only closes the swap window.
        if(event.type==SDL_KEYDOWN){
            const auto k=event.key.keysym.sym;const auto serial=intermission_request.at("serial").get<uint64_t>();
            const bool submenu=intermission_request.value("submenu",false);
            const unsigned count=submenu?2:unsigned(intermission_request.at("items").size());
            const unsigned at=intermission_request.value(submenu?"swap_cursor":"cursor",0u);
            const std::string prefix=submenu?"swap-":"";
            const bool reverse=k==SDLK_UP || (k==SDLK_TAB && (event.key.keysym.mod&KMOD_SHIFT));
            if(k==SDLK_UP || k==SDLK_DOWN || k==SDLK_TAB){
                intermission_page::answer(serial,prefix+"move:"+std::to_string((at+(reverse?count-1:1))%count));return true;
            }
            if(event.key.repeat)return true;
            if(k==SDLK_RETURN || k==SDLK_z || k==SDLK_SPACE){
                intermission_page::answer(serial,(submenu?"swap:":"choose:")+std::to_string(at));return true;
            }
            if((k==SDLK_ESCAPE || k==SDLK_x) && submenu){intermission_page::answer(serial,"swap-close");return true;}
        }
    } else if(link_request.visible){
        if(event.type==SDL_KEYDOWN && !event.key.repeat){
            auto k=event.key.keysym.sym;
            if(k==SDLK_LEFT || k==SDLK_UP){link_focus=(link_focus+2)%3;return true;}
            if(k==SDLK_RIGHT || k==SDLK_DOWN){link_focus=(link_focus+1)%3;return true;}
            if(k==SDLK_SPACE || k==SDLK_z){choose("link:"+std::to_string(link_focus));return true;}
            if(k==SDLK_RETURN){choose("link-next");return true;}
            if(k==SDLK_ESCAPE || k==SDLK_x){choose("link-back");return true;}
        }
    } else if(name_page->event(event))return true;
    SDL_Event scaled=event;
    if(event.type==SDL_MOUSEMOTION){scaled.motion.x=int(event.motion.x*pixel_ratio);scaled.motion.y=int(event.motion.y*pixel_ratio);}
    if(event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP){scaled.button.x=int(event.button.x*pixel_ratio);scaled.button.y=int(event.button.y*pixel_ratio);}
    // InputEventHandler returns false when a UI element consumed the event.
    bool consumed=false;
    if(event.type==SDL_KEYDOWN || event.type==SDL_KEYUP){
        int modifiers=0;const auto mask=event.key.keysym.mod;
        if(mask&KMOD_CTRL)modifiers|=Rml::Input::KM_CTRL;
        if(mask&KMOD_SHIFT)modifiers|=Rml::Input::KM_SHIFT;
        if(mask&KMOD_ALT)modifiers|=Rml::Input::KM_ALT;
        if(mask&KMOD_GUI)modifiers|=Rml::Input::KM_META;
#ifdef __APPLE__
        // RmlUi's text widget uses CTRL for edit shortcuts. SDL reports the
        // platform-standard Command key as GUI on macOS.
        if(mask&KMOD_GUI)modifiers|=Rml::Input::KM_CTRL;
#endif
        const auto key=RmlSDL::ConvertKey(event.key.keysym.sym);
        consumed=!(event.type==SDL_KEYDOWN?context->ProcessKeyDown(key,modifiers):context->ProcessKeyUp(key,modifiers));
    } else if(event.type==SDL_WINDOWEVENT){
        // Window dimensions are in points; sync() supplies drawable pixels.
        if(event.window.event==SDL_WINDOWEVENT_LEAVE)context->ProcessMouseLeave();
    } else consumed=!RmlSDL::InputEventHandler(context,scaled);
    return consumed || settings_open || names::request().visible || link_request.visible || battle_request.value("visible",false) || intermission_request.value("visible",false) || upgrade_request.value("visible",false) || parts_request.value("visible",false) || ability_request.value("visible",false) || swap_request.value("visible",false) || save_request.value("visible",false);
}
json describe(Rml::Element* el,unsigned depth=0) {
    const auto offset=el->GetAbsoluteOffset();const auto size=el->GetBox().GetSize();
    json row={{"class",el->GetTagName()},{"id",el->GetId()},
        {"frame",{offset.x/pixel_ratio,offset.y/pixel_ratio,size.x/pixel_ratio,size.y/pixel_ratio}},
        {"enabled",!el->HasAttribute("disabled")},{"focused",el==context->GetFocusElement()}};
    if(el->GetTagName()=="input") {row["text"]=el->GetAttribute<Rml::String>("value","");row["editable"]=true;}
    else if(el->GetTagName()=="#text")row["text"]=static_cast<Rml::ElementText*>(el)->GetText();
    row["state"]=el->IsClassSet("on");
    if(depth<16){json children=json::array();for(int i=0;i<el->GetNumChildren();++i)if(el->GetChild(i)->IsVisible())children.push_back(describe(el->GetChild(i),depth+1));if(!children.empty())row["children"]=children;}
    return row;
}
Rml::Element* find(Rml::Element* root,const std::string& text,bool exact) {
    if(!root->IsVisible())return nullptr;
    if(!root->GetId().empty() && root->GetId()==text)return root;
    std::string value=root->GetId();if(auto* field=dynamic_cast<Rml::ElementFormControl*>(root))value=field->GetValue();
    if(auto* node=dynamic_cast<Rml::ElementText*>(root))value=node->GetText();
    if(!value.empty() && (exact?value==text:value.find(text)!=std::string::npos))return root;
    for(int i=0;i<root->GetNumChildren();++i)if(auto* found=find(root->GetChild(i),text,exact))return found;
    return nullptr;
}
void require(){if(!context)throw debug::RpcError(debug::ServerError,"shared UI is not ready");}
}
void window_init(SDL_Window* value,const std::filesystem::path& path){window=value;output=path;system.SetWindow(window);input.defer_sdl(true);app_menu::attach(window);}
#ifndef SRW64_GL_ONLY
void render_init(plume::RenderInterface* rhi,plume::RenderDevice* device){auto lock=lock_ui();renderer=std::make_unique<recompui::RmlRenderInterface_RT64>();renderer->init(rhi,device);ready=true;}
#endif
// A minimised window keeps the last layout. On Windows SDL 2.26 reads the pixel size from the
// client area, 0 x 0 while minimised, but keeps the size in points: the ratio was 0, the dp
// NaN, and a page laid out then (the settings window, the battle page) kept RmlUi in its layout
// for good on this thread, the window's: Windows called it not responding (a player, 0.4.9;
// reproduced on a Windows desktop with the settings window open, and gone with this).
void update(){const auto asked=UiClock::now();auto lock=lock_ui_window();if(!ready)return;
    const auto locked=UiClock::now();
    int pw=0,ph=0,w=0,h=0;SDL_GetWindowSizeInPixels(window,&pw,&ph);SDL_GetWindowSize(window,&w,&h);
    if(pw<=0 || ph<=0 || w<=0 || h<=0 || (SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED)){input.flush_sdl();return;}
    pixels_w=pw;pixels_h=ph;pixel_ratio=float(pw)/w;
    if(!initialized)initialize();sync();input.flush_sdl();
    const auto done=UiClock::now();
    std::lock_guard times(ui_times_mutex);
    ui_times.update_wait+=ui_ms(asked,locked);ui_times.update_work+=ui_ms(locked,done);
    ui_times.update_max=std::max(ui_times.update_max,ui_ms(asked,done));++ui_times.updates;}
std::string perf_line(){
    std::lock_guard times(ui_times_mutex);
    char text[200];std::snprintf(text,sizeof text,"ui(update %u wait %.0fms work %.0fms max %.1f; draw %u wait %.0fms work %.0fms max %.1f)",
        ui_times.updates,ui_times.update_wait,ui_times.update_work,ui_times.update_max,ui_times.draws,ui_times.draw_wait,ui_times.draw_work,ui_times.draw_max);
    ui_times=UiTimes{};return text;}
bool capturing_input(){return !capture.queue.empty();}
void ask_quit(){quit_asked=true;}
uint32_t touch_buttons() {
    // Only the UI thread writes the pulse. A polling reader clearing an expired
    // pulse could erase a new tap between its mask and deadline publications.
    const uint32_t linger=SDL_GetTicks64()<touch_linger_until.load()?touch_linger.load():0u;
    return touch_held.load(std::memory_order_relaxed)|linger;
}
#ifdef __SWITCH__
// The Switch's SDL makes no mouse of the touch screen (handheld): the first finger points
// and clicks on the pages, as SDL's own touch mouse does elsewhere (SDL_TOUCH_MOUSEID).
bool finger_pointer(const SDL_Event& e) {
    static SDL_FingerID primary=0;static bool down=false;
    if(e.type!=SDL_FINGERDOWN && e.type!=SDL_FINGERMOTION && e.type!=SDL_FINGERUP)return false;
    if(e.type==SDL_FINGERDOWN && !down){primary=e.tfinger.fingerId;down=true;}
    else if(!down || e.tfinger.fingerId!=primary)return true;
    int w=0,h=0;SDL_GetWindowSize(window,&w,&h);
    const int x=int(e.tfinger.x*float(w)),y=int(e.tfinger.y*float(h));
    SDL_Event m{};
    m.type=SDL_MOUSEMOTION;m.motion.which=SDL_TOUCH_MOUSEID;m.motion.windowID=SDL_GetWindowID(window);
    m.motion.x=x;m.motion.y=y;m.motion.xrel=int(e.tfinger.dx*float(w));m.motion.yrel=int(e.tfinger.dy*float(h));
    m.motion.state=e.type==SDL_FINGERDOWN?0u:SDL_BUTTON_LMASK;
    dispatch(m);
    if(e.type!=SDL_FINGERMOTION) {
        SDL_Event b{};
        b.type=e.type==SDL_FINGERDOWN?SDL_MOUSEBUTTONDOWN:SDL_MOUSEBUTTONUP;b.button.which=SDL_TOUCH_MOUSEID;b.button.windowID=SDL_GetWindowID(window);
        b.button.button=SDL_BUTTON_LEFT;b.button.state=e.type==SDL_FINGERDOWN?SDL_PRESSED:SDL_RELEASED;b.button.clicks=1;b.button.x=x;b.button.y=y;
        dispatch(b);
        if(e.type==SDL_FINGERUP)down=false;
    }
    return true;
}
#endif
bool event(SDL_Event& e){auto lock=lock_ui_window();
#ifdef __SWITCH__
    if(!touch_supported() && finger_pointer(e)){if(context){context->Update();input.flush_sdl();}return true;}
#endif
    bool consumed=dispatch(e);if(e.type==SDL_TEXTEDITING_EXT)SDL_free(e.editExt.text);if(context){context->Update();input.flush_sdl();}return consumed;}
#ifndef SRW64_GL_ONLY
// Set while this present's first pass is in flight: its second pass is part of the same
// frame and must not wait for it (lock_ui waits for the previous frame's pages).
bool first_pass_drawn=false;
bool draw(plume::RenderCommandList* list,plume::RenderFramebuffer* framebuffer,bool name_cover,int layer){
    if(layer!=0)++ui_draws;
    const bool second=layer==1 && first_pass_drawn;
    auto lock=second?std::unique_lock<std::mutex>(mutex):lock_ui();
    first_pass_drawn=false;if(!context || int(framebuffer->getWidth())!=pixels_w || int(framebuffer->getHeight())!=pixels_h)return false;
    // The guest cover is workload keyed. Do not put a newly-opened page over an
    // older game workload that preceded interception of the guest name grid.
    if(names::request().visible && !name_cover)return false;
    // No page shown: skip the renderer, whose start and end clear, resolve and copy a
    // window-sized MSAA target, and leave the next lock_ui free of this GPU frame.
    bool shown=false;
    for(int i=0;i<context->GetNumDocuments() && !shown;++i) {
        auto* doc=context->GetDocument(i);
        shown=doc->IsVisible() && (layer<0 || doc->HasAttribute("data-chrome")==(layer==1));
    }
    if(!shown)return false;
    layer_pass=layer;layer_now=0;
    renderer->start(list,pixels_w,pixels_h,second);list->setFramebuffer(framebuffer);
    list->setViewports(plume::RenderViewport{0,0,float(pixels_w),float(pixels_h)});context->Render();renderer->end(list,framebuffer);
    layer_pass=-1;
    first_pass_drawn=layer==0;
    in_flight=true;return true;
}
#endif
void presented(){std::lock_guard lock(mutex);if(present_lost){std::fprintf(stderr,"SRW64_UI_PRESENT_BACK the pages' present reports again\n");present_lost=false;}in_flight=false;completed.notify_all();}
#ifdef SRW64_GL_RENDERER
void render_init_gl(){auto lock=lock_ui();gl_renderer=std::make_unique<recompui::RmlRenderInterface_GL>();ready=true;}
bool shown(){
    auto lock=lock_ui();
    if(!context)return false;
    for(int i=0;i<context->GetNumDocuments();++i)
        if(const auto* document=context->GetDocument(i);document!=fps_doc && document->IsVisible())return true;
    return false;
}
uint64_t readout_changes(){return fps_changes.load();}
// The pages are gathered (RmlUi's Render into the renderer's list) and then painted, so the
// graphics thread can ask first whether they changed: probe_gl gathers and gives the hash, 0
// when nothing of the UI is to be drawn, and a draw_gl for the same window right after paints
// what the probe gathered. The Switch keeps its last swap while the game's picture and this
// hash stay (graphics.cpp): a page left alone cost 7-15 ms every VI before.
bool gl_gathered=false;int gl_gathered_w=0,gl_gathered_h=0;bool gl_gathered_cover=false;uint64_t gl_gathered_hash=0;
uint64_t gather_gl(int width,int height,bool name_cover){
    gl_gathered=false;
    if(!context || !gl_renderer || width!=pixels_w || height!=pixels_h)return 0;
    if(names::request().visible && !name_cover)return 0;
    bool shown=false;
    for(int i=0;i<context->GetNumDocuments() && !shown;++i)shown=context->GetDocument(i)->IsVisible();
    if(!shown)return 0;
    layer_pass=-1;layer_now=0;
    gl_renderer->begin(width,height);context->Render();
    // A page up with nothing to paint still counts as drawn (1), as it did.
    const uint64_t hash=gl_renderer->finish();
    gl_gathered=true;gl_gathered_w=width;gl_gathered_h=height;gl_gathered_cover=name_cover;
    return gl_gathered_hash=(hash?hash:1)^(name_cover?0x9E3779B97F4A7C15ull:0);
}
void count_gl(UiClock::time_point asked,UiClock::time_point locked){
    const auto done=UiClock::now();
    std::lock_guard times(ui_times_mutex);
    ui_times.draw_wait+=ui_ms(asked,locked);ui_times.draw_work+=ui_ms(locked,done);
    ui_times.draw_max=std::max(ui_times.draw_max,ui_ms(asked,done));++ui_times.draws;
}
uint64_t probe_gl(int width,int height,bool name_cover){
    ++ui_draws;   // a frame of the UI has passed, painted again or kept (the screenshot's steps count them)
    const auto asked=UiClock::now();
    auto lock=lock_ui();
    const auto locked=UiClock::now();
    const uint64_t hash=gather_gl(width,height,name_cover);
    if(hash)count_gl(asked,locked);
    return hash;
}
bool draw_gl(int width,int height,bool name_cover){
    const auto asked=UiClock::now();
    auto lock=lock_ui();
    const auto locked=UiClock::now();
    if(!gl_gathered)++ui_draws;
    const bool probed=gl_gathered && gl_gathered_w==width && gl_gathered_h==height && gl_gathered_cover==name_cover;
    const uint64_t hash=probed?gl_gathered_hash:gather_gl(width,height,name_cover);
    gl_gathered=false;
    if(!hash)return false;
    gl_renderer->draw();
    count_gl(asked,locked);
    return true;
}
void render_shutdown_gl(){
    auto lock=lock_ui();ready=false;pictures::stop();
    if(initialized){name_page.reset();sheet.reset();sheet_text.clear();Rml::Shutdown();slant_instancer.reset();initialized=false;context=nullptr;settings_doc=link_doc=notice_doc=battle_doc=intermission_doc=upgrade_doc=parts_doc=ability_doc=swap_doc=title_doc=mini_doc=nullptr;}
    if(gl_renderer)gl_renderer->release_gl();
    gl_renderer.reset();
}
#endif
#ifndef SRW64_GL_ONLY
void render_shutdown(){auto lock=lock_ui();ready=false;pictures::stop();if(initialized){name_page.reset();sheet.reset();sheet_text.clear();Rml::Shutdown();slant_instancer.reset();initialized=false;context=nullptr;settings_doc=link_doc=notice_doc=battle_doc=intermission_doc=upgrade_doc=parts_doc=ability_doc=swap_doc=title_doc=mini_doc=nullptr;}renderer.reset();}
#endif
void shutdown(){app_menu::shutdown();input.flush_sdl();SDL_StopTextInput();window=nullptr;names::window_claim_input(false);link_page::window_claim_input(false);intermission_page::window_claim_input(false);upgrade_page::window_claim_input(false);parts_page::window_claim_input(false);ability_page::window_claim_input(false);swap_page::window_claim_input(false);title_page::window_claim_input(false);battle_page::window_claim_input(false);}
json tree(){auto lock=lock_ui();require();json docs=json::array();for(int i=0;i<context->GetNumDocuments();++i)if(context->GetDocument(i)->IsVisible())docs.push_back(describe(context->GetDocument(i)));return {{"backend","SDL2/RmlUi"},{"windows",json::array({{{"number",SDL_GetWindowID(window)},{"title",SDL_GetWindowTitle(window)},{"game",true},{"scale",pixel_ratio},{"views",{{"class","RmlContext"},{"children",docs}}}}})}};}
json click(const json& p){auto lock=lock_ui();require();float x=0,y=0;
    if(p.contains("text") || p.contains("id")){
        const std::string text=p.value("id",p.value("text",std::string{}));Rml::Element* found=nullptr;
        const auto search=[&]{for(bool exact:{true,false}){for(int i=context->GetNumDocuments()-1;i>=0 && !found;--i)found=find(context->GetDocument(i),text,exact);if(found)break;}};
        search();
        // A settings control on another page: turn to that page first, as a player would.
        if(!found && p.contains("id") && settings_open && settings_doc) {
            const unsigned before=settings_page;
            for(unsigned page=0;page<std::size(settings_pages) && !found;++page)if(page!=before){settings_show(page,"");sync();search();}
            if(!found){settings_show(before,"");sync();}
        }
        if(!found)throw debug::RpcError(debug::InvalidParams,"no visible control: "+text);
        for(auto* parent=found;parent;parent=parent->GetParentNode())if(parent->GetTagName()=="button" || parent->GetTagName()=="input"){found=parent;break;}
        if(found->HasAttribute("disabled"))throw debug::RpcError(debug::InvalidParams,"control is disabled: "+text);
        // A control scrolled out of its page is scrolled into view first, as a player would.
        found->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));context->Update();
        const auto a=found->GetAbsoluteOffset(),b=found->GetBox().GetSize();x=(a.x+b.x/2)/pixel_ratio;y=(a.y+b.y/2)/pixel_ratio;
    } else {x=p.at("x");y=p.at("y");}
    context->ProcessMouseMove(int(x*pixel_ratio),int(y*pixel_ratio),0);
    const int button=p.value("button","left")=="right"?1:0;
    for(int i=0;i<std::clamp(p.value("count",1),1,3);++i){context->ProcessMouseButtonDown(button,0);context->ProcessMouseButtonUp(button,0);}
    sync();input.flush_sdl();return {{"delivery","SDL/RmlUi"},{"point",{x,y}}};
}
json key(const json& p){
    std::string name=p.at("key");if(name=="return")name="Return";if(name=="delete")name="Backspace";if(name=="esc")name="Escape";
    SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=SDL_GetKeyFromName(name.c_str());if(e.key.keysym.sym==SDLK_UNKNOWN)throw debug::RpcError(debug::InvalidParams,"unknown SDL key");
    for(const auto& modifier:p.value("modifiers",json::array())){if(modifier=="cmd")e.key.keysym.mod|=KMOD_GUI;if(modifier=="control")e.key.keysym.mod|=KMOD_CTRL;if(modifier=="shift")e.key.keysym.mod|=KMOD_SHIFT;if(modifier=="option")e.key.keysym.mod|=KMOD_ALT;}
    if(!event(e))SDL_PushEvent(&e);e.type=SDL_KEYUP;event(e);return {{"delivery","SDL/RmlUi"},{"key",name}};
}
json type(const json& p){
    std::string text=p.value("text",std::string{});const bool marked=p.value("marked",false);
    if(p.value("unmark",false))text=preedit;
    if(marked){preedit=text;SDL_Event e{};e.type=SDL_TEXTEDITING_EXT;e.editExt.text=SDL_strdup(text.c_str());e.editExt.start=int(Rml::StringUtilities::LengthUTF8(text));event(e);}
    else { // SDL_TEXTINPUT has a fixed byte payload. Split only at UTF-8 boundaries.
        for(size_t start=0;start<text.size();){size_t end=std::min(start+31,text.size());while(end<text.size() && (static_cast<unsigned char>(text[end])&0xC0)==0x80)--end;
            SDL_Event e{};e.type=SDL_TEXTINPUT;text.copy(e.text.text,end-start,start);event(e);start=end;}
        preedit.clear();
    }
    return {{"delivery","SDL_TEXTEDITING/SDL_TEXTINPUT"},{"marked",marked}};
}
json menu(const json& p){
    auto lock=lock_ui();require();const auto path=p.value("path",std::vector<std::string>{});
    if(!path.empty()){
        const auto& wanted=path.back();
        if(wanted==localization::catalog().ui("settings_open") || wanted==localization::catalog().ui("settings_title")){
#if defined(__APPLE__) || defined(_WIN32)
            if(!app_menu::activate_settings())throw debug::RpcError(debug::ServerError,"application menu is not ready");
#else
            choose("settings-open");
#endif
            sync();return {{"opened","settings"}};
        }
        if(app_menu::activate(wanted)){sync();return {{"pressed",wanted}};}
        for(const auto& entry:rules::catalog)if(wanted==localization::catalog().ui(rules::ui_key(entry.id))){choose("settings-open");choose("rule:"+std::string(entry.id));sync();return {{"pressed",wanted}};}
        for(const auto& preset:rules::presets)if(wanted==localization::catalog().ui(std::string(preset.key))){choose("settings-open");choose("preset:"+std::string(preset.key));sync();return {{"pressed",wanted}};}
    }
    return {{"backend","SDL2/RmlUi"},{"settings",localization::catalog().ui("settings_open")},{"shortcut","Ctrl/Cmd+,"},{"native_menu",app_menu::available()}};
}
}

namespace srw64::settings_window {
void open(){ui::settings_open=true;ui::settings_release.hold();}
void close(){ui::physical_held=ui::held();ui::settings_open=false;}
bool visible(){return ui::settings_open;}
bool owns_input(){return ui::settings_open || ui::home_focus>=0 || ui::settings_release.pending();}
uint16_t filter_input(uint16_t buttons,bool held){return uint16_t(ui::settings_release.filter(buttons,ui::settings_open || ui::home_focus>=0,held || ui::physical_held.load()));}
void update(){}
void shutdown(){close();}
void control(const std::filesystem::path& directory){
    if(!std::getenv("SRW64_WINDOW_CONTROL"))return;static uint64_t sequence{};
    std::ifstream file(directory/"settings-control.json");const auto command=nlohmann::json::parse(file,nullptr,false);
    if(!command.is_object() || command.value("schema","")!="srw64.settings-control.v1" || command.value("sequence",uint64_t{})<=sequence)return;
    sequence=command.at("sequence");auto action=command.value("action",std::string{});
    if(action=="open")open();else if(action=="close")close();else if(action=="press")ui::click({{"id",command.at("id")}});
}
}
namespace srw64::notices {
void post(const std::string& kind,const std::string& text){std::lock_guard lock(ui::notice_mutex);nlohmann::json value={{"kind",kind},{"text",text},{"vi",srw64_current_vi()}};ui::notices_pending.push_back(value);ui::notices_kept.push_back(value);while(ui::notices_kept.size()>16)ui::notices_kept.pop_front();}
nlohmann::json recent(){std::lock_guard lock(ui::notice_mutex);return nlohmann::json(ui::notices_kept);}
}
namespace srw64::debug_ui {
void close_game_window(){SDL_Event event{};event.type=SDL_WINDOWEVENT;event.window.event=SDL_WINDOWEVENT_CLOSE;event.window.windowID=SDL_GetWindowID(ui::window);SDL_PushEvent(&event);}
nlohmann::json tree(const nlohmann::json&){return ui::tree();}
nlohmann::json summary(){
    auto lock=ui::lock_ui();
    nlohmann::json result={{"backend","SDL2/RmlUi"},{"ready",ui::context!=nullptr},{"focus",nullptr}};
    result["input_owners"]={{"battle",battle_page::owns_input()},{"intermission",intermission_page::owns_input()},{"upgrade",upgrade_page::owns_input()},{"parts",parts_page::owns_input()},{"ability",ability_page::owns_input()},{"swap",swap_page::owns_input()},{"names",names::owns_input()},{"link",link_page::owns_input()},{"settings",settings_window::owns_input()},{"locale",settings::owns_input()}};
    if(ui::window)result["active"]=bool(SDL_GetWindowFlags(ui::window)&SDL_WINDOW_INPUT_FOCUS);
    if(ui::context)if(auto* focused=ui::context->GetFocusElement())result["focus"]={{"id",focused->GetId()},{"class",focused->GetTagName()}};
    // The touch controls (docs/design/touch-controls.md): the scene, whether they show, what they hold.
    result["touch"]={{"supported",ui::touch_supported()},{"shown",ui::touch_shown},{"active",ui::touch_active()},{"scene",int(ui::touch_scene_id)},
                     {"buttons",ui::touch_buttons()},{"stick",ui::touch_fingers.stick()!=nullptr},{"editing",ui::touch_edit_on()}};
    return result;
}
nlohmann::json click(const nlohmann::json& p){return ui::click(p);}
nlohmann::json key(const nlohmann::json& p){return ui::key(p);}
nlohmann::json type(const nlohmann::json& p){return ui::type(p);}
nlohmann::json menu(const nlohmann::json& p){return ui::menu(p);}
nlohmann::json drop(const nlohmann::json& p) {
    // What a file dragged from the desktop does (SDL_DROPFILE), for testing MOD installs.
    const auto path=p.at("path").get<std::string>();
    ui::dropped(path);
    return {{"dropped",path}};
}
nlohmann::json compose(const std::filesystem::path&){return {{"backend","SDL2/RmlUi"},{"composited",false},{"reason","UI is already in the GPU frame"}};}
nlohmann::json capture(const nlohmann::json&,const std::filesystem::path&){throw debug::RpcError(debug::InvalidParams,"Shared settings use the game surface; request a game screenshot");}
}
