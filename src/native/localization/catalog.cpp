#include "catalog.hpp"
#include <cstdio>
#include <stdexcept>
#include <atomic>
#include <mutex>
#include <algorithm>
#include <vector>

namespace srw64::localization {
TextKey TextKey::base(uint16_t table,uint16_t id) {
    if(table>99)throw std::runtime_error("Text table outside TextKey range");
    char text[32];std::snprintf(text,sizeof(text),"base:t%02u_%05u",table,id);
    return {text};
}
namespace {
const std::shared_ptr<const Catalog::Table>& empty_table() {
    static const auto empty=std::make_shared<const Catalog::Table>();
    return empty;
}
const std::string* lookup(const Catalog::Table& table,const std::string& key) {
    const auto found=table.find(key);
    return found==table.end()?nullptr:&found->second;
}
}
Catalog::Catalog():translated(empty_table()),source(empty_table()),labels(empty_table()),layered(empty_table()) {}
void Catalog::load(const nlohmann::json& data) {
    load(data,nlohmann::json::object(),std::make_shared<const Table>(data.at("source_entries").get<Table>()));
}
void Catalog::load(const nlohmann::json& data,const nlohmann::json& row,std::shared_ptr<const Table> source_records,
                   std::shared_ptr<const Table> translations) {
    // A key of the locale's row wins over the same key of the data.
    const auto field=[&](const char* key)->const nlohmann::json& {return row.contains(key)?row.at(key):data.at(key);};
    if(data.at("schema")!="srw64.native-dialogue-data.v2")throw std::runtime_error("Unsupported text catalog");
    const auto& config=field("config");
    locale=config.value("locale","zh-Hans");
    font=config.at("font").get<std::string>();
    revision=row.contains("catalog_sha256")?row.at("catalog_sha256").get<std::string>():data.value("catalog_sha256","legacy");
    if(translations) {
        translated=std::move(translations);
    } else {
        auto entries=std::make_shared<Table>();
        for(const auto& [key,value]:field("entries").items())entries->emplace(key,value.get<std::string>());
        translated=std::move(entries);
    }
    source=std::move(source_records);
    labels=std::make_shared<const Table>(field("ui").get<Table>());
    layered=empty_table();
}
const std::string* Catalog::resolve(const TextKey& key) const {
    for(const auto* table:{layered.get(),translated.get(),source.get()})
        if(const auto* text=lookup(*table,key.value))return text;
    return nullptr;
}
Catalog::Table Catalog::translations() const {
    Table result = *translated;
    for (const auto& [key, value] : *layered) result[key] = value;
    return result;
}
const std::string* Catalog::source_text(const TextKey& key) const {
    return lookup(*source,key.value);
}
std::shared_ptr<Catalog> Catalog::with_translations(Table entries,const std::string& layer) const {
    auto copy=std::make_shared<Catalog>(*this);
    if(entries.empty())return copy;
    // Over this catalog's own layer, if it has one; the tables below stay shared.
    for(const auto& [key,value]:*layered)entries.try_emplace(key,value);
    copy->layered=std::make_shared<const Table>(std::move(entries));
    copy->revision=revision+"+"+layer;
    return copy;
}
std::shared_ptr<Catalog> Catalog::with_labels(const Table& replaced,const std::string& layer) const {
    auto copy=std::make_shared<Catalog>(*this);
    auto next=std::make_shared<Table>(*labels);
    bool changed=false;
    for(const auto& [key,value]:replaced)
        if(const auto found=next->find(key);found!=next->end() && !value.empty()){found->second=value;changed=true;}
    if(!changed)return copy;
    copy->labels=std::move(next);
    copy->revision=revision+"+"+layer;
    return copy;
}
std::shared_ptr<Catalog> Catalog::as_locale(const std::string& next) const {
    auto copy=std::make_shared<Catalog>(*this);
    copy->locale=next;copy->revision=revision+"@"+next;
    return copy;
}
std::string Catalog::ui(const std::string& key) const {
    const auto* text=lookup(*labels,key);return text?*text:key;
}
namespace {
std::mutex registry;
std::map<std::string,Snapshot> catalogs;
std::vector<std::string> locale_order;
std::map<std::string,std::string> locale_names;
std::map<std::string,std::string> locale_regions;   // locale -> "TW", "HK" (config "region")
std::map<std::string,std::string> locale_family;    // a region's locale -> its language's first locale
std::map<std::string,std::string> chosen;           // language -> the region chosen last
Snapshot active=std::make_shared<const Catalog>();
// Under `registry`.
std::string family_of(const std::string& locale) {
    const auto found=locale_family.find(locale);return found==locale_family.end()?locale:found->second;
}
std::string chosen_of(const std::string& language) {
    // Checked when read: the settings may name it before the catalogs are registered.
    const auto found=chosen.find(language);
    return found!=chosen.end() && catalogs.contains(found->second) && family_of(found->second)==language?found->second:language;
}
thread_local Snapshot scoped;
}
Snapshot snapshot(){return scoped?scoped:std::atomic_load(&active);}
const Catalog& catalog() {
    // Registered values live for the entire run. Retain a thread-local pin for
    // the default/uninitialized test catalog as well.
    thread_local Snapshot pin;pin=snapshot();return *pin;
}
Snapshot find(const std::string& locale){std::lock_guard lock(registry);auto it=catalogs.find(locale);return it==catalogs.end()?nullptr:it->second;}
std::map<std::string,Snapshot> registered(){std::lock_guard lock(registry);return catalogs;}
void replace(std::map<std::string,Snapshot> value) {
    std::lock_guard lock(registry);
    if(value.size()!=catalogs.size())throw std::runtime_error("Replacement changes the locale registry");
    for(const auto& [locale,catalog]:value)
        if(!catalogs.contains(locale) || !catalog || catalog->locale!=locale)throw std::runtime_error("Replacement changes the locale registry");
    catalogs=std::move(value);
}
std::string next_locale(const std::string& current) {
    std::lock_guard lock(registry);
    if(std::find(locale_order.begin(),locale_order.end(),current)==locale_order.end())throw std::runtime_error("Current locale is unavailable");
    // The next language after the current one's, at its chosen region.
    const auto language=family_of(current);
    auto it=std::find(locale_order.begin(),locale_order.end(),language);
    do {if(++it==locale_order.end())it=locale_order.begin();} while(family_of(*it)!=*it);
    return chosen_of(*it);
}
std::string family(const std::string& locale){std::lock_guard lock(registry);return family_of(locale);}
std::string region(const std::string& locale) {
    std::lock_guard lock(registry);
    const auto found=locale_regions.find(locale);return found==locale_regions.end()?std::string():found->second;
}
std::vector<std::string> regions(const std::string& locale) {
    std::lock_guard lock(registry);
    const auto language=family_of(locale);
    std::vector<std::string> result;
    for(const auto& l:locale_order)if(family_of(l)==language && locale_regions.contains(l))result.push_back(l);
    if(result.size()<2)result.clear();
    return result;
}
std::string chosen_region(const std::string& locale){std::lock_guard lock(registry);return chosen_of(family_of(locale));}
std::map<std::string,std::string> chosen_regions() {
    std::lock_guard lock(registry);
    std::map<std::string,std::string> result;
    for(const auto& [language,locale]:chosen)if(chosen_of(language)==locale)result[language]=locale;
    return result;
}
void set_chosen_regions(const std::map<std::string,std::string>& value) {
    std::lock_guard lock(registry);
    for(const auto& [language,locale]:value)chosen[language]=locale;
}
std::vector<std::pair<std::string,std::string>> language_options() {
    std::vector<std::pair<std::string,std::string>> result;
    std::lock_guard lock(registry);
    for(const auto& locale:locale_order) {
        if(family_of(locale)!=locale)continue;
        const auto name=locale_names.find(locale);
        result.emplace_back(chosen_of(locale),name==locale_names.end()?locale:name->second);
    }
    return result;
}
std::string display_name(const std::string& locale) {
    std::lock_guard lock(registry);
    auto it=locale_names.find(locale);return it==locale_names.end()?locale:it->second;
}
std::vector<std::pair<std::string,std::string>> locale_options() {
    std::vector<std::pair<std::string,std::string>> result;
    std::lock_guard lock(registry);
    for(const auto& locale:locale_order) {
        const auto name=locale_names.find(locale);
        result.emplace_back(locale,name==locale_names.end()?locale:name->second);
    }
    return result;
}
std::string language_choices() {
    std::string result;
    for(const auto& [locale,name]:language_options()){if(!result.empty())result+=" / ";result+=name;}
    return result;
}
void add_locale(Snapshot value,const std::string& label,const std::string& fallback) {
    if(!value)throw std::runtime_error("Unknown locale");
    std::lock_guard lock(registry);
    if(catalogs.contains(value->locale))throw std::runtime_error("Locale already registered: "+value->locale);
    if(!catalogs.contains(fallback) || style(fallback)!=fallback)throw std::runtime_error("Fallback is not a built-in locale: "+fallback);
    const auto locale=value->locale;
    catalogs.emplace(locale,std::move(value));
    locale_order.push_back(locale);locale_names[locale]=label;
    auto& packages=package_locales();
    std::lock_guard packages_lock(packages.mutex);
    packages.fallback[locale]=fallback;
}
void activate(Snapshot value) {
    if(!value)throw std::runtime_error("Unknown locale");
    {
        std::lock_guard lock(registry);
        if(locale_regions.contains(value->locale))chosen[family_of(value->locale)]=value->locale;
    }
    std::atomic_store(&active,std::move(value));
}
void initialize(const nlohmann::json& data,const string_tables::Tables* tables) {
    std::map<std::string,Snapshot> next;
    const auto table=[&](const std::string& name)->std::shared_ptr<const Catalog::Table> {
        if(!tables)return nullptr;
        const auto found=tables->find(name);
        if(found==tables->end())throw std::runtime_error("String tables lack "+name);
        return found->second;
    };
    if(data.contains("locale_catalogs")) {
        // The original records once, for every locale (a row may have its own).
        const auto shared=tables?table("source"):std::make_shared<const Catalog::Table>(data.at("source_entries").get<Catalog::Table>());
        for(const auto& [locale,row]:data.at("locale_catalogs").items()) {
            auto value=std::make_shared<Catalog>();
            value->load(data,row,row.contains("source_entries")?std::make_shared<const Catalog::Table>(row.at("source_entries").get<Catalog::Table>()):shared,
                        table("entries/"+locale));
            if(value->locale!=locale)throw std::runtime_error("Locale registry identity mismatch");
            next.emplace(locale,std::move(value));
        }
    } else {
        auto value=std::make_shared<Catalog>();value->load(data);next.emplace(value->locale,std::move(value));
    }
    const auto selected=data.at("config").value("locale","zh-Hans");
    if(!next.contains(selected))throw std::runtime_error("Selected locale is unavailable");
    std::vector<std::string> order;
    std::map<std::string,std::string> names;
    if(data.contains("locale_options")) {
        for(const auto& option:data.at("locale_options")) {
            const auto locale=option.at("locale").get<std::string>();
            if(!next.contains(locale) || names.contains(locale))throw std::runtime_error("Invalid locale cycle");
            order.push_back(locale);names.emplace(locale,option.value("label",locale));
        }
        if(order.size()!=next.size())throw std::runtime_error("Incomplete locale cycle");
    } else {
        for(const auto& [locale,value]:next){order.push_back(locale);names.emplace(locale,locale);}
    }
    {
        std::lock_guard lock(registry);
        catalogs=std::move(next);locale_order=std::move(order);locale_names=std::move(names);
        // Regions: a locale with one that stands on another with one is that one's region.
        locale_regions.clear();locale_family.clear();
        if(data.contains("locale_catalogs"))
            for(const auto& [locale,row]:data.at("locale_catalogs").items())
                if(const auto& config=row.at("config");config.contains("region"))locale_regions[locale]=config.at("region").get<std::string>();
        if(data.contains("locale_catalogs"))
            for(const auto& [locale,row]:data.at("locale_catalogs").items())
                if(const auto& config=row.at("config");config.contains("region") && config.contains("fallback")) {
                    const auto fallback=config.at("fallback").get<std::string>();
                    if(!locale_regions.contains(fallback))throw std::runtime_error("A region's fallback has no region: "+locale);
                    locale_family[locale]=fallback;
                }
        auto& packages=package_locales();
        std::lock_guard packages_lock(packages.mutex);
        packages.fallback.clear();packages.built_in.clear();
        // Ours that stand on another (Korean on English): typeset as that one.
        if(data.contains("locale_catalogs"))
            for(const auto& [locale,row]:data.at("locale_catalogs").items())
                if(const auto& config=row.at("config");config.contains("fallback")) {
                    const auto fallback=config.at("fallback").get<std::string>();
                    if(fallback==locale || !catalogs.contains(fallback) || data.at("locale_catalogs").at(fallback).at("config").contains("fallback"))
                        throw std::runtime_error("Invalid locale fallback: "+locale);
                    packages.fallback[locale]=fallback;packages.built_in.insert(locale);
                }
    }
    activate(find(selected));
}
Scope::Scope(Snapshot value):previous(scoped){if(value)scoped=std::move(value);}
Scope::~Scope(){scoped=std::move(previous);}
}
