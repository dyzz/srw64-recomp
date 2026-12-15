#include <SDL.h>
#include "presentation_settings.hpp"
#include "steam_deck.hpp"
#include "game_frame.hpp"
#include "app/runtime.hpp"
#include "native_dialogue.hpp"
#include "modal_input.hpp"
#include "localization/catalog.hpp"
#include "json/json.hpp"
#include "input_bindings.hpp"
#include "cheats.hpp"
#include "game_speed.hpp"
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <algorithm>
#include <vector>
#include <mutex>

namespace srw64::settings {
namespace {
std::atomic_bool applying{},awaiting_release{};
ModalInputRelease release_gate;
uint64_t applying_request{};
std::string applying_locale,last_error,page;
std::filesystem::path destination,output,input_destination;
// input.json (SRW64_INPUT_SETTINGS): the actions whose bindings differ from the defaults,
// each device's inputs by SDL name ("Z", "Return"; "a", "leftshoulder", "righty-").
void save_bindings(const input::Bindings& bindings) {
    if(input_destination.empty())return;
    const auto defaults=input::default_bindings();
    nlohmann::json keyboard=nlohmann::json::object(),controller=nlohmann::json::object();
    for(size_t i=0;i<input::action_count;++i) {
        const auto id=std::string(input::actions[i].id);
        if(bindings.keys[i]!=defaults.keys[i]){auto& row=keyboard[id]=nlohmann::json::array();for(int key:bindings.keys[i])row.push_back(key_name(key));}
        if(bindings.pads[i]!=defaults.pads[i]){auto& row=controller[id]=nlohmann::json::array();for(const auto& p:bindings.pads[i])row.push_back(pad_input_name(p));}
    }
    try{srw64::app::atomic_write(input_destination,nlohmann::json({{"schema","srw64.input-bindings.v1"},{"keyboard",keyboard},{"controller",controller}}).dump(2)+"\n");}
    catch(const std::exception& error){last_error=error.what();}
}
input::Bindings load_bindings(const nlohmann::json& saved) {
    auto bindings=input::default_bindings();
    if(!saved.is_object() || saved.value("schema","")!="srw64.input-bindings.v1")return bindings;
    for(size_t i=0;i<input::action_count;++i) {
        const auto id=std::string(input::actions[i].id);
        // Names this build does not know are dropped; an action keeps an empty list if the player cleared it.
        if(saved.contains("keyboard") && saved["keyboard"].contains(id) && saved["keyboard"][id].is_array()) {
            bindings.keys[i].clear();
            for(const auto& name:saved["keyboard"][id])if(name.is_string())if(const int key=key_from_name(name.get<std::string>());key>0)bindings.keys[i].push_back(key);
        }
        if(saved.contains("controller") && saved["controller"].contains(id) && saved["controller"][id].is_array()) {
            bindings.pads[i].clear();
            for(const auto& name:saved["controller"][id])if(name.is_string())if(const auto p=pad_input_from_name(name.get<std::string>()))bindings.pads[i].push_back(*p);
        }
    }
    return bindings;
}
std::atomic<BattleUi> battle{BattleUi::Native};
std::atomic_bool map_icons_hd{true};
std::atomic_bool msaa_on{true},msaa_started{true};
std::atomic<unsigned> picture_scale_chosen{0},picture_scale_started{0};
#if defined(__ANDROID__)
// Android is being tuned on the phone (docs/design/android-port.md): the readout starts on.
// The Switch's starts off as the desktop's: it covered the pages' top right corner there.
constexpr bool fps_default=true;
#else
constexpr bool fps_default=false;
#endif
std::atomic_bool unified_weapons{true};
std::atomic_bool native_intermission{true},native_name_entry{true},native_title{true},fps_shown{fps_default},launch_fullscreen{false},debug_on{false},web_link_on{false},hints_always{false},mouse_on{true},mod_music_on{true},mod_voice_on{true},mod_voice_wait_on{true};
std::atomic<unsigned> mod_music_percent{100},mod_voice_percent{100};
std::atomic<int> voice_speed_choice{0};   // 0 follow, 1 original, 2 mute
const char* const voice_speed_names[]={"follow","original","mute"};
std::atomic<RefreshRate> refresh_choice{RefreshRate::Original};
std::mutex endpoint_mutex;
DebugEndpoint endpoint_now;
std::atomic<int> size_choice{-1};  // UiSize, or -1 until the player chooses
std::mutex look_mutex;   // bezel and filter, read by the render thread
std::string bezel_path,filter_path;
std::atomic<unsigned> filter_lines{1};
std::atomic<unsigned> touch_alpha{100};
touch_pad::Customs touch_placed;   // under look_mutex
std::atomic<unsigned> dialogue_size{13};
std::atomic_bool dialogue_size_changed{};
void persist(const std::filesystem::path& path,const std::string& locale) {
    auto saved=nlohmann::json({{"schema","srw64.presentation-settings.v1"},{"locale",locale},
        {"battle_ui",battle_ui_name(battle)},{"intermission_ui",native_intermission?"native":"original"},{"weapon_upgrade",unified_weapons?"unified":"single"},{"name_entry_ui",native_name_entry?"native":"original"},
        {"map_unit_icons",map_icons_hd?"hd":"original"},{"msaa",msaa_on.load()},{"picture_scale",picture_scale_chosen.load()},{"title_ui",native_title?"native":"original"},{"settings_page",page},{"aspect",frame::wide?"auto":"4:3"},{"show_fps",fps_shown.load()},{"fullscreen_on_launch",launch_fullscreen.load()},
        {"game_speed",srw64::game_speed::level.load()},{"refresh_rate",refresh_rate_name(refresh_choice.load())},
        {"debug_interface",debug_on.load()},{"web_link",web_link_on.load()},{"dialogue_hints",hints_always?"always":"auto"},{"mouse_controls",mouse_on.load()},
        {"mod_music",mod_music_on.load()},{"mod_music_volume",mod_music_percent.load()},
        {"mod_voice",mod_voice_on.load()},{"mod_voice_volume",mod_voice_percent.load()},{"mod_voice_speed",voice_speed_names[voice_speed_choice.load()]},{"mod_voice_wait",mod_voice_wait_on.load()},
        {"touch_opacity",touch_alpha.load()},{"dialogue_font_size",dialogue_size.load()}});
    if(size_choice>=0)saved["ui_size"]=ui_size_name(UiSize(size_choice.load()));
    // The region chosen last for a language with regions ({"zh-Hant": "zh-Hant-HK"}), which
    // the language list and F7 enter it at while another language is read.
    if(const auto regions=localization::chosen_regions();!regions.empty())saved["regions"]=regions;
    auto cheat_ids=nlohmann::json::array();
    for(const auto& entry:srw64::cheats::catalog)if(srw64::cheats::active()&entry.bit)cheat_ids.push_back(entry.id);
    if(!cheat_ids.empty())saved["cheats"]=cheat_ids;
    {
        std::lock_guard lock(look_mutex);
        auto placed=nlohmann::json::object();
        for(size_t i=0;i<touch_pad::control_count;++i) {
            const auto& control=touch_placed[i];
            if(control==touch_pad::Custom{})continue;
            auto entry=nlohmann::json::object();
            if(control.moved){entry["x"]=control.x;entry["y"]=control.y;}
            if(control.scale!=100)entry["scale"]=control.scale;
            placed[std::string(touch_pad::control_ids[i])]=entry;
        }
        if(!placed.empty())saved["touch_layout"]=placed;
        if(!bezel_path.empty())saved["bezel"]=bezel_path;
        if(!filter_path.empty())saved["filter"]=filter_path;
    }
    saved["filter_scale"]=filter_lines.load();
    srw64::app::atomic_write(path,saved.dump(2)+"\n");
}
void apply(const std::string& locale) {
    if(applying || release_gate.pending() || destination.empty())return;
    try {
        applying_locale=locale;
        applying_request=dialogue::request_locale(applying_locale);
        release_gate.hold();awaiting_release=true;applying=true;last_error.clear();
    } catch(const std::exception& error) {last_error=error.what();}
}
}
void request_locale(const std::string& locale){apply(locale);}
BattleUi battle_ui(){return battle.load();}
const char* battle_ui_name(BattleUi ui){return ui==BattleUi::HD?"hd":ui==BattleUi::Original?"original":"native";}
BattleUi battle_ui_from(std::string_view name){return name=="hd"?BattleUi::HD:name=="original"?BattleUi::Original:BattleUi::Native;}
void set_battle_ui(BattleUi ui) {
    battle=ui;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
UiSize ui_size() {
    const int choice=size_choice.load();
#if defined(__ANDROID__) || defined(__SWITCH__)
    // A phone or handheld screen, like the Deck's (docs/design/android-port.md); the Switch
    // too, docked or not (switch-port.md).
    return choice>=0?UiSize(choice):UiSize::Largest;
#else
    return choice>=0?UiSize(choice):on_steam_deck()?UiSize::Largest:UiSize::Standard;
#endif
}
const char* ui_size_name(UiSize size){return size==UiSize::Largest?"largest":size==UiSize::Large?"large":"standard";}
float ui_scale(UiSize size){return size==UiSize::Largest?1.5f:size==UiSize::Large?1.25f:1.f;}
void set_ui_size(UiSize size) {
    size_choice=int(size);
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool wide_picture(){return frame::wide.load();}
void set_wide_picture(bool wide) {
    frame::wide=wide;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool hd_map_unit_icons(){return map_icons_hd.load();}
void set_hd_map_unit_icons(bool hd) {
    map_icons_hd=hd;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool msaa(){return msaa_on.load();}
bool msaa_at_start(){return msaa_started.load();}
void set_msaa(bool on) {
    msaa_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool fullscreen_on_launch(){return launch_fullscreen.load();}
void set_fullscreen_on_launch(bool on) {
    launch_fullscreen=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool show_fps(){return fps_shown.load();}
void set_show_fps(bool show) {
    fps_shown=show;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
const char* refresh_rate_name(RefreshRate rate){return rate==RefreshRate::Original?"original":rate==RefreshRate::Sixty?"60":"display";}
RefreshRate refresh_rate_from(const std::string& name){return name=="original"?RefreshRate::Original:name=="60"?RefreshRate::Sixty:RefreshRate::Display;}
RefreshRate refresh_rate(){return refresh_choice.load();}
namespace {
#ifdef SRW64_GL_ONLY
std::atomic<uint8_t> features_bits{8};
#else
std::atomic<uint8_t> features_bits{7};
#endif
}
RendererFeatures renderer_features() {
    const uint8_t bits=features_bits.load();
    return {bool(bits&1),bool(bits&2),bool(bits&4),bool(bits&8)};
}
void set_renderer_features(RendererFeatures f){features_bits=uint8_t((f.interpolation?1:0)|(f.msaa?2:0)|(f.filters?4:0)|(f.picture_scale?8:0));}
unsigned picture_scale(){return picture_scale_chosen.load();}
unsigned picture_scale_at_start(){return picture_scale_started.load();}
void set_picture_scale(unsigned scale) {
    picture_scale_chosen=std::min(scale,3u);
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
void set_refresh_rate(RefreshRate rate) {
    refresh_choice=rate;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
unsigned game_speed_level(){return srw64::game_speed::level.load();}
unsigned game_speed_top(){return srw64::game_speed::top_level();}
bool game_speed_double(){return game_speed_level()>1;}
void set_game_speed_level(unsigned level) {
    srw64::game_speed::level=std::clamp(level,1u,game_speed_top());
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}

bool dialogue_hints_always(){return hints_always.load();}
void set_dialogue_hints_always(bool always) {
    hints_always=always;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool mouse_controls(){return mouse_on.load();}
void set_mouse_controls(bool on) {
    mouse_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool mod_music(){return mod_music_on.load();}
void set_mod_music(bool on) {
    mod_music_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
unsigned mod_music_volume(){return mod_music_percent.load();}
void set_mod_music_volume(unsigned percent) {
    mod_music_percent=std::min(percent,100u);
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool mod_voice(){return mod_voice_on.load();}
void set_mod_voice(bool on) {
    mod_voice_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
unsigned mod_voice_volume(){return mod_voice_percent.load();}
void set_mod_voice_volume(unsigned percent) {
    mod_voice_percent=std::min(percent,100u);
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
const char* mod_voice_speed(){return voice_speed_names[voice_speed_choice.load()];}
void set_mod_voice_speed(const std::string& mode) {
    for(int i=0;i<3;++i)if(mode==voice_speed_names[i])voice_speed_choice=i;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool mod_voice_wait(){return mod_voice_wait_on.load();}
void set_mod_voice_wait(bool on) {
    mod_voice_wait_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool debug_interface(){return debug_on.load();}
void set_debug_interface(bool on) {
    debug_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool web_link(){return web_link_on.load();}
void set_web_link(bool on) {
    web_link_on=on;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool debug_interface_forced() {
    const char* flag=std::getenv("SRW64_DEBUG");
    return flag && std::string(flag)=="1";
}
DebugEndpoint debug_endpoint(){std::lock_guard lock(endpoint_mutex);return endpoint_now;}
void set_debug_endpoint(DebugEndpoint endpoint){std::lock_guard lock(endpoint_mutex);endpoint_now=std::move(endpoint);}
void save_now() {
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
unsigned touch_opacity(){return touch_alpha.load();}
void set_touch_opacity(unsigned percent){touch_alpha=std::clamp(percent,0u,100u);save_now();}
touch_pad::Customs touch_customs(){std::lock_guard lock(look_mutex);return touch_placed;}
void set_touch_customs(const touch_pad::Customs& customs){{std::lock_guard lock(look_mutex);touch_placed=customs;}save_now();}
unsigned dialogue_font_size(){return dialogue_size.load();}
void set_dialogue_font_size(unsigned size,bool remember) {
    if(dialogue_size.exchange(std::clamp(size,10u,18u))!=std::clamp(size,10u,18u) && remember)
        dialogue_size_changed=true;
}
std::string bezel(){std::lock_guard lock(look_mutex);return bezel_path;}
void set_bezel(const std::string& path){{std::lock_guard lock(look_mutex);bezel_path=path;}save_now();}
std::string filter(){std::lock_guard lock(look_mutex);return filter_path;}
void set_filter(const std::string& path){{std::lock_guard lock(look_mutex);filter_path=path;}save_now();}
unsigned filter_scale(){return filter_lines.load();}
void set_filter_scale(unsigned scale){filter_lines=std::min(scale,4u);save_now();}
namespace {
std::filesystem::path user_folder(){return destination.empty()?output:destination.parent_path();}
}
std::filesystem::path data_folder(){return user_folder();}
namespace {
// RetroArch's own folders where it is installed: its overlays and its slang shaders.
std::vector<std::filesystem::path> retroarch_folders(const char* leaf) {
    std::vector<std::filesystem::path> bases;
    const auto env=[](const char* key){const char* v=std::getenv(key);return v?std::filesystem::path(v):std::filesystem::path();};
#if defined(__APPLE__)
    if(!env("HOME").empty())bases.push_back(env("HOME")/"Library/Application Support/RetroArch");
#elif defined(_WIN32)
    if(!env("APPDATA").empty())bases.push_back(env("APPDATA")/"RetroArch");
    bases.push_back("C:/RetroArch-Win64");
#else
    if(!env("XDG_CONFIG_HOME").empty())bases.push_back(env("XDG_CONFIG_HOME")/"retroarch");
    if(!env("HOME").empty()) {
        bases.push_back(env("HOME")/".config/retroarch");
        bases.push_back(env("HOME")/".var/app/org.libretro.RetroArch/config/retroarch");
        bases.push_back(env("HOME")/".local/share/Steam/steamapps/common/RetroArch");
    }
#endif
    std::vector<std::filesystem::path> found;
    std::error_code error;
    for(const auto& base:bases)if(std::filesystem::is_directory(base/leaf,error))found.push_back(base/leaf);
    return found;
}
// Beside the program: Contents/Resources in the macOS app, the program's folder on Linux
// (package_macos.py, build_linux.py); in a development build, build/filters copied by CMake.
// On Android, the resources the app unpacks from the APK (build_game.py).
std::filesystem::path shipped(const char* name) {
#ifdef __ANDROID__
    return srw64::app::bundled_resource(name);
#else
    std::filesystem::path base;
    if(char* path=SDL_GetBasePath()){base=path;SDL_free(path);}
    std::error_code error;
    return !base.empty() && std::filesystem::is_directory(base/name,error)?base/name:std::filesystem::path();
#endif
}
std::vector<LookFolder> roots(const char* ours,const char* theirs) {
    std::vector<LookFolder> list;
    if(auto folder=shipped(ours);!folder.empty())list.push_back({LookFolder::builtin,folder});
    list.push_back({LookFolder::mine,user_folder()/ours});
    for(auto& folder:retroarch_folders(theirs))list.push_back({LookFolder::retroarch,std::move(folder)});
    return list;
}
// The player's folders, with a note on what goes in them, the first time the window opens.
constexpr const char* kFiltersReadme=
    "Filters: RetroArch slang shader presets (.slangp). Copy a preset with the .slang files and images it uses,\n"
    "keeping its folder layout (most use ../include or ../../include); any subfolders. Settings > General > Filter.\n\n"
    "滤镜：RetroArch 的 slang 着色器预设（.slangp）。连同它用到的 .slang 和图片一起复制进来，保持原来的文件夹结构\n"
    "（很多预设会引用 ../include 或 ../../include），子文件夹随意。在 设置 > 通用 > 滤镜 里选择。\n\n"
    "フィルター：RetroArch の slang シェーダープリセット（.slangp）。使う .slang と画像ごと、フォルダ構成を保って\n"
    "コピーしてください（../include を参照するものが多い）。設定 > 一般 > フィルター で選びます。\n";
constexpr const char* kBezelsReadme=
    "Bezels: an image (.png) with a transparent window in the middle, or a RetroArch overlay .cfg naming one\n"
    "(overlay0_overlay = name.png). The window is fitted to the 4:3 picture. Settings > General > Bezel, with the\n"
    "aspect ratio at 4:3.\n\n"
    "框体：中间有透明窗口的图片（.png），或者指向这种图片的 RetroArch overlay .cfg（overlay0_overlay = 图片名.png）。\n"
    "透明窗口会自动对准 4:3 画面。画面比例选 4:3 后，在 设置 > 通用 > 框体 里选择。\n\n"
    "ベゼル：中央に透明な窓がある画像（.png）、またはそれを指す RetroArch の overlay .cfg。\n"
    "窓は 4:3 の画面に合わせます。画面比率を 4:3 にして 設定 > 一般 > ベゼル で選びます。\n";
void make_folder(const std::filesystem::path& folder,const char* readme) {
    std::error_code error;
    std::filesystem::create_directories(folder,error);
    if(!error && !std::filesystem::exists(folder/"README.txt",error))std::ofstream(folder/"README.txt")<<readme;
}
}
#if defined(__vita__) || defined(__SWITCH__)
std::vector<LookFolder> bezel_roots(){return {};}
std::vector<LookFolder> filter_roots(){return {};}
#else
std::vector<LookFolder> bezel_roots(){return roots("bezels","overlays");}
std::vector<LookFolder> filter_roots(){return roots("filters","shaders/shaders_slang");}
#endif
unsigned cheats(){return srw64::cheats::active();}
void set_cheats(unsigned switches) {
    srw64::cheats::set_active(switches);
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool native_intermission_ui(){return native_intermission.load();}
void set_native_intermission_ui(bool native) {
    native_intermission=native;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool unified_weapon_upgrades(){return unified_weapons.load();}
void set_unified_weapon_upgrades(bool unified) {
    unified_weapons=unified;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool native_name_entry_ui(){return native_name_entry.load();}
void set_native_name_entry_ui(bool native) {
    native_name_entry=native;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool native_title_ui(){return native_title.load();}
void set_native_title_ui(bool native) {
    native_title=native;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
std::string settings_page(){return page;}
void set_settings_page(const std::string& value) {
    page=value;
    if(destination.empty())return;
    try {persist(destination,localization::catalog().locale);}catch(const std::exception& error){last_error=error.what();}
}
bool owns_input(){return applying.load() || awaiting_release.load() || release_gate.pending();}
uint32_t filter_input(uint32_t input){return release_gate.filter(input,applying,awaiting_release);}
void release_input_when(bool all_keys_released){if(!applying && all_keys_released)awaiting_release=false;}
bool failed(){return !last_error.empty();} // Main-window thread only.
void update() {
    if(dialogue_size_changed.exchange(false))save_now();
    if(!applying)return;
    const auto status=dialogue::locale_status();if(status.completed<applying_request)return;
    last_error=status.error;
    if(last_error.empty())try {persist(destination,applying_locale);}catch(const std::exception& error){last_error=error.what();}
    std::ofstream(output/"settings-result.json")<<nlohmann::json({{"schema","srw64.settings-result.v1"},
        {"request",applying_request},{"locale",localization::catalog().locale},{"requested_locale",applying_locale},
        {"saved",last_error.empty()},{"error",last_error}}).dump(2)<<'\n';
    if(!last_error.empty())std::fprintf(stderr,"SRW64_LANGUAGE_ERROR %s\n",last_error.c_str());
    applying=false;
}
void window_init(SDL_Window* window,const std::filesystem::path& directory) {
    output=directory;
    if(const auto* path=std::getenv("SRW64_PRESENTATION_SETTINGS"))destination=path;
    // The player's filters/ and bezels/ (docs/native/bezels-and-filters.md); the PS Vita
    // has neither.
#if !defined(__vita__) && !defined(__SWITCH__)
    if(!destination.empty()){make_folder(user_folder()/"filters",kFiltersReadme);make_folder(user_folder()/"bezels",kBezelsReadme);}
#endif
    if(!destination.empty()) {
        std::ifstream file(destination);
        const auto saved=nlohmann::json::parse(file,nullptr,false);
        if(saved.is_object()){battle=battle_ui_from(saved.value("battle_ui","native"));native_intermission=saved.value("intermission_ui","native")!="original";native_name_entry=saved.value("name_entry_ui","native")!="original";native_title=saved.value("title_ui","native")!="original";}
        if(saved.is_object())map_icons_hd=saved.value("map_unit_icons","hd")!="original";
        if(saved.is_object())unified_weapons=saved.value("weapon_upgrade","unified")!="single";
        if(saved.is_object() && saved.contains("msaa") && saved["msaa"].is_boolean())msaa_on=msaa_started=saved["msaa"].get<bool>();
        if(saved.is_object() && saved.contains("picture_scale") && saved["picture_scale"].is_number_unsigned() && saved["picture_scale"].get<unsigned>()<=3)
            picture_scale_chosen=picture_scale_started=saved["picture_scale"].get<unsigned>();
        if(saved.is_object() && saved.contains("settings_page") && saved["settings_page"].is_string())page=saved["settings_page"].get<std::string>();
        if(saved.is_object() && saved.contains("aspect") && saved["aspect"].is_string())frame::wide=saved["aspect"].get<std::string>()!="4:3";
        if(saved.is_object() && saved.contains("show_fps") && saved["show_fps"].is_boolean())fps_shown=saved["show_fps"].get<bool>();
        if(saved.is_object() && saved.contains("fullscreen_on_launch") && saved["fullscreen_on_launch"].is_boolean())launch_fullscreen=saved["fullscreen_on_launch"].get<bool>();
        if(saved.is_object() && saved.contains("game_speed") && saved["game_speed"].is_number_unsigned())
            srw64::game_speed::level=std::clamp(saved["game_speed"].get<unsigned>(),1u,srw64::game_speed::top_level());
        if(saved.is_object())refresh_choice=refresh_rate_from(saved.value("refresh_rate","original"));
        if(saved.is_object() && saved.contains("debug_interface") && saved["debug_interface"].is_boolean())debug_on=saved["debug_interface"].get<bool>();
        if(saved.is_object() && saved.contains("web_link") && saved["web_link"].is_boolean())web_link_on=saved["web_link"].get<bool>();
        if(saved.is_object())hints_always=saved.value("dialogue_hints","auto")=="always";
        if(saved.is_object() && saved.contains("mouse_controls") && saved["mouse_controls"].is_boolean())mouse_on=saved["mouse_controls"].get<bool>();
        if(saved.is_object() && saved.contains("regions") && saved["regions"].is_object()) {
            std::map<std::string,std::string> regions;
            for(const auto& [language,locale]:saved["regions"].items())if(locale.is_string())regions[language]=locale.get<std::string>();
            // The locale being read keeps its own region (activate chose it).
            regions.erase(localization::family(localization::catalog().locale));
            localization::set_chosen_regions(regions);
        }
        if(saved.is_object() && saved.contains("mod_music") && saved["mod_music"].is_boolean())mod_music_on=saved["mod_music"].get<bool>();
        if(saved.is_object() && saved.contains("mod_music_volume") && saved["mod_music_volume"].is_number_unsigned())
            mod_music_percent=std::min(saved["mod_music_volume"].get<unsigned>(),100u);
        if(saved.is_object() && saved.contains("mod_voice") && saved["mod_voice"].is_boolean())mod_voice_on=saved["mod_voice"].get<bool>();
        if(saved.is_object() && saved.contains("mod_voice_volume") && saved["mod_voice_volume"].is_number_unsigned())
            mod_voice_percent=std::min(saved["mod_voice_volume"].get<unsigned>(),100u);
        if(saved.is_object() && saved.contains("mod_voice_speed") && saved["mod_voice_speed"].is_string())
            for(int i=0;i<3;++i)if(saved["mod_voice_speed"].get<std::string>()==voice_speed_names[i])voice_speed_choice=i;
        if(saved.is_object() && saved.contains("mod_voice_wait") && saved["mod_voice_wait"].is_boolean())mod_voice_wait_on=saved["mod_voice_wait"].get<bool>();
        if(saved.is_object() && saved.contains("dialogue_font_size") && saved["dialogue_font_size"].is_number_unsigned())
            dialogue_size=std::clamp(saved["dialogue_font_size"].get<unsigned>(),10u,18u);
        if(saved.is_object() && saved.contains("touch_opacity") && saved["touch_opacity"].is_number_unsigned())
            touch_alpha=std::clamp(saved["touch_opacity"].get<unsigned>(),0u,100u);
        if(saved.is_object()) {
            std::lock_guard lock(look_mutex);
            // By control, so a control a later version adds keeps its default place.
            if(saved.contains("touch_layout") && saved["touch_layout"].is_object())
                for(size_t i=0;i<touch_pad::control_count;++i) {
                    const auto entry=saved["touch_layout"].find(std::string(touch_pad::control_ids[i]));
                    if(entry==saved["touch_layout"].end() || !entry->is_object())continue;
                    auto& control=touch_placed[i];
                    if(entry->contains("x") && entry->contains("y") && (*entry)["x"].is_number() && (*entry)["y"].is_number()) {
                        control.moved=true;
                        control.x=std::clamp((*entry)["x"].get<float>(),0.f,1.f);control.y=std::clamp((*entry)["y"].get<float>(),0.f,1.f);
                    }
                    if(entry->contains("scale") && (*entry)["scale"].is_number_unsigned())
                        control.scale=std::clamp((*entry)["scale"].get<unsigned>(),touch_pad::min_scale,touch_pad::max_scale);
                }
            if(saved.contains("bezel") && saved["bezel"].is_string())bezel_path=saved["bezel"].get<std::string>();
            if(saved.contains("filter") && saved["filter"].is_string())filter_path=saved["filter"].get<std::string>();
            if(saved.contains("filter_scale") && saved["filter_scale"].is_number_unsigned())filter_lines=std::min(saved["filter_scale"].get<unsigned>(),4u);
        }
        if(saved.is_object() && saved.contains("cheats") && saved["cheats"].is_array() && !std::getenv("SRW64_CHEATS")) {
            unsigned value=0;
            for(const auto& id:saved["cheats"])if(id.is_string())value|=srw64::cheats::bits_of(id.get<std::string>());
            srw64::cheats::set_active(value);
        }
        if(saved.is_object() && saved.contains("ui_size") && saved["ui_size"].is_string()) {
            const auto name=saved["ui_size"].get<std::string>();
            for(const auto size:{UiSize::Standard,UiSize::Large,UiSize::Largest})if(name==ui_size_name(size))size_choice=int(size);
        }
    }
    // For comparisons: SRW64_ASPECT=4:3 or auto for a run, saved only if changed.
    if(const auto* aspect=std::getenv("SRW64_ASPECT"))frame::wide=std::string(aspect)!="4:3";
    if(const auto* path=std::getenv("SRW64_INPUT_SETTINGS"))input_destination=path;
    if(!input_destination.empty() && srw64::app::present(input_destination)) {
        std::ifstream file(input_destination);
        input::live_bindings().set(load_bindings(nlohmann::json::parse(file,nullptr,false)),false);
    }
    input::live_bindings().set_saver(save_bindings);
}
std::string key_name(int key){return SDL_GetScancodeName(SDL_Scancode(key));}
std::string key_display_name(int key) {
    const std::string name=SDL_GetKeyName(SDL_GetKeyFromScancode(SDL_Scancode(key)));
    return name.empty()?key_name(key):name;
}
int key_from_name(const std::string& name){return int(SDL_GetScancodeFromName(name.c_str()));}
std::string pad_input_name(const input::PadInput& p) {
    if(p.kind==input::PadInput::Button){const char* name=SDL_GameControllerGetStringForButton(SDL_GameControllerButton(p.index));return name?name:"";}
    const char* name=SDL_GameControllerGetStringForAxis(SDL_GameControllerAxis(p.index));
    return std::string(name?name:"")+(p.kind==input::PadInput::AxisMinus?"-":"+");
}
std::optional<input::PadInput> pad_input_from_name(const std::string& name) {
    if(name.empty())return std::nullopt;
    if(name.back()=='+' || name.back()=='-') {
        const auto axis=SDL_GameControllerGetAxisFromString(name.substr(0,name.size()-1).c_str());
        if(axis==SDL_CONTROLLER_AXIS_INVALID)return std::nullopt;
        return input::axis(uint8_t(axis),name.back()=='-'?-1:1);
    }
    const auto button=SDL_GameControllerGetButtonFromString(name.c_str());
    if(button==SDL_CONTROLLER_BUTTON_INVALID)return std::nullopt;
    return input::button(uint8_t(button));
}

void control(SDL_Window*,const std::filesystem::path& directory) {
    if(!std::getenv("SRW64_WINDOW_CONTROL"))return;
    static uint64_t sequence{};
    std::ifstream file(directory/"language-control.json");
    const auto command=nlohmann::json::parse(file,nullptr,false);
    if(!command.is_object() || command.value("schema","")!="srw64.language-hotkey.v1" ||
       command.value("sequence",uint64_t{})<=sequence)return;
    sequence=command.at("sequence");
    SDL_Event event{};event.type=SDL_KEYDOWN;event.key.keysym.sym=SDLK_F7;
    event.key.keysym.mod=command.value("command_modifier",false)?KMOD_CTRL:KMOD_NONE;
    event.key.repeat=command.value("repeat",false);SDL_PushEvent(&event);
    event.type=SDL_KEYUP;SDL_PushEvent(&event);
    std::ofstream(directory/"language-key.json")<<nlohmann::json({{"schema","srw64.language-key.v1"},
        {"sequence",sequence},{"request",dialogue::locale_status().request},{"key","F7"},{"backend","SDL"}}).dump(2)<<'\n';
}

void shutdown(){}
}
