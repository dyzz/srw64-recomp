#pragma once
#include <string>
#include <string_view>
#include "json/json.hpp"
#include "update_version.hpp"

// The HD pack of a /latest.json this program can use (docs/native/update-check.md), for the
// update check and the setup step (hd_prepare.cpp). `hd_packs` lists them newest first, each
// with the oldest release that draws it (`needs`; none: any). `hd` is what programs up to
// 0.5.5.1 read, and all there is in a description from before the list. A null: none to offer.
namespace srw64::update {
inline nlohmann::json hd_offer(const nlohmann::json& latest, std::string_view version) {
    if (!latest.is_object()) return nullptr;
    const auto text = [](const nlohmann::json& pack, const char* key) {
        const auto found = pack.find(key);
        return found != pack.end() && found->is_string() ? found->get<std::string>() : std::string();
    };
    if (const auto packs = latest.find("hd_packs"); packs != latest.end() && packs->is_array()) {
        for (const auto& pack : *packs)
            if (pack.is_object() && !text(pack, "version").empty() && !newer(text(pack, "needs"), version)) return pack;
        return nullptr;
    }
    const auto hd = latest.find("hd");
    return hd != latest.end() && hd->is_object() && !text(*hd, "version").empty() ? *hd : nlohmann::json();
}
}
