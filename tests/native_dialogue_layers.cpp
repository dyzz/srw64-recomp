// ROM-free corpus integration: production parser, composition and SRW64ST1 round trip.
#include "localization/dialogue_layers.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

using namespace srw64::localization;
namespace layers = srw64::localization::dialogue_layers;
namespace fs = std::filesystem;
using json = nlohmann::json;

static void same(const layers::Text& a, const layers::Text& b) {
    assert(a.targets == b.targets && a.intro == b.intro && a.intro_source == b.intro_source);
}
static void put(const fs::path& folder, const std::string& text) {
    fs::create_directories(folder);
    std::ofstream(folder / "test.txt") << text;
}
static std::string original(const dialogue_text::Entry& e) {
    std::string text;
    for (const auto& p : e.pages) {
        if (!text.empty()) text += "<STOP>";
        for (size_t n = 0; n < p.source.size(); ++n) {
            if (n) text += "<BR>";
            text += dialogue_text::catalog_line(p.source[n]);
        }
    }
    return text + "<END>";
}
static std::string marked(const dialogue_text::Entry& e, const std::string& mark) {
    std::string text = "@" + e.key.substr(e.key.find('_') + 1) + "\n";
    for (size_t n = 0; n < e.pages.size(); ++n) {
        if (n) text += "---\n";
        const auto& p = e.pages[n];
        for (const auto& line : p.source) text += "> " + std::string(p.source_options ? "* " : "") + line + "\n";
        for (size_t i = 0; i < p.target.size(); ++i)
            text += (p.target_options[i] ? "* " : "\\") + mark + p.target[i] + "\n";
    }
    return text;
}
int main(int argc, char** argv) {
    assert(argc == 3 || argc == 4);
    const fs::path root = argv[1], temp = argv[2];
    const auto corpus = root / "content/dialogue";
    // These Japanese references validate parsing/controls offline, not ROM identity.
    Catalog::Table source;
    std::map<std::string, dialogue_text::Entry> story, battle;
    std::vector<dialogue_text::Problem> problems;
    for (const auto& file : srw64::presentation::list_files(corpus / "en")) {
        if (file.extension() != ".txt") continue;
        const auto bytes = srw64::presentation::read_file(file);
        for (const auto& entry : dialogue_text::parse(std::string(bytes->begin(), bytes->end()), file.string(), problems)) {
            if (entry.key.starts_with("intro:")) continue;
            source[entry.key] = original(entry);
            (file.parent_path().filename() == "battle" ? battle : story)[entry.key] = entry;
        }
    }
    assert(problems.empty() && !story.empty() && !battle.empty());
    Catalog catalog;
    catalog.load(json{{"schema", "srw64.native-dialogue-data.v2"},
                      {"config", {{"locale", "en"}, {"font", "unused"}}},
                      {"source_entries", source}, {"entries", json::object()}, {"ui", json::object()}});
    const std::vector<std::string> locales = {"ja", "en", "ko", "zh-Hans", "zh-Hant", "zh-Hant-HK"};
    const std::map<std::string,std::string> fallbacks = {{"ko","en"},{"zh-Hant-HK","zh-Hant"},{"fr","en"}};
    std::map<std::string,layers::Text> own;
    std::map<std::string,Catalog::Table> raw;
    for (const auto& locale : locales) {
        own[locale] = dialogue_text::load({corpus / locale}, catalog);
        for (const auto& p : own[locale].problems) std::cerr << locale << '/' << p.path << ':' << p.line << ' ' << p.message << '\n';
        assert(own[locale].problems.empty());
        layers::store(raw, locale, own[locale]);
        std::cout << locale << ": " << own[locale].targets.size() << " own records, " << own[locale].intro.size() << " own pages\n";
    }
    // Whole-language page tables include ending/credits too. Count the opening separately.
    const auto opening = [&](const std::string& locale) {
        const auto bytes=srw64::presentation::read_file(corpus / locale / "intro.txt");
        layers::Text result;
        for(const auto& e:dialogue_text::parse(std::string(bytes->begin(),bytes->end()),"intro.txt",problems))
            if(const auto value=dialogue_text::compile(e,nullptr))result.intro[e.key]=*value;
        return result;
    };
    assert(opening("zh-Hant").intro.size()==30 && opening("zh-Hant-HK").intro.size()==18);
    std::map<std::string,const Catalog::Table*> written;
    for (const auto& [name, table] : raw) written[name] = &table;
    const auto binary = string_tables::write(written);
    std::cout << "optional ownership tables: " << binary.size() << " bytes\n";
    const auto saved = string_tables::read(binary);
    std::map<std::string,layers::Text> prepared;
    for (const auto& locale : locales) {
        prepared[locale] = *layers::prepared(saved, locale);
        same(own[locale], prepared[locale]);
    }
    assert(!layers::prepared({}, "en"));
    auto incomplete = saved;
    incomplete.erase("dialogue-own/intro/en");
    bool rejected = false;
    try { layers::prepared(incomplete,"en"); } catch(const std::runtime_error&) { rejected=true; }
    assert(rejected);
    // Update every parent intro page, including the real intro:5506 reproducer.
    for (const auto& parent : {"en", "zh-Hant"}) {
        std::string text;
        for (const auto& [key,value] : own[parent].intro) text += "@"+key+"\nUPDATED "+key+"\n";
        put(temp / "update" / parent, text);
    }
    // Real story and battle entries, retaining original controls and source references.
    const auto selected = [&](const auto& entries) -> dialogue_text::Entry {
        for (const auto& [key,e] : entries)
            if (own["ko"].targets.contains(key) && own["zh-Hant-HK"].targets.contains(key)) return e;
        throw std::runtime_error("No shared corpus fixture");
    };
    const auto s = selected(story), b = selected(battle);
    std::cout << "story fixture " << s.key << "; battle fixture " << b.key << '\n';
    for (const auto& parent : {"en", "zh-Hant"}) {
        std::ofstream(temp / "update" / parent / "test.txt", std::ios::app) << marked(s,"UPDATE ") << marked(b,"UPDATE ");
    }
    // Built-in MOD ordering, a new package language, and a player override without updates.
    for (const auto& locale : {"zh-Hant-HK", "ko", "fr"}) {
        put(temp / "mod1" / locale, "@intro:5506\nMOD1\n"+marked(s,"MOD1 ")+marked(b,"MOD1 "));
        put(temp / "mod2" / locale, "@intro:5506\nMOD2\n"+marked(s,"MOD2 ")+marked(b,"MOD2 "));
        put(temp / "player" / locale, "@intro:5506\nPLAYER\n"+marked(s,"PLAYER ")+marked(b,"PLAYER "));
    }
    // Parent MOD/player text flows only to unowned child entries.
    for (const auto& parent_locale : {"en", "zh-Hant"})
        for (const auto& layer : {"mod1", "mod2", "player"}) {
            std::string text;
            for(const auto& [key,value] : own[parent_locale].intro)
                text += "@"+key+"\nPARENT-"+layer+" "+key+"\n";
            text += marked(s,"PARENT ")+marked(b,"PARENT ");
            put(temp / layer / parent_locale,text);
        }
    auto run = [&](const auto& baseline, bool update, bool mods, bool player) {
        std::map<std::string,layers::Text> result;
        auto order = locales; order.push_back("fr");
        for (const auto& locale : order) {
            const auto fallback = fallbacks.find(locale);
            const auto inherited = fallback == fallbacks.end() ? layers::Text{} : result.at(fallback->second);
            const auto found = baseline.find(locale);
            std::vector<fs::path> roots;
            if (update) roots.push_back(temp / "update" / locale);
            if (mods) {roots.push_back(temp / "mod1" / locale);roots.push_back(temp / "mod2" / locale);}
            if (player) roots.push_back(temp / "player" / locale);
            result[locale] = layers::load(inherited, found == baseline.end() ? layers::Text{} : found->second, roots, catalog);
            assert(result[locale].problems.empty());
        }
        return result;
    };
    for (bool update : {false,true}) for(bool mods : {false,true}) for(bool player : {false,true}) {
        const auto desktop = run(own,update,mods,player), console = run(prepared,update,mods,player);
        for (const auto& [locale,text] : desktop) same(text,console.at(locale));
        for (const auto& [child,parent] : fallbacks) {
            const auto& actual = console.at(child);
            if(child!="fr")
                for(const auto& [key,value] : console.at(parent).intro)
                    if(key!="intro:5506")assert(actual.intro.at(key)==(own[child].intro.contains(key)?own[child].intro.at(key):value));
            if (player || mods) {
                const std::string mark = player ? "PLAYER" : "MOD2";
                assert(actual.intro.at("intro:5506") == mark+"<END>");
                assert(actual.targets.at(s.key).starts_with(mark+" ") && actual.targets.at(b.key).starts_with(mark+" "));
            } else if (child != "fr") {
                for (const auto& [key,value] : console.at(parent).intro)
                    assert(actual.intro.at(key) == (own[child].intro.contains(key) ? own[child].intro.at(key) : value));
                assert(actual.targets.at(s.key) == own[child].targets.at(s.key));
                assert(actual.targets.at(b.key) == own[child].targets.at(b.key));
            } else same(actual,console.at(parent));
        }
    }
    if(argc==4) {
        const fs::path fixture=argv[3];
        for(const auto& [child_locale,parent_locale]:fallbacks) {
            if(child_locale=="fr")continue;
            const auto parent_text=layers::load({},own[parent_locale],{fixture/"text/r900001/dialogue"/parent_locale},catalog);
            assert(parent_text.problems.empty() && parent_text.intro.at("intro:5506").starts_with("[QA-UPDATE] "));
            assert(parent_text.targets.at(s.key).starts_with("[QA-UPDATE] "));
            assert(parent_text.targets.at(b.key).starts_with("[QA-UPDATE] "));
            const auto child_text=layers::load(parent_text,prepared[child_locale],{},catalog);
            assert(child_text.intro.at("intro:5506")==own[child_locale].intro.at("intro:5506"));
            const auto modded=layers::load(parent_text,prepared[child_locale],
                {fixture/"mods/qa.dialogue-layers/dialogue"/child_locale},catalog);
            assert(modded.problems.empty() && modded.intro.at("intro:5506").starts_with("[QA-MOD] "));
            const auto player=layers::load(parent_text,prepared[child_locale],
                {fixture/"mods/qa.dialogue-layers/dialogue"/child_locale,fixture/"player/dialogue"/child_locale},catalog);
            assert(player.problems.empty() && player.intro.at("intro:5506").starts_with("[QA-PLAYER] "));
        }
        std::cout << "Switch fixture: hashes checked by wrapper; production parser/update/MOD/player: ok\n";
    }
    // Explicit equal text is still owned. Absence inherits, including newly added pages.
    layers::Text parent, child;
    parent.targets[s.key]="SAME"; parent.intro={{"intro:1","SAME"},{"intro:2","BEFORE"}};
    child.targets[s.key]="SAME"; child.intro["intro:1"]="SAME";
    std::map<std::string,Catalog::Table> equal;
    layers::store(equal,"child",child);
    written.clear(); for(const auto& [name,table]:equal)written[name]=&table;
    const auto equal_saved=string_tables::read(string_tables::write(written));
    parent.targets[s.key]="AFTER"; parent.intro={{"intro:1","AFTER"},{"intro:2","AFTER"},{"intro:3","NEW"}};
    const auto exact=layers::compose(parent,*layers::prepared(equal_saved,"child"));
    assert(exact.targets.at(s.key)=="SAME" && exact.intro.at("intro:1")=="SAME");
    assert(exact.intro.at("intro:2")=="AFTER" && exact.intro.at("intro:3")=="NEW");
    // Old binaries: preserve merged values rather than infer ownership from equality.
    const auto bundled=run(own,false,false,false);
    for (const auto& child_locale : {"zh-Hant-HK","ko"}) {
        const auto& merged=bundled.at(child_locale);
        const auto old_catalog=catalog.with_translations(merged.targets,"legacy");
        const auto legacy=layers::legacy(*old_catalog,merged.intro);
        const auto preserved=layers::compose(parent,legacy);
        for(const auto& [key,value]:merged.targets)assert(preserved.targets.at(key)==value);
        for(const auto& [key,value]:merged.intro)assert(preserved.intro.at(key)==value);
    }
    // Reload always starts from immutable bundled data. Re-enable/bypass/delete converge.
    const auto before=run(prepared,false,true,true);
    (void)run(prepared,true,true,true);
    const auto after=run(prepared,false,true,true);
    for(const auto& [locale,text]:before)same(text,after.at(locale));
    fs::remove_all(temp / "player"); fs::remove_all(temp / "mod1"); fs::remove_all(temp / "mod2");
    const auto clean=run(prepared,false,true,true);
    for(const auto& [locale,text]:bundled)same(text,clean.at(locale));
    // Broken later entry keeps the valid lower value; it doesn't become owned metadata.
    put(temp / "bad", "@"+s.key.substr(s.key.find('_')+1)+"\n{UnknownName}\n");
    const auto bad=layers::load({},own["ko"],{temp / "bad"},catalog);
    assert(!bad.problems.empty() && bad.targets.at(s.key)==own["ko"].targets.at(s.key));
    std::cout << "dialogue layers: all 8 update/MOD/player combinations match across platforms; ownership, legacy, reload: ok\n";
}
