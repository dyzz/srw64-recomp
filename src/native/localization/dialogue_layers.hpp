#pragma once
// One locale's accepted dialogue entries, before inheritance. Shared by console preparation
// and runtime loading: fallback's effective text, then this locale's bundled text and layers.
#include "localization/dialogue_text.hpp"

namespace srw64::localization::dialogue_layers {
using Table = Catalog::Table;
using Text = dialogue_text::Result;
inline void overlay(Table& below, const Table& above) {
    for (const auto& [key, value] : above) below[key] = value;
}
inline void overlay(Text& below, const Text& above) {
    overlay(below.targets, above.targets);
    overlay(below.intro, above.intro);
    overlay(below.intro_source, above.intro_source);
    below.files += above.files;
    below.problems.insert(below.problems.end(), above.problems.begin(), above.problems.end());
}
inline Text compose(const Text& fallback, const Text& own) {
    Text result;
    // Diagnostics belong to the locale whose files were read, never count them twice.
    result.targets = fallback.targets;
    result.intro = fallback.intro;
    result.intro_source = fallback.intro_source;
    overlay(result, own);
    return result;
}
// Root order within a locale: its update, enabled language MODs, player's override.
// The same entry parser and composition are used on desktop and with prepared data.
inline Text load(const Text& fallback, const Text& own,
                 const std::vector<std::filesystem::path>& roots, const Catalog& catalog) {
    auto result = compose(fallback, own);
    overlay(result, dialogue_text::load(roots, catalog));
    return result;
}
// Additive SRW64ST1 tables; even an empty own table is significant. Old readers ignore
// these names. Values are kept, not just keys, so an inherited update can be laid below
// the original own value without guessing ownership from equality of translations.
inline void store(std::map<std::string, Table>& tables, const std::string& locale, const Text& own) {
    tables["dialogue-own/entries/" + locale] = own.targets;
    tables["dialogue-own/intro/" + locale] = own.intro;
    tables["dialogue-own/source/" + locale] = own.intro_source;
}
inline std::optional<Text> prepared(const string_tables::Tables& tables, const std::string& locale) {
    const auto entries = tables.find("dialogue-own/entries/" + locale);
    const auto intro = tables.find("dialogue-own/intro/" + locale);
    const auto source = tables.find("dialogue-own/source/" + locale);
    if (entries == tables.end() && intro == tables.end() && source == tables.end()) return std::nullopt;
    if (entries == tables.end() || intro == tables.end() || source == tables.end())
        throw std::runtime_error("Incomplete prepared dialogue ownership: " + locale);
    Text own;
    own.targets = *entries->second;
    own.intro = *intro->second;
    own.intro_source = *source->second;
    return own;
}
// Legacy merged data cannot distinguish an own translation equal to its fallback from
// inherited text. Preserve all old values, including equal ones: never lose a translation.
// Regenerating prepared data restores live fallback inheritance for these pinned entries.
inline Text legacy(const Catalog& catalog, const Table& intro) {
    Text own;
    for (const auto& [key, value] : catalog.translations()) {
        const auto underscore = key.find('_');
        if (key.starts_with("base:t") && underscore != std::string::npos &&
            std::stoul(key.substr(underscore + 1)) >= dialogue_text::first_dialogue_record)
            own.targets[key] = value;
    }
    own.intro = intro;
    return own;
}
}
