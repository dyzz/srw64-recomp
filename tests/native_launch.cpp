#include "app/launch.hpp"
#include "app/desktop.hpp"
#include "app/sha256.hpp"
#include "app/sram.hpp"
#include "json/json.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
using namespace srw64::app;
using json=nlohmann::json;
namespace {
unsigned checks{};
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
// A formatted card, as the game leaves SRAM after its first boot.
const std::string formatted_card=[]{std::string bytes(32768,'\0');std::copy(sram::magic.begin(),sram::magic.end(),bytes.begin());return bytes;}();
template<class F> void rejects(F f,const char* message){++checks;try{f();}catch(const std::exception&){return;}throw std::runtime_error(message);}
std::string env(const char* key){const auto* value=std::getenv(key);return value?value:"";}
json load(const fs::path& path){return json::parse(read_text(path,32*1024*1024));}
struct Fixture {
    fs::path root, previous_cwd;
    Options options;
    GameIdentity game;
    json data, manifest;
    Fixture() {
        previous_cwd=fs::current_path();
        for(unsigned i=0;i<100;++i) {
            root=fs::temp_directory_path()/("srw64-launch-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+'-'+std::to_string(i));
            if(fs::create_directory(root))break;
            if(i==99)throw std::runtime_error("No test directory");
        }
        options.rom=root/"a game.z64";options.content=root/"content";options.user_dir=root/"user data";
        atomic_write(options.rom,"synthetic ROM fixture, not original game data");
        game={"srw64-jp-rev0",sha256_file(options.rom),"test-game.bin",1,{{"fix-one",true},{"difficulty",false}}};
        fs::create_directories(options.content/"name-entry");
        atomic_write(options.content/"name-entry/face-27.png","synthetic portrait");
        json catalogs=json::object();
        for(const std::string locale:{"ja","en","zh-Hans"})catalogs[locale]={
            {"config",{{"locale",locale},{"font","test-font"},{"font_size",14},{"mode","replace"}}},
            {"entries",json::object()},{"ui",json::object()},{"catalog_sha256",std::string(64,'b')}};
        data=catalogs["ja"];
        data["schema"]="srw64.native-dialogue-data.v2";data["rom_sha256"]=game.rom_sha256;
        data["source_entries"]=json::object();data["glyphs"]=json::object();data["locale_catalogs"]=catalogs;
        data["name_entry_assets"]={{"schema","srw64.name-entry-assets.v1"},{"portraits",{{"27",{
            {"original","name-entry/face-27.png"},{"original_sha256",sha256_file(options.content/"name-entry/face-27.png")}}}}}};
        manifest={{"schema","srw64.standalone-content.v1"},{"baseline",game.baseline},{"rom_sha256",game.rom_sha256},
                  {"dialogue","dialogue.json"},{"resolution_scale",2},{"files",json::object()}};
        publish_content();
    }
    void publish_content() {
        atomic_write(options.content/"dialogue.json",data.dump());
        for(const auto* relative:{"dialogue.json","name-entry/face-27.png"})manifest["files"][relative]=sha256_file(options.content/relative);
        atomic_write(options.content/"manifest.json",manifest.dump());
    }
    ~Fixture(){std::error_code ignored;fs::current_path(previous_cwd,ignored);fs::remove_all(root,ignored);}
};
void relocated_boot_and_resume() {
    Fixture f;
    const auto moved=f.root/"moved content";
    fs::rename(f.options.content,moved);f.options.content=moved;
    fs::create_directory(f.root/"unrelated working directory");fs::current_path(f.root/"unrelated working directory");
    set_environment("SRW64_DEBUG","1");set_environment("SRW64_SCRIPT_INJECT","1");
    set_environment("SRW64_ROM_VARIANT","model5600");
    f.options.language="en";f.options.resolution_scale=4;f.options.mute=true;
    const auto fake_host=[&](int argc,char** argv) {
        check(argc==5 && argv[argc]==nullptr,"unexpected fresh host ABI");
        check(fs::path(argv[1])==f.options.rom,"ROM path lost on relocation");
        check(std::string(argv[3])=="0" && std::string(argv[4])=="-","interactive ABI changed");
        check(env("SRW64_INTERACTIVE")=="1" && env("SRW64_AUDIO_OUTPUT")=="0","interactive/audio settings");
        check(env("SRW64_DEBUG").empty() && env("SRW64_SCRIPT_INJECT").empty(),"development environment leaked");
        check(env("SRW64_ROM_VARIANT")=="jp","ROM variant leaked");
        check(env("SRW64_RULE_FIXES")=="fix-one","first launch default rules");
        check(env("SRW64_RESOLUTION_SCALE")=="4","resolution override lost");
        check(env("SRW64_ART_PACK").empty() && env("SRW64_IMAGE_MODE")=="original","HD enabled without a bundled HD folder");
        const auto native=load(env("SRW64_DIALOGUE_DATA"));
        check(native.at("config").at("locale")=="en","locale override not applied");
        check(fs::path(native.at("name_entry_assets").at("portraits").at("27").at("original").get<std::string>())==
              fs::canonical(f.options.content/"name-entry/face-27.png"),"portrait still points at old source directory");
        const auto output=fs::path(argv[2]);
        check(!fs::exists(output),"probe output existed before host startup");
        fs::create_directories(output/"runtime-data/saves");
        atomic_write(output/"runtime-data/saves"/f.game.save_file,formatted_card);
        // Simulate changing language and rules through the current native UI.
        atomic_write(env("SRW64_PRESENTATION_SETTINGS"),json({{"schema","srw64.presentation-settings.v1"},{"locale","ja"}}).dump());
        atomic_write(env("SRW64_RULE_SETTINGS"),json({{"schema","srw64.rule-settings.v1"},{"rules_version",1},{"fixes",json::array()}}).dump());
        return 0;
    };
    check(run_standalone(f.options,f.game,fake_host)==0,"first bootstrap failed");
    const auto pointer=read_text(f.options.user_dir/"last-session.txt",128);
    f.options.language.clear();
    check(run_standalone(f.options,f.game,[&](int argc,char** argv){
        check(argc==6,"resume did not stage SRAM");
        check(read_text(argv[5],32768)==formatted_card,"resume SRAM changed");
        check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")=="ja","saved locale ignored");
        check(env("SRW64_RULE_FIXES").empty(),"explicit saved original rules became defaults");
        return 7; // A failed host must not publish an apparently successful session.
    })==7,"host error code lost");
    check(read_text(f.options.user_dir/"last-session.txt",128)==pointer,"failed host replaced latest save");
    check(load(f.options.content/"dialogue.json").at("config").at("locale")=="ja","bootstrap mutated source content");
}
// Exercise the actual bootstrap/settings/SRAM code after moving a complete portable tree.
void portable_bootstrap_and_move(Platform platform) {
    Fixture f;
    fs::create_directory(f.root/"user-data");
    const EnvironmentLookup lookup=[&](const char*){return f.root.string();};
    auto options=prepare_desktop_launch({},f.root,platform,lookup);
    options.rom=f.options.rom;options.content=f.options.content;
    const DesktopUi ui{[]() -> std::optional<fs::path>{throw std::runtime_error("portable opened picker");},
                       [](const std::string& error){throw std::runtime_error(error);},{}};
    const auto launch=[&](const Options& selected,const DesktopReady& ready) {
        return run_standalone(selected,f.game,[&](int,char** argv){
            ready();
            check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")==system_language(),"portable did not boot in the system's language");
            atomic_write(env("SRW64_PRESENTATION_SETTINGS"),json({{"schema","srw64.presentation-settings.v1"},
                {"locale","ja"},{"show_fps",true}}).dump());
            const auto output=fs::path(argv[2]);fs::create_directories(output/"runtime-data/saves");
            atomic_write(output/"runtime-data/saves"/f.game.save_file,formatted_card);
            return 0;
        });
    };
    check(run_desktop(options,f.game.rom_sha256,ui,launch)==0,"portable first boot failed");
    const auto before=f.root,after=fs::path(f.root.string()+"-moved");
    fs::rename(before,after);f.root=after;
    options=prepare_desktop_launch({},after,platform,lookup);options.content=after/"content";
    check(options.language.empty(),"portable saved language was forced");
    check(run_desktop(options,f.game.rom_sha256,ui,[&](const Options& selected,const DesktopReady& ready){
        return run_standalone(selected,f.game,[&](int count,char** argv){
            ready();
            check(count==6 && read_text(argv[5],32768)==formatted_card,"moved portable SRAM not restored");
            check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")=="ja","moved portable language not restored");
            check(load(env("SRW64_PRESENTATION_SETTINGS")).value("show_fps",false),"moved portable settings lost");
            check(fs::path(argv[1])==after/"a game.z64","moved portable ROM path stale");
            return 0;
        });
    })==0,"moved portable boot failed");
}
void installed_and_imported_languages(Platform platform) {
    Fixture f;
    const EnvironmentLookup lookup=[&](const char*){return f.root.string();};
    Options requested;requested.rom=f.options.rom;requested.content=f.options.content;
    auto options=prepare_desktop_launch(requested,f.root,platform,lookup);
    const DesktopUi ui{[]() -> std::optional<fs::path>{throw std::runtime_error("unexpected picker");},
                       [](const std::string& error){throw std::runtime_error(error);},{}};
    const auto run=[&](const Options& selected,const std::string& expected,bool change_language) {
        return run_desktop(selected,f.game.rom_sha256,ui,[&](const Options& chosen,const DesktopReady& ready){
            return run_standalone(chosen,f.game,[&](int,char**){
                ready();
                check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")==expected,"Windows language policy did not reach bootstrap");
                if(change_language)atomic_write(env("SRW64_PRESENTATION_SETTINGS"),json({
                    {"schema","srw64.presentation-settings.v1"},{"locale","en"},{"show_fps",true}}).dump());
                return 0;
            });
        });
    };
    check(run(options,system_language(),true)==0,"ordinary first launch not in the system's language");
    options=prepare_desktop_launch(requested,f.root,platform,lookup);
    check(run(options,"en",false)==0,"ordinary saved language not restored");
    const auto appdata=options.user_dir;
    const auto original=read_text(appdata/"presentation.json",65536);
    // Creating an empty local folder imports the existing English settings before defaults.
    fs::create_directory(f.root/"user-data");
    options=prepare_desktop_launch(requested,f.root,platform,lookup);
    check(run(options,"en",false)==0,"first local launch overwrote imported English with its default");
    check(read_text(appdata/"presentation.json",65536)==original,"portable import changed installed settings");
    check(load(options.user_dir/"presentation.json").value("show_fps",false),"portable import lost other settings");
    // An explicit user directory stays isolated even with the local folder present.
    requested.user_dir=f.root/"custom";fs::create_directory(requested.user_dir);
    atomic_write(requested.user_dir/"presentation.json",json({{"schema","srw64.presentation-settings.v1"},{"locale","ja"}}).dump());
    options=prepare_desktop_launch(requested,f.root,platform,lookup);
    check(run(options,"ja",false)==0 && !options.sync_system,"custom directory was not isolated");
}
void fail_closed() {
    Fixture f;
    bool unexpectedly_called=false;
    const auto no_host=[&](int,char**)->int{unexpectedly_called=true;return 0;};
    auto wrong=f.game;wrong.rom_sha256=std::string(64,'0');
    bool called=false;
    rejects([&]{run_standalone(f.options,wrong,[&](int,char**){called=true;return 0;});},"wrong ROM accepted");
    check(!called && !fs::exists(f.options.user_dir),"invalid ROM created a play session");
    atomic_write(f.options.content/"name-entry/face-27.png","changed");
    rejects([&]{run_standalone(f.options,f.game,no_host);},"modified portrait accepted");
    f.publish_content(); // Still disagrees with the portrait hash embedded in dialogue.
    rejects([&]{run_standalone(f.options,f.game,no_host);},"portrait/data inventory disagreement accepted");
    f.data["name_entry_assets"]["portraits"]["27"]["original_sha256"]=sha256_file(f.options.content/"name-entry/face-27.png");
    f.data["name_entry_assets"]["portraits"]["27"]["original"]="../outside.png";f.publish_content();
    rejects([&]{run_standalone(f.options,f.game,no_host);},"unlisted portrait path accepted");
    f.data["name_entry_assets"]["portraits"]["27"]["original"]="name-entry/face-27.png";
    f.data["name_entry_assets"]["portraits"]["27"]["hd"]="/private/hd.png";f.publish_content();
    rejects([&]{run_standalone(f.options,f.game,no_host);},"unsupported HD path accepted");
    f.data["name_entry_assets"]["portraits"]["27"].erase("hd");f.publish_content();
    f.options.language="unknown";
    rejects([&]{run_standalone(f.options,f.game,no_host);},"unregistered locale accepted");
    f.options.language="en";
    atomic_write(f.options.user_dir/"presentation.json","broken json");
    atomic_write(f.options.user_dir/"rules.json","broken json");
    rejects([&]{run_standalone(f.options,f.game,no_host);},"broken saved rules accepted");
    f.options.rules="original";
    check(run_standalone(f.options,f.game,[](int,char**){return 0;})==0,"explicit settings did not recover broken preferences");
    check(!fs::exists(f.options.user_dir/"last-session.txt"),"no-save host published a save pointer");
    f.options.rules.reset();
    atomic_write(f.options.user_dir/"rules.json",json({{"schema","srw64.rule-settings.v1"},{"rules_version",1},{"fixes",{"unknown"}}}).dump());
    rejects([&]{run_standalone(f.options,f.game,no_host);},"unknown saved rule accepted");
    check(!unexpectedly_called,"a rejected bootstrap entered the host");
}
void touch_preferences() {
    Fixture f;
    fs::create_directories(f.options.user_dir);
    atomic_write(f.options.user_dir/"presentation.json",json({{"schema","srw64.presentation-settings.v1"},
        {"locale","ja"},{"touch_opacity",0},{"dialogue_font_size",18},
        {"filter","filters/crt/zfast-crt.slangp"},{"bezel","bezels/arcade.png"},{"show_fps",true},{"cheats",{"funds"}}}).dump());
    f.options.language="en";
    check(run_standalone(f.options,f.game,[&](int,char**) {
        const auto saved=load(env("SRW64_PRESENTATION_SETTINGS"));
        check(saved.at("touch_opacity")==0,"language override lost touch preferences");
        check(saved.at("dialogue_font_size")==18,"language override lost dialogue text size");
        check(saved.at("locale")=="en","language override did not set the language");
        check(saved.value("filter","")=="filters/crt/zfast-crt.slangp" && saved.value("bezel","")=="bezels/arcade.png",
              "language override lost the filter or bezel");
        check(saved.value("show_fps",false) && saved.at("cheats")==json({"funds"}),"language override lost the game's own settings");
        return 0;
    })==0,"touch preferences launch failed");
}
// No --language and nothing saved (the first launch): the system's language when the
// content has it (here ja and en, ja its own), and nothing written for it.
void first_launch_language() {
    Fixture f;
    const auto expected=f.data["locale_catalogs"].contains(system_language())?system_language():std::string("ja");
    check(run_standalone(f.options,f.game,[&](int,char**) {
        check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")==expected,"first launch not in the system's language");
        return 0;
    })==0,"first launch failed");
    check(!fs::exists(f.options.user_dir/"presentation.json"),"the first launch's language saved as a choice");
}
// A launcher (tools/release/recomplauncher.json) may write a setting before the first
// start, as a file with neither schema nor locale: the start keeps it, in the system's
// language, and writes nothing for the language; a file that is not JSON is still refused.
void launcher_partial_settings() {
    Fixture f;
    fs::create_directories(f.options.user_dir);
    const auto file=f.options.user_dir/"presentation.json";
    atomic_write(file,"{\n  \"ui_size\": \"large\"\n}\n");
    const auto expected=f.data["locale_catalogs"].contains(system_language())?system_language():std::string("ja");
    check(run_standalone(f.options,f.game,[&](int,char**) {
        check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")==expected,"launcher-written settings changed the language");
        return 0;
    })==0,"launcher-written settings refused");
    check(load(file).value("ui_size","")=="large" && !load(file).contains("locale"),"launcher-written settings rewritten");
    f.options.language="en";
    check(run_standalone(f.options,f.game,[](int,char**){return 0;})==0,"language choice over launcher-written settings failed");
    check(load(file).value("ui_size","")=="large" && load(file).value("locale","")=="en","language choice lost the launcher's setting");
    f.options.language.clear();
    // Its language choice, written before the game ever started (issue #29: 0.5.3 refused it):
    // that language, the file kept as the launcher wrote it.
    const auto launcher_language=[&](const std::string& written,const std::string& locale) {
        atomic_write(file,written);
        check(run_standalone(f.options,f.game,[&](int,char**) {
            check(load(env("SRW64_DIALOGUE_DATA")).at("config").at("locale")==locale,"the launcher's language not used");
            return 0;
        })==0,"launcher-written language refused");
        check(load(file)==json::parse(written),"launcher-written language rewritten");
    };
    launcher_language("{\"locale\":\"en\"}","en");
    launcher_language("{\"locale\":\"zh-Hans\",\"ui_size\":\"standard\",\"refresh_rate\":\"display\",\"map_unit_icons\":\"hd\"}","zh-Hans");
    atomic_write(file,"{\"locale\":5}");
    rejects([&]{run_standalone(f.options,f.game,[](int,char**){return 0;});},"a locale that is not a name accepted");
    atomic_write(file,"broken json");
    rejects([&]{run_standalone(f.options,f.game,[](int,char**){return 0;});},"unreadable settings accepted without --language");
}
// A full-HD bundle (tools/release/prepare_hd_bundle.py): the launcher looks for hd
// beside the executable when it is not inside a .app.
void make_pack(const fs::path& hd) {
    fs::create_directories(hd/"art/page-portraits");fs::create_directories(hd/"native-marker");
    atomic_write(hd/"hd.json",json({{"schema","srw64.hd-bundle.v1"}}).dump());
    atomic_write(hd/"art/rt64.json","{}");
    atomic_write(hd/"art/page-portraits/face.png","synthetic HD portrait");
    atomic_write(hd/"art/srw64-page-portraits.json",json({{"schema","srw64.page-portraits.v1"},
        {"portraits",{{"5:6","page-portraits/face.png"}}}}).dump());
    atomic_write(hd/"native-marker/manifest.json","{}");
}
void bundled_hd(const fs::path& beside) {
    const auto hd=beside/"hd";
    struct Remove{fs::path path;~Remove(){std::error_code ignored;fs::remove_all(path,ignored);}} cleanup{hd};
    fs::remove_all(hd);
    make_pack(hd);
    Fixture f;
    auto& face=f.data["name_entry_assets"]["portraits"]["27"];face["resource_id"]=5;face["palette_id"]=6;
    const auto art=[&](unsigned image,unsigned palette){return json{{"path","name-entry/face-27.png"},
        {"sha256",sha256_file(f.options.content/"name-entry/face-27.png")},{"resources",{image,palette}}};};
    f.data["battle_assets"]={{"schema","srw64.battle-assets.v1"},{"units",json::object()},
        {"portraits",{{"0",art(5,6)},{"1",art(7,8)}}}};
    f.publish_content();
    f.options.language="en";
    check(run_standalone(f.options,f.game,[&](int,char**) {
        check(fs::equivalent(env("SRW64_ART_PACK"),hd/"art"),"bundled art not loaded");
        check(env("SRW64_HD_AVAILABLE")=="1" && env("SRW64_IMAGE_MODE")=="hd","bundled HD does not start on");
        check(fs::equivalent(env("SRW64_NATIVE_MARKER"),hd/"native-marker"),"bundled marker pack not loaded");
        check(env("SRW64_NATIVE_MODELS").empty(),"a missing model pack was set");
        const auto native=load(env("SRW64_DIALOGUE_DATA"));
        const auto hd_of=[](const json& row){return fs::path(row.at("hd").get<std::string>());};
        check(fs::equivalent(hd_of(native.at("name_entry_assets").at("portraits").at("27")),hd/"art/page-portraits/face.png"),
              "name-entry portrait has no HD image");
        const auto& battle=native.at("battle_assets").at("portraits");
        check(fs::equivalent(hd_of(battle.at("0")),hd/"art/page-portraits/face.png"),"battle portrait has no HD image");
        check(!battle.at("1").contains("hd"),"a portrait without an HD image got one");
        return 0;
    })==0,"bundled HD launch failed");
}
// A downloaded pack unpacked into the user directory as hd/ wins over no pack;
// a pack of another version or an incomplete one is an error, not a silent Original.
void installed_hd() {
    Fixture f;
    auto& face=f.data["name_entry_assets"]["portraits"]["27"];face["resource_id"]=5;face["palette_id"]=6;
    f.publish_content();
    f.options.language="en";
    const auto hd=f.options.user_dir/"hd";
    make_pack(hd);
    check(run_standalone(f.options,f.game,[&](int,char**) {
        check(fs::equivalent(env("SRW64_ART_PACK"),hd/"art") && env("SRW64_IMAGE_MODE")=="hd","installed HD pack not loaded");
        return 0;
    })==0,"installed HD launch failed");
    atomic_write(hd/"hd.json",json({{"schema","srw64.hd-bundle.v0"}}).dump());
    rejects([&]{run_standalone(f.options,f.game,[](int,char**){return 0;});},"an HD pack of another version was accepted");
    fs::remove(hd/"hd.json");
    rejects([&]{run_standalone(f.options,f.game,[](int,char**){return 0;});},"an incomplete HD pack was accepted");
}
// Prepared mode must expose the same player override directory even with no update/MOD.
void prepared_dialogue_overrides() {
    Fixture f;
    const auto data=f.options.user_dir/"game";
    fs::create_directories(data);
    atomic_write(data/"prepared.json",json({{"schema",prepared_schema},{"format",prepared_format},
        {"rom_sha256",f.game.rom_sha256},{"locale","en"},{"locales",{"ja","en"}},{"resolution_scale",2}}).dump());
    set_environment("SRW64_DIALOGUE_TEXT","stale-desktop-bundle");
    set_environment("SRW64_DIALOGUE_OVERRIDES","stale-desktop-player");
    check(run_prepared(f.options,f.game,[&](int,char**) {
        check(env("SRW64_DIALOGUE_TEXT").empty(),"prepared mode reopened stale bundled files");
        check(fs::path(env("SRW64_DIALOGUE_OVERRIDES"))==f.options.user_dir/"dialogue","prepared player override root missing");
        check(fs::path(env("SRW64_DIALOGUE_TABLES"))==data/"dialogue.bin","prepared table path missing");
        return 0;
    })==0,"prepared launch failed");
}
// Custom campaigns (campaign_switch.hpp): the main game offers the installed ones and where
// each keeps its saves; a start in one (--campaign) plays from its own library.
void campaigns() {
    Fixture f;
    check(run_standalone(f.options,f.game,[&](int,char**) {
        check(fs::path(env("SRW64_SAVE_LIBRARY"))==f.options.user_dir/"saves","main game's saves");
        check(fs::path(env("SRW64_CAMPAIGN_SAVES"))==f.options.user_dir/"campaigns","campaign saves root");
        check(env("SRW64_CAMPAIGN_DIRS").starts_with((f.options.user_dir/"campaigns").string()),"installed campaigns not offered");
        check(env("SRW64_CAMPAIGN").empty(),"a campaign without --campaign");
        return 0;
    })==0,"main game launch failed");
    const auto image=f.root/"sample.json";
    atomic_write(image,json({{"schema","srw64.campaign-image.v1"},{"id","srw64.sample"},{"stages",json::array()}}).dump());
    f.options.campaign=image;
    check(run_standalone(f.options,f.game,[&](int,char**) {
        check(env("SRW64_CAMPAIGN")==image.string(),"campaign not passed to the host");
        check(fs::path(env("SRW64_SAVE_LIBRARY"))==f.options.user_dir/"campaigns"/"srw64.sample"/"saves","campaign saves not apart");
        return 0;
    })==0,"campaign launch failed");
    atomic_write(f.root/"bad.json",json({{"schema","srw64.campaign-image.v1"},{"id","../escape"}}).dump());
    f.options.campaign=f.root/"bad.json";
    rejects([&]{run_standalone(f.options,f.game,[](int,char**){return 0;});},"a campaign id with a path was accepted");
}
}
int main(int,char** argv){try{relocated_boot_and_resume();portable_bootstrap_and_move(Platform::Windows);portable_bootstrap_and_move(Platform::Linux);
    installed_and_imported_languages(Platform::Windows);installed_and_imported_languages(Platform::Linux);fail_closed();touch_preferences();first_launch_language();launcher_partial_settings();bundled_hd(fs::absolute(argv[0]).parent_path());installed_hd();prepared_dialogue_overrides();campaigns();
    std::cout<<checks<<" bootstrap checks passed\n";return 0;}
catch(const std::exception& error){std::cerr<<"FAILED: "<<error.what()<<'\n';return 1;}}
