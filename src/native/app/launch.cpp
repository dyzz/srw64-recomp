#include "launch.hpp"
#include "rom_order.hpp"
#include "sha256.hpp"
#include "rom_import.hpp"
#include "json/json.hpp"
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>

namespace srw64::app {
namespace {
using json=nlohmann::json;
json read_json(const fs::path& path, size_t limit=32*1024*1024) {
    const auto value=json::parse(read_text(path,limit));
    if(!value.is_object())throw std::runtime_error("Expected a JSON object: "+path.string());
    return value;
}
std::vector<std::string> selected_rules(const Options& options,const GameIdentity& game,const fs::path& path) {
    std::set<std::string> selected, known;
    for(const auto& rule:game.rules)known.insert(rule.id);
    if(options.rules) {
        if(*options.rules!="original" && *options.rules!="fixed" && *options.rules!="all")throw std::runtime_error("Unknown rule preset");
        for(const auto& rule:game.rules)
            if(*options.rules=="all" || (*options.rules=="fixed" && rule.enabled_by_default))selected.insert(rule.id);
    } else if(fs::exists(path)) {
        const auto data=read_json(path,65536);
        if(data.value("schema","")!="srw64.rule-settings.v1" || data.value("rules_version",0u)!=game.rules_version)
            throw std::runtime_error("Invalid rules settings; pass --rules to replace them explicitly");
        selected=data.at("fixes").get<std::set<std::string>>();
        for(const auto& id:selected)if(!known.contains(id))throw std::runtime_error("Unknown saved rule: "+id);
    } else {
        for(const auto& rule:game.rules)if(rule.enabled_by_default)selected.insert(rule.id);
    }
    std::vector<std::string> result;
    for(const auto& rule:game.rules)if(selected.contains(rule.id))result.push_back(rule.id);
    return result;
}
}

// The id a compiled campaign (srw64.campaign-image.v1) declares; it names the campaign's
// save library, so the session needs it before it opens one.
static std::string read_campaign_id(const fs::path& campaign) {
    // Stage images make a compiled campaign a few hundred KB; 64 MiB is only a sanity bound.
    const auto document=json::parse(read_text(campaign,64u<<20),nullptr,false);
    if(document.is_discarded() || (document.value("schema","")!="srw64.campaign-image.v1" && document.value("schema","")!="srw64.campaign-image.v2"))
        throw std::runtime_error("Not a compiled campaign (srw64.campaign-image.v1 / v2): "+campaign.string());
    auto id=document.value("id",std::string());
    if(!valid_campaign_id(id))throw std::runtime_error("A campaign id is 1-64 letters, digits, '.', '_' or '-': "+campaign.string());
    return id;
}

// A picture the HD pack's lists name and its folder lacks (hd_texture.hpp present()) is left
// out, and the page shows the game's own. The Switch's pack is whole, and packed.
bool hd_picture(const fs::path& file) {
#ifdef __SWITCH__
    (void)file;
    return true;
#else
    std::error_code error;
    if(fs::is_regular_file(fs::path(file).replace_extension(".mwtex"),error))return true;
    // A portrait or a pose in JPEG has its transparency beside it (compress_hd.py).
    return fs::is_regular_file(file,error) &&
        (file.extension()!=".jpg" || fs::is_regular_file(fs::path(file).replace_extension(".alpha.png"),error));
#endif
}

// The HD pack's pictures for the pages (the battle page, the name page, the Library), beside
// the originals in the dialogue data: page portraits by (image, palette) and whole unit poses by
// (scene, atlas, palette), as profile.py's unit_lookup. `folder` is the pack's art folder.
void attach_hd_art(json& data,const fs::path& folder) {
    auto& portraits=data.at("name_entry_assets").at("portraits");
    const auto pages=read_json(folder/"srw64-page-portraits.json");
    if(pages.value("schema","")!="srw64.page-portraits.v1")throw std::runtime_error("Unsupported HD page portraits");
    const auto& index=pages.at("portraits");
    const auto attach=[&](json& row,unsigned image,unsigned palette) {
        const auto key=std::to_string(image)+":"+std::to_string(palette);
        if(!index.contains(key))return;
        if(const auto file=folder/index.at(key).get<std::string>();hd_picture(file))row["hd"]=file.string();
    };
    for(auto& [id,portrait]:portraits.items())
        attach(portrait,portrait.at("resource_id").get<unsigned>(),portrait.at("palette_id").get<unsigned>());
    if(data.contains("battle_assets"))for(auto& [id,art]:data["battle_assets"].at("portraits").items())
        attach(art,art.at("resources").at(0).get<unsigned>(),art.at("resources").at(1).get<unsigned>());
    // Whole HD unit poses by (scene, atlas, palette), as profile.py's unit_lookup.
    if(const auto units_index=folder/"srw64-units-hd.json";fs::is_regular_file(units_index) && data.contains("battle_assets")) {
        const auto poses=read_json(units_index);
        if(poses.value("schema","")!="srw64.unit-images.v1")throw std::runtime_error("Unsupported HD unit poses");
        std::map<std::string,std::string> by_triplet;
        for(const auto& row:poses.at("images"))
            by_triplet[std::to_string(row.at("scene").get<unsigned>())+":"+std::to_string(row.at("atlas").get<unsigned>())+":"+std::to_string(row.at("palette").get<unsigned>())]=row.at("file").get<std::string>();
        for(auto& [id,art]:data["battle_assets"].at("units").items()) {
            if(!art.contains("resources"))continue;
            const auto& r=art.at("resources");
            const auto key=std::to_string(r.at(0).get<unsigned>())+":"+std::to_string(r.at(1).get<unsigned>())+":"+std::to_string(r.at(2).get<unsigned>());
            if(const auto found=by_triplet.find(key);found!=by_triplet.end() && hd_picture(folder/found->second))art["hd"]=(folder/found->second).string();
        }
    }
}

int run_standalone(const Options& requested,const GameIdentity& game,const HostMain& host,const ContentImporter& importer) {
    boot_step("rom check");
    Options options=requested;
    if(!options.campaign.empty())options.campaign_id=read_campaign_id(options.campaign);
    if(game.save_file.empty() || game.save_file.find_first_of("/\\:")!=std::string::npos ||
       game.save_file=="." || game.save_file=="..")throw std::runtime_error("Invalid game save filename");
    // A .v64 or .n64 dump loads through a .z64 copy (rom_order.hpp).
    options.rom=z64_rom(options.rom,absolute_path(options.user_dir.empty()?default_user_dir():options.user_dir),game.rom_sha256);
    boot_step("session");
    auto content=options.content;
    std::unique_ptr<Session> owned_session;
    // The importer has just checked its cache's every file against the manifest.
    const bool imported=content.empty() && !importer;
    if(content.empty()) {
        // Lock before importing. Two launches cannot create/consume a partial
        // cache, and an import failure cannot update the committed save pointer.
        owned_session=std::make_unique<Session>(options);
        const auto cache=owned_session->user_dir()/"content-cache";
        boot_step("content cache");
        content=importer ? importer(options.rom,cache,game.rom_sha256)
                         : prepare_rom_content(options.rom,cache,embedded_import_spec(),game.rom_sha256);
    }
    boot_step("content verify");
    const auto root=canonical_path(content);
    const auto manifest_path=content_path(root,"manifest.json");
    const auto manifest=read_json(manifest_path,1024*1024);
    if(manifest.value("schema","")!="srw64.standalone-content.v1" ||
       manifest.at("baseline")!=game.baseline || manifest.at("rom_sha256")!=game.rom_sha256)
        throw std::runtime_error("Content does not match the supported baseline/schema");
    const auto& files=manifest.at("files");
    if(!files.is_object() || files.empty() || files.size()>2048)throw std::runtime_error("Invalid content inventory");
    std::map<std::string,fs::path> verified;
    for(const auto& [relative,digest]:files.items()) {
        const auto path=content_path(root,relative);
        if(!imported && sha256_file(path)!=digest.get<std::string>())throw std::runtime_error("Content integrity check failed: "+relative);
        verified.emplace(relative,path);
    }
    boot_step("dialogue read");
    const auto dialogue_name=manifest.at("dialogue").get<std::string>();
    if(!verified.contains(dialogue_name))throw std::runtime_error("Dialogue is absent from the content inventory");
    auto data=read_json(verified.at(dialogue_name));
    boot_step("dialogue setup");
    if(data.value("schema","")!="srw64.native-dialogue-data.v2" || data.at("rom_sha256")!=game.rom_sha256)
        throw std::runtime_error("Unsupported native dialogue data");
    // An image is a verified file of its own, or a range of one ("art.pack#<offset>:<size>",
    // the importer's since version 4; the pack's digest covers it).
    const auto resolve=[&](const std::string& reference,const json& digest)->std::optional<std::string> {
        const auto mark=reference.find('#');
        const auto file=reference.substr(0,mark);
        if(!verified.contains(file))return std::nullopt;
        if(mark==std::string::npos)return digest==files.at(file)?std::optional(verified.at(file).string()):std::nullopt;
        return verified.at(file).string()+reference.substr(mark);
    };
    auto& portraits=data.at("name_entry_assets").at("portraits");
    for(auto& [id,portrait]:portraits.items()) {
        const auto path=resolve(portrait.at("original").get<std::string>(),portrait.at("original_sha256"));
        if(!path)throw std::runtime_error("Portrait is absent from the verified inventory: "+id);
        if(portrait.contains("hd"))throw std::runtime_error("This standalone milestone supports Original content only");
        portrait["original"]=*path;
    }
    if(data.contains("battle_assets"))for(const char* group:{"units","portraits"})
        for(auto& [id,art]:data["battle_assets"].at(group).items()) {
            const auto path=resolve(art.at("path").get<std::string>(),art.at("sha256"));
            if(!path)throw std::runtime_error("Battle art is absent from the verified inventory: "+id);
            art["path"]=*path;
        }
    // The HD pack (tools/release/prepare_hd_bundle.py): the compiled art, the page
    // portraits by (image, palette), and the model packs. A downloaded pack goes in
    // the user directory as hd/, or as hd/ in the game's own folder (beside the .app
    // on macOS, beside the program elsewhere); a full-HD build bundles it as
    // Contents/Resources/hd. The first of these that exists is used.
    const auto installed=fs::absolute(options.user_dir.empty()?default_user_dir():options.user_dir)/"hd";
    const auto beside=beside_game("hd");
    const auto hd=fs::exists(installed)?installed:!beside.empty()?beside:bundled_resource("hd");
    if(!hd.empty() && fs::exists(hd)) {
        const auto about=hd/"hd.json";
        if(!fs::is_regular_file(about) || read_json(about,1024*1024).value("schema","")!="srw64.hd-bundle.v1"
           || !fs::is_regular_file(hd/"art"/"rt64.json"))
            throw std::runtime_error("The HD pack at "+hd.string()+" is incomplete or of another version: "
                                     "replace it with the pack for this release, or remove it to play in Original");
    }
    const bool hd_art=!hd.empty() && fs::exists(hd);
    if(hd_art)attach_hd_art(data,hd/"art");
    unsigned scale=options.resolution_scale ? options.resolution_scale : manifest.at("resolution_scale").get<unsigned>();
    if(scale<1 || scale>8)throw std::runtime_error("Resolution scale must be in 1..8");

    if(!owned_session)owned_session=std::make_unique<Session>(options);
    boot_step("settings");
    auto& session=*owned_session;
    const auto language_file=session.user_dir()/"presentation.json";
    std::string locale=options.language,battle_ui="native",intermission_ui="native",name_entry_ui="native",title_ui="native",settings_page,ui_size,aspect="auto",map_unit_icons="hd";
    unsigned touch_opacity=100;
    unsigned dialogue_font_size=data.at("config").value("font_size",13u);
    json kept=json::object();  // valid saved settings: an explicit --language keeps what it does not set
    if(fs::exists(language_file)) {
        // Unreadable settings count as invalid: an explicit --language replaces them.
        json saved=json::object();bool readable=false;
        try{saved=read_json(language_file,65536);readable=true;}catch(const std::exception&){}
        // A launcher (RecompLauncher's recomplauncher.json) may write a setting or two before
        // the first start: an object with no schema is kept as such a part. Its locale, the
        // launcher's language choice, is the language; without one it stays the system's
        // until the player picks one. 0.5.3 refused a part with a locale (issue #29).
        const bool ours=readable && saved.value("schema","")=="srw64.presentation-settings.v1";
        const bool partial=readable && !ours && saved.is_object() && !saved.contains("schema") &&
                           (!saved.contains("locale") || saved["locale"].is_string());
        if(!ours && !partial) {
            if(locale.empty())throw std::runtime_error("Invalid language settings; pass --language to replace them explicitly");
        } else {
            kept=saved;
            if(locale.empty() && (ours || saved.contains("locale")))locale=saved.at("locale").get<std::string>();
            battle_ui=saved.value("battle_ui","native");
            intermission_ui=saved.value("intermission_ui","native");
            name_entry_ui=saved.value("name_entry_ui","native");
            title_ui=saved.value("title_ui","native");
            settings_page=saved.value("settings_page","");
            ui_size=saved.value("ui_size","");
            aspect=saved.value("aspect","auto");
            map_unit_icons=saved.value("map_unit_icons","hd");
            if(saved.contains("touch_opacity") && saved["touch_opacity"].is_number_unsigned())
                touch_opacity=std::clamp(saved["touch_opacity"].get<unsigned>(),0u,100u);
            if(saved.contains("dialogue_font_size") && saved["dialogue_font_size"].is_number_unsigned())
                dialogue_font_size=std::clamp(saved["dialogue_font_size"].get<unsigned>(),10u,18u);
        }
    }
    const auto catalogs=data.at("locale_catalogs");
    // No setting yet (the first launch): the system's language, as long as the player has
    // not chosen one in the settings window; the content's own when it has no such catalog.
    // A language package's locale (docs/design/mod-language-packs.md) is not in the content:
    // the session starts in the first-launch language and the host switches to the package's
    // once it has read the packages (SRW64_LOCALE); without the package, it stays there.
    std::string package_locale;
    if(!locale.empty() && !catalogs.contains(locale)) {
        static const std::regex tag("[a-z]{2,3}(-[A-Za-z0-9]{2,8})*");
        if(!std::regex_match(locale,tag))throw std::runtime_error("Locale is not available in this content: "+locale);
        package_locale=locale;locale.clear();
    }
    if(locale.empty()) {
        locale=system_language();
        if(!catalogs.contains(locale))locale=data.at("config").at("locale").get<std::string>();
    }
    if(!catalogs.contains(locale))throw std::runtime_error("Locale is not available in this content: "+locale);
    for(const auto& [key,value]:catalogs.at(locale).items())data[key]=value;
    if(data.at("config").at("locale")!=locale)throw std::runtime_error("Locale registry identity mismatch");
    const auto rules_file=session.user_dir()/"rules.json";
    const auto rules=selected_rules(options,game,rules_file);
    std::string rule_names;
    for(const auto& id:rules){if(!rule_names.empty())rule_names+=',';rule_names+=id;}
    if(options.rules)atomic_write(rules_file,json({{"schema","srw64.rule-settings.v1"},
        {"rules_version",game.rules_version},{"fixes",rules}}).dump(2)+"\n");
    if(!options.language.empty()) {
        // The game's own settings (filter, bezel, cheats, FPS and the rest) stay as they were.
        json settings=kept;
        settings.update(json{{"schema","srw64.presentation-settings.v1"},
            {"locale",package_locale.empty()?locale:package_locale},{"battle_ui",battle_ui},{"intermission_ui",intermission_ui},{"name_entry_ui",name_entry_ui},{"title_ui",title_ui},{"settings_page",settings_page},{"aspect",aspect},
            {"touch_opacity",touch_opacity},{"dialogue_font_size",dialogue_font_size},{"map_unit_icons",map_unit_icons}});
        if(!ui_size.empty())settings["ui_size"]=ui_size;  // absent until the player chooses one
        atomic_write(language_file,settings.dump(2)+"\n");
    }
    const auto dialogue=session.session_dir()/"dialogue.json";
    boot_step("dialogue write");
    {
        auto text=data.dump();
        text+='\n';
        atomic_write(dialogue,text);
    }
    boot_step("host start");

    // Do not inherit development probes, scripted inputs or another ROM variant. A test may
    // point the update check at its own server (update_check.hpp), or show Android's touch
    // controls on a desktop and play them with the mouse (SRW64_TOUCH_PAD=1, frontend.cpp), or
    // build the pages as before to compare (SRW64_PAGE_REBUILD, SRW64_SYNC_PAGE_IMAGES, frontend.cpp).
    // A player may also pick the graphics API (SRW64_GRAPHICS_API=vulkan or d3d12, graphics.cpp):
    // some AMD integrated GPUs reset their driver under D3D12 (issue #12).
    std::map<std::string,std::string> inherited;
    for(const char* key:{"SRW64_UPDATE_URL","SRW64_TOUCH_PAD","SRW64_PAGE_REBUILD","SRW64_SYNC_PAGE_IMAGES","SRW64_GRAPHICS_API",
                         // The 120 Hz scheduler's fallback and comparisons (src/host/sched_rate.hpp).
                         "SRW64_VI_RATE","SRW64_VI_AUDIO","SRW64_FORCE_FAST","SRW64_RT64_BASE","SRW64_PRESENT_PACE","SRW64_RT64_RATE_HINT",
                         "SRW64_FFMPEG",
                         // The GL host's picture scale, to compare on slow renderers (graphics.cpp).
                         "SRW64_GL_SCALE",
                         // A GPU listed for the start-up check's test (windows/gpu_rules.hpp).
                         "SRW64_GPU_RULE_TEST",
                         // The battle animation as the original places it, to compare (src/host/battle_spread.hpp).
                         "SRW64_BATTLE_SPREAD",
                         // 0: the world map's ships without their own anti-aliasing (src/host/native_marker.cpp).
                         "SRW64_SHIP_AA"})
        if(const char* value=std::getenv(key);value && *value)inherited[key]=value;
    clear_runtime_environment();
    for(const auto& [key,value]:inherited)set_environment(key,value);
    for(const auto& [key,value]:std::map<std::string,std::string>{
        {"SRW64_INTERACTIVE","1"},{"SRW64_ROM_VARIANT","jp"},
        {"SRW64_AUDIO_OUTPUT",options.mute?"0":"1"},{"SRW64_NATIVE_NAME_ENTRY","1"},
        {"SRW64_DIALOGUE_DATA",dialogue.string()},{"SRW64_PRESENTATION_SETTINGS",language_file.string()},
        // The player's key and controller bindings (input_bindings.hpp), beside the language.
        {"SRW64_INPUT_SETTINGS",(session.user_dir()/"input.json").string()},
        // The update check's switch and its last result (update_check.hpp).
        {"SRW64_UPDATE_STATE",(session.user_dir()/"update.json").string()},
        // This release's text update from the website, when one is installed (text_update.hpp).
        {"SRW64_TEXT_UPDATES",(session.user_dir()/"text").string()},
        {"SRW64_RULE_SETTINGS",rules_file.string()},{"SRW64_RULE_FIXES",rule_names},
        // The save library: extended slots, and the card published as the game saves.
        {"SRW64_SAVE_LIBRARY",session.saves_dir().string()},
        // HD starts on when the bundle has it; F6 or the settings window switch to Original.
        {"SRW64_HD_AVAILABLE",hd_art?"1":"0"},{"SRW64_IMAGE_MODE",hd_art?"hd":"original"},{"SRW64_RESOLUTION_SCALE",std::to_string(scale)},
        // The dialogue text shipped with the program, and the player's own edits.
        {"SRW64_DIALOGUE_TEXT",bundled_resource("dialogue").string()},{"SRW64_DIALOGUE_OVERRIDES",(session.user_dir()/"dialogue").string()},
        // HarmonyOS Sans and the symbol font shipped in the bundle.
        {"SRW64_FONT_DIR",bundled_resource("fonts").string()},
        // Each stage's metadata and the status rules, for the stage info page (docs/design/stage-info.md).
        {"SRW64_STAGE_META",bundled_resource("stages").string()},
        // The game's own pictures for a language (the Korean title logo, native_sprite.cpp).
        {"SRW64_LANGUAGE_ART",bundled_resource("art").string()}})
        set_environment(key,value);
    // Asked for on the command line, unlike the variables cleared above: the debug interface.
    if(options.debug)set_environment("SRW64_DEBUG","1");
    // A custom campaign: its stages replace the scenes they borrow (mini_stage.hpp).
    if(!options.campaign.empty())set_environment("SRW64_CAMPAIGN",options.campaign.string());
    // The MOD manager's extra scenarios (campaign_library.hpp): the player's campaigns,
    // then the bundled ones, and where each keeps its saves (campaign_switch.hpp).
    std::string campaign_dirs=(session.user_dir()/"campaigns").string();
    if(const auto bundled=bundled_resource("campaigns");!bundled.empty())campaign_dirs+=campaign_dir_separator+bundled.string();
    set_environment("SRW64_CAMPAIGN_DIRS",campaign_dirs);
    set_environment("SRW64_CAMPAIGN_SAVES",(session.user_dir()/"campaigns").string());
    // MOD packages (mod_library.hpp): installed into the user folder's mods/.
    set_environment("SRW64_MODS_DIR",(session.user_dir()/"mods").string());
    if(!package_locale.empty())set_environment("SRW64_LOCALE",package_locale);
    if(hd_art) {
        set_environment("SRW64_ART_PACK",(hd/"art").string());
        // The golden beacon replaces the dashed ring only with both model packs loaded.
        for(const auto& [key,name]:{std::pair{"SRW64_NATIVE_MARKER","native-marker"},std::pair{"SRW64_NATIVE_MODELS","native-models"}})
            if(fs::is_regular_file(hd/name/"manifest.json"))set_environment(key,(hd/name).string());
    }
    std::vector<std::string> arguments={"srw64-gfx-host",options.rom.string(),session.output_dir().string(),"0","-"};
    if(session.initial_save())arguments.push_back(session.initial_save()->string());
    std::vector<char*> argv;
    for(auto& argument:arguments)argv.push_back(argument.data());
    argv.push_back(nullptr);
    json report={{"schema","srw64.standalone-session.v1"},{"status","running"},
        {"baseline",game.baseline},{"rom_sha256",game.rom_sha256},{"content_manifest_sha256",sha256_file(manifest_path)},
        {"locale",locale},{"rules",rules},{"output",session.output_dir().string()}};
    atomic_write(session.session_dir()/"launch.json",report.dump(2)+"\n");
    std::fprintf(stderr,"SRW64_PLAY_SESSION %s\n",session.session_dir().string().c_str());
    const int result=host(static_cast<int>(arguments.size()),argv.data());
    const bool committed=result==0 && session.commit_save(session.output_dir()/"runtime-data/saves"/game.save_file);
    session.release_run();
    report["status"]=result==0?"complete":"host-failed";report["exit_code"]=result;report["save_committed"]=committed;
    atomic_write(session.session_dir()/"launch.json",report.dump(2)+"\n");
    return result;
}
int run_prepared(const Options& options,const GameIdentity& game,const HostMain& host) {
    const auto root=options.user_dir;
    const auto data=root/"game";
    const auto about=read_json(data/"prepared.json",65536);
    if(about.value("schema","")!=prepared_schema || about.value("format",0u)!=prepared_format ||
       about.value("rom_sha256","")!=game.rom_sha256)
        throw std::runtime_error("The game data in "+data.string()+" is for another version of Marchwind64: "
                                 "prepare it again with tools/release/vita/prepare_data.py");
    // What the player's folder holds, from one listing each: nothing is looked up that may
    // be missing (Vita3K reports every such lookup as an error).
    const auto files=list_names(root);
    const auto language_file=root/"presentation.json";
    std::string locale=options.language;
    if(files.contains("presentation.json")) {
        json saved=json::object();
        try{saved=read_json(language_file,65536);}catch(const std::exception&){}
        if(locale.empty() && saved.value("schema","")=="srw64.presentation-settings.v1")locale=saved.value("locale","");
    }
    if(locale.empty())locale=about.value("locale","zh-Hans");
    const auto& locales=about.at("locales");
    if(std::find(locales.begin(),locales.end(),locale)==locales.end())throw std::runtime_error("Locale is not available in this content: "+locale);
    if(!files.contains("presentation.json"))
        atomic_write(language_file,json({{"schema","srw64.presentation-settings.v1"},{"locale",locale}}).dump(2)+"\n");
    const auto rules_file=root/"rules.json";
    Options settled=options;
    if(!options.rules && !files.contains("rules.json"))settled.rules="fixed";  // the defaults, as selected_rules gives them
    const auto rules=selected_rules(settled,game,rules_file);
    std::string rule_names;
    for(const auto& id:rules){if(!rule_names.empty())rule_names+=',';rule_names+=id;}
    if(settled.rules)atomic_write(rules_file,json({{"schema","srw64.rule-settings.v1"},
        {"rules_version",game.rules_version},{"fixes",rules}}).dump(2)+"\n");
    // The run's folder is the same each time; the last run's copy of the card goes, so the
    // game starts from saves/ (where the host publishes each card as the game saves it), or
    // from a blank card: the runtime then never looks for a save file that is not there.
    const auto run=root/"run";
    const auto saves=root/"saves";
    auto card=saves/"cartridge.sram";
    if(!present(card))card=data/"blank.sram";
    if(const auto stale=run/"runtime-data"/"saves";list_names(stale).contains(game.save_file)) {
        std::error_code error;
        fs::remove(stale/game.save_file,error);
    }
    // console.log is opened to append (a new session folder each run elsewhere).
    if(list_names(run).contains("console.log")) {
        std::error_code error;
        fs::remove(run/"console.log",error);
    }
    clear_runtime_environment();
    for(const auto& [key,value]:std::map<std::string,std::string>{
        {"SRW64_INTERACTIVE","1"},{"SRW64_ROM_VARIANT","jp"},
        {"SRW64_AUDIO_OUTPUT",options.mute?"0":"1"},{"SRW64_NATIVE_NAME_ENTRY","1"},
        {"SRW64_DIALOGUE_DATA",(data/"dialogue.json").string()},{"SRW64_DIALOGUE_TABLES",(data/"dialogue.bin").string()},
        {"SRW64_DIALOGUE_OVERRIDES",(root/"dialogue").string()},
        {"SRW64_LOCALE",locale},
        {"SRW64_PRESENTATION_SETTINGS",language_file.string()},
        {"SRW64_INPUT_SETTINGS",(root/"input.json").string()},
        // The update check's switch and its last result (update_check.hpp).
        {"SRW64_UPDATE_STATE",(root/"update.json").string()},
        {"SRW64_TEXT_UPDATES",(root/"text").string()},
        {"SRW64_RULE_SETTINGS",rules_file.string()},{"SRW64_RULE_FIXES",rule_names},
        {"SRW64_SAVE_LIBRARY",saves.string()},
        {"SRW64_HD_AVAILABLE","0"},{"SRW64_IMAGE_MODE","original"},
        {"SRW64_RESOLUTION_SCALE",std::to_string(about.value("resolution_scale",2u))},
        {"SRW64_FONT_DIR",bundled_resource("fonts").string()},
        {"SRW64_STAGE_META",bundled_resource("stages").string()},
        {"SRW64_LANGUAGE_ART",bundled_resource("art").string()},
        // The original's 60 Hz: the consoles' displays are 60 Hz, and the 120 Hz scheduler
        // (docs/design/120hz-scheduler.md) has not been tried on them. Speeds go to 2x.
        {"SRW64_VI_RATE","60"}})
        set_environment(key,value);
    if(options.debug)set_environment("SRW64_DEBUG","1");
    // MOD packages and their extra scenarios in the player's folder, as run_standalone has them.
    std::string campaign_dirs=(root/"campaigns").string();
    if(const auto bundled=bundled_resource("campaigns");!bundled.empty())campaign_dirs+=campaign_dir_separator+bundled.string();
    set_environment("SRW64_CAMPAIGN_DIRS",campaign_dirs);
    set_environment("SRW64_CAMPAIGN_SAVES",(root/"campaigns").string());
    set_environment("SRW64_MODS_DIR",(root/"mods").string());
    std::vector<std::string> arguments={"srw64-gfx-host",(data/"rom.z64").string(),run.string(),"0","-"};
    arguments.push_back(card.string());
    std::vector<char*> argv;
    for(auto& argument:arguments)argv.push_back(argument.data());
    argv.push_back(nullptr);
    boot_step("host start");
    return host(static_cast<int>(arguments.size()),argv.data());
}
}
