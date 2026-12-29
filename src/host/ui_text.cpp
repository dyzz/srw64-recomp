#include "ui_text.hpp"
#include "story_mod.hpp"
#include "native_name_entry.hpp"
#include "mod_names.hpp"
#include "mod_data.hpp"
#include "run_files.hpp"
#include "map_miss.hpp"
#include "menu_widen.hpp"
#include "battle_page.hpp"
#include "game_hooks.hpp"
#include "native_dialogue.hpp"
#include "native_sprite.hpp"
#include "sprite_text.hpp"
#include "presentation/image_mode.hpp"
#include "localization/catalog.hpp"
#include "double_move_w.hpp"
#include "stb/stb_image.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

uint64_t srw64_current_vi();
namespace srw64::ui_text {
namespace {
using json = nlohmann::json;
using sprite_text::Style;

// The resident text engine (docs/native/native-ui-text.md §1): physical addresses.
constexpr uint32_t kLabels = 0x15CB00, kLabelSize = 0x34, kLabelCount = 60;     // single-line labels
constexpr uint32_t kBodies = 0xFBAB0, kBodySize = 0x218, kBodyCount = 2;         // dialogue bodies
constexpr uint32_t kNumbers = 0x1613E0, kNumberSize = 8, kNumberCount = 20;      // number pool
constexpr uint32_t kPaletteHandles = 0x178B52;                                    // s16 x 8: resources 2 3 4 8 7 5 6 1160
constexpr uint32_t kHandles = 0x160340, kHandleSize = 20, kHandleCount = 200;
constexpr unsigned kLine = 14, kNarrow = 8, kWide = 14, kWideFirst = 0x13B, kCell = 8, kLabelGlyphs = 64;
// The ROM's glyphs carry a pixel of space on their left, the font's capitals hardly any: a
// translation starts that much in, off the frame its window draws (Will on the map panel).
constexpr int kInset = 1;
// The script VM's current handler and 3D44's; the choice's cursor bar ends this far right
// of its text window's x (measured: window x 19, bar 22-198).
constexpr uint32_t kScriptHandler = 0x8015F950 + 0x948 + 0x30, kChoiceHandler = 0x8009FA94;
constexpr int kChoiceBarEnd = 177;
constexpr uint16_t kLongDash = 0xD3;   // ー: the minus sign of printed numbers
constexpr uint16_t kWaveDash = 0xDA;   // ～: between a weapon's least and greatest range
// The 二回行動 crown (text 0x44B): the glyph map names it Ｗ, but it is the picture the map's
// unit window and the pilot pages draw beside the level. With the original images it stays
// the original's; with the HD images it is the user's W (crown_item), as the native
// intermission pilot page draws it.
constexpr uint16_t kCrown = 0x5B4;
// The minus as the font has it: as wide as its plus, where the hyphen is narrower and sits
// off its digits ("- 10" under "+20" in a weapon list's 命中 column).
constexpr const char* kMinus = "\u2212";

std::mutex mutex;
bool installed = false, disabled = false;
// Labels set small (mark_small): pool slot -> where and what they print.
struct Small { int x, y; std::string text, shown; int width = 0; bool label = false; };   // label: shown is a UI key
struct Extra { int x, y; std::string key; int width; std::vector<Segment> segments; };   // set_extra: a label of the host's own; segments: set_extra_line
std::map<unsigned, Small> small;
std::map<std::string, Extra> extras;
std::ofstream log;
std::set<std::string> logged;
json last[2] = {json::array(), json::array()};
struct Counts { uint64_t passes = 0, drawn = 0, mismatched = 0, labels = 0, translated = 0, glyphs = 0, numbers = 0, reader = 0; } counts;

uint32_t word(const uint8_t* ram, uint32_t a) { uint32_t v; std::memcpy(&v, ram + (a & 0x1FFFFFFF), 4); return v; }
uint16_t half(const uint8_t* ram, uint32_t a) { uint16_t v; std::memcpy(&v, ram + ((a & 0x1FFFFFFF) ^ 2), 2); return v; }
uint8_t byte(const uint8_t* ram, uint32_t a) { return ram[(a & 0x1FFFFFFF) ^ 3]; }
void put(uint8_t* ram, uint32_t a, uint32_t v) { std::memcpy(ram + (a & 0x1FFFFFFF), &v, 4); }

void note(const std::string& key, json fields) {
    if (!log.is_open() || logged.size() > 20000 || !logged.insert(key).second) return;
    fields["vi"] = srw64_current_vi();
    log << fields.dump() << '\n';
    log.flush();
}

// A palette handle's data address, as 8008A11C returns it.
uint32_t palette_data(const uint8_t* ram, unsigned palette) {
    const int16_t handle = int16_t(half(ram, kPaletteHandles + 2 * palette));
    if (handle < 0 || uint32_t(handle) >= kHandleCount) return 0;
    const uint32_t record = kHandles + uint32_t(handle) * kHandleSize;
    return word(ram, record + 0x10) & 0x1FFFFFFF;
}
void colour(const uint8_t* ram, unsigned palette, float out[3]) {
    out[0] = out[1] = out[2] = 1;
    const uint32_t data = palette_data(ram, palette);
    if (!data || data + 12 > 0x800000) return;
    const uint16_t c = half(ram, data + 8 + 2);   // colour 1: the glyphs' face
    out[0] = float((c >> 11) & 31) / 31.f; out[1] = float((c >> 6) & 31) / 31.f; out[2] = float((c >> 1) & 31) / 31.f;
}

// A pass's records as 8008DC40 / 8008EB5C emit them: a palette load (FD10) per record,
// then one G_TEXRECT (E4, E1, F1) per drawn glyph.
struct Record { uint32_t palette = 0; std::vector<uint32_t> rects; };
std::vector<Record> records(const uint8_t* ram, uint32_t begin, uint32_t end) {
    std::vector<Record> out;
    for (uint32_t p = begin; p + 8 <= end; p += 8) {
        const uint32_t w0 = word(ram, p);
        if ((w0 & 0xFFFF0000u) == 0xFD100000u) out.push_back({(word(ram, p + 4) & 0x1FFFFFFF) - 8, {}});
        else if ((w0 >> 24) == 0xE4 && !out.empty() && p + 24 <= end &&
                 (word(ram, p + 8) >> 24) == 0xE1 && (word(ram, p + 16) >> 24) == 0xF1) {
            out.back().rects.push_back(p);
            p += 16;
        }
    }
    return out;
}
// Top-left of a TEXRECT in quarter pixels, as the engine masks it.
std::pair<uint32_t, uint32_t> corner(const uint8_t* ram, uint32_t rect) {
    const uint32_t w1 = word(ram, rect + 4);
    return {(w1 >> 12) & 0xFFF, w1 & 0xFFF};
}
bool at(const uint8_t* ram, uint32_t rect, int x, int y) {
    const auto [cx, cy] = corner(ram, rect);
    return cx == ((uint32_t(x) << 2) & 0xFFF) && cy == ((uint32_t(y) << 2) & 0xFFF);
}

Style label_style(const std::string& locale, double max_width, bool single) {
    Style s;
    s.bold = false; s.center = false;
    // One size per language: over the room a label has it is squeezed first, and only
    // then a little smaller.
    s.size = localization::style(locale) == "en" ? 12 : 12.5; s.min_size = s.size - 1.5; s.pitch = kLine / s.size;
    s.max_width = max_width;
    s.condense_min = .7;
    s.origin = single ? Style::Origin::center : Style::Origin::left;
    for (int c = 0; c < 3; ++c) { s.fill_top[c] = s.fill_bottom[c] = 1; s.outline[c] = 0; }
    s.outline_px = .8; s.outline_alpha = .65; s.shadow_px = .7; s.shadow_alpha = .45;
    return s;
}
// A label still wider than its room at label_style's smallest runs into the next one: it alone
// is narrowed further, down to half. `natural` is its width at the full size (image_width);
// `cell` is the original's width where another text follows right after it, else 0: a table's
// column line, which the host does not know, lies between the two, so such a label keeps to
// the original's width (Russian «Дальность» beside «Попадание» in the weapon window). Only a
// language package's text takes this: our own languages' labels were written to fit.
Style tight_style(Style s, double natural, double cell) {
    const double smallest = natural * s.min_size / s.size;
    if (s.max_width <= 0) return s;
    if (cell > 0 && smallest * s.condense_min > cell) s.max_width = std::min(s.max_width, std::max(cell, smallest * .5));
    if (smallest * s.condense_min > s.max_width) s.condense_min = std::max(.5, s.max_width / smallest);
    return s;
}
// How wide a label's text comes out in N64 pixels, drawn once and remembered (the host's
// multi-colour lines lay their segments out by it).
// The image is wider than its glyphs by the outline and shadow on both sides, the same
// for every text: that margin, measured once as width(ab) - width(a) - width(b), comes off
// each segment so the next starts where the ink ends.
std::map<std::string, float> measured;
float image_width(const std::string& locale, const std::string& text) {
    const std::string key = locale + "|" + text;
    if (const auto found = measured.find(key); found != measured.end()) return found->second;
    return measured[key] = sprite_text::draw(label_style(locale, 0, false), locale, text).units[0];
}
float segment_width(const std::string& locale, const std::string& text) {
    const float margin = std::max(0.f, image_width(locale, "a") + image_width(locale, "b") - image_width(locale, "ab"));
    return std::max(0.f, image_width(locale, text) - margin);
}
// The number pool's two digit sets in 1159: white with a black outline (types 1, 2, 7, 8),
// white with a grey shadow (the others).
Style number_style(bool outlined) {
    Style s;
    s.bold = true; s.center = false; s.origin = Style::Origin::center;
    s.size = 9.5; s.min_size = 9.5; s.pitch = kCell / s.size;
    for (int c = 0; c < 3; ++c) { s.fill_top[c] = s.fill_bottom[c] = 1; s.outline[c] = outlined ? 0.f : .51f; }
    if (outlined) { s.outline_px = .9; s.outline_alpha = 1; }
    else { s.outline_px = .25; s.outline_alpha = 1; s.shadow_px = 1; s.shadow_alpha = 1; }
    return s;
}
sprites::PlacedText placed(const Style& style, const std::string& locale, const std::string& text, const char* kind,
                           float x, float y, const float tint[3]) {
    sprites::PlacedText item;
    item.job.key = std::string(kind) + "|" + locale + "|" + sprite_text::key(style) + "|" + text;
    item.job.render = [style, locale, text] { return sprite_text::draw(style, locale, text); };
    std::copy(tint, tint + 3, item.job.tint);
    item.x = x; item.y = y;
    return item;
}
// The user's 二回行動 W (double_move_w.hpp, a 224 x 192 PNG of a 14 x 12 cell) on the
// crown's cell, in the HD images mode (native_sprite draws premultiplied RGBA).
bool crown_picture() { return presentation::image_mode.current() == 1; }
sprites::PlacedText crown_item(float x, float y) {
    sprites::PlacedText item;
    item.job.key = "crown|double-move-w";
    item.job.anchor = sprites::TextJob::Anchor::origin;
    item.job.render = [] {
        sprites::TextImage out;
        int w = 0, h = 0, n = 0;
        uint8_t* pixels = stbi_load_from_memory(double_move_w::png, int(double_move_w::size), &w, &h, &n, 4);
        if (!pixels) return out;
        out.width = uint32_t(w); out.height = uint32_t(h);
        out.units[0] = 14; out.units[1] = 12;
        out.rgba.assign(pixels, pixels + size_t(w) * size_t(h) * 4);
        stbi_image_free(pixels);
        for (size_t i = 0; i + 3 < out.rgba.size(); i += 4) {
            const unsigned a = out.rgba[i + 3];
            for (int c = 0; c < 3; ++c) out.rgba[i + c] = uint8_t(out.rgba[i + c] * a / 255);
        }
        return out;
    };
    item.x = x; item.y = y + 1;   // the picture's 12 rows inside the glyph's 14
    return item;
}
// The blank an original line ends on: full-width punctuation fills only the left of its
// cell, so the ink of 。 and the like stops half a cell early; other glyphs leave a pixel.
int trailing_blank(const std::string& drawn) {
    for (const char* mark : {"。", "、", "！", "？", "」", "』", "）"}) {
        const size_t n = std::strlen(mark);
        if (drawn.size() >= n && drawn.compare(drawn.size() - n, n, mark) == 0) return int(kWide) / 2;
    }
    return 1;
}
// Text that continues a sentence: a particle or punctuation first (のデータを…, ：名前を入力).
bool continues(const std::string& drawn) {
    for (const char* lead : {"の", "に", "を", "が", "は", "で", "と", "へ", "も", "か", "：", ":", "、", "。", "！", "？"})
        if (drawn.rfind(lead, 0) == 0) return true;
    return false;
}
// A translation that opens with punctuation finishes the piece before it, whatever the
// original piece was (選択しま|す becomes 选择…防御|。): it must not stand where the kana stood.
bool finishes(const std::string& text) {
    for (const char* lead : {"。", "、", "，", "！", "？", "：", ".", ",", ";", ":", "!", "?"})
        if (text.rfind(lead, 0) == 0) return true;
    return false;
}
std::string catalog_form(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += "<BR>";
        else if (c == '\f') break;
        else out += c;
    }
    return out;
}
// Each <BR> line without the half- and full-width spaces it starts with.
std::string without_leading_blanks(const std::string& text) {
    std::string out;
    bool start = true;
    for (size_t i = 0; i < text.size();) {
        if (start && text[i] == ' ') { ++i; continue; }
        if (start && text.compare(i, 3, "\xE3\x80\x80") == 0) { i += 3; continue; }
        if (text.compare(i, 4, "<BR>") == 0) { out += "<BR>"; i += 4; start = true; continue; }
        out += text[i++];
        start = false;
    }
    return out;
}
// The weapon markers (格 射 P B MAP) in the symbol font, at U+E000 + their glyph id.
std::string icon(uint16_t code) {
    if (code != 0xF1 && code != 0xF2 && code != 0xF3 && code != 0xF4 && code != 0x23F) return {};
    const uint32_t c = 0xE000 + code;
    return {char(0xE0 | (c >> 12)), char(0x80 | ((c >> 6) & 0x3F)), char(0x80 | (c & 0x3F))};
}
// A label's text split into lines and at runs of two spaces or more.
std::vector<std::string> split(const std::string& text) {
    std::vector<std::string> out;
    std::string part;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '\n' || text[i] == '\f' || (text[i] == ' ' && i + 1 < text.size() && text[i + 1] == ' ')) {
            if (!part.empty()) out.push_back(part);
            part.clear();
            while (i < text.size() && (text[i] == ' ' || text[i] == '\n' || text[i] == '\f')) ++i;
            continue;
        }
        part += text[i++];
    }
    if (!part.empty()) out.push_back(part);
    return out;
}
std::string number_text(unsigned type, unsigned value) {
    char buffer[16];
    switch (type) {
        case 1: case 7: std::snprintf(buffer, sizeof buffer, "+%u", value); break;
        case 2: case 8: std::snprintf(buffer, sizeof buffer, "-%u", value); break;
        case 3: case 9: std::snprintf(buffer, sizeof buffer, "%5u", value); break;
        case 4: case 10: return "?????";
        case 5: case 11: std::snprintf(buffer, sizeof buffer, "%3u", value); break;
        default: return "???";
    }
    return buffer;
}

// The room a 作戦目的 line has: the window's inner width (measured: x 22-298 of 320).
constexpr double kObjectiveWidth = 270;

bool active() {
    if (disabled || !dialogue::reader_configured()) return false;
    // Japanese in original image mode is the original screen; any translation always draws.
    // The original battle confirmation, when chosen so, counts as original image mode.
    const bool hd = (!presentation::image_mode.enabled() || presentation::image_mode.current() == 1) &&
                    !battle_page::original_screen();
    return hd || localization::catalog().locale != "ja";
}

// Japanese in original image mode with a MOD naming the protagonists, the unit or any
// pilot, unit or weapon in Japanese (mod_names.hpp): the ROM font cannot draw those names,
// so only the labels showing them are drawn, in ours; everything else stays the original's.
bool names_only() {
    if (active() || disabled || !dialogue::reader_configured()) return false;
    if (mod_data::kinds_changed()) return true;   // a weapon's menu name with its markers changed
    const auto modded = names::default_names().mod_names();
    for (const auto& [key, text] : *modded) if (std::get<2>(key) == "ja") return true;
    return mod_names::any_record("ja");
}

void drawn(uint8_t* ram, uint32_t begin, uint32_t end, bool front) {
    const bool only_names = end > begin && end <= 0x800000 && names_only();
    if (end <= begin || end > 0x800000 || (!only_names && !active())) return;
    std::lock_guard lock(mutex);
    ++counts.passes;
    const auto list = records(ram, begin, end);
    // The records the engine drew, in its order: bodies (back pass), labels by slot, numbers.
    unsigned bodies = 0;
    if (!front)
        for (uint32_t n = 0; n < kBodyCount; ++n) {
            const uint8_t status = byte(ram, kBodies + n * kBodySize + 2);
            bodies += status >= 1 && status <= 3;
        }
    std::vector<uint32_t> labels;
    for (uint32_t n = 0; n < kLabelCount; ++n) {
        const int8_t kind = int8_t(byte(ram, kLabels + n * kLabelSize + 2));
        if (front ? (uint8_t(kind) == 2 || kind == 3) : (kind == 1 || kind == 3)) labels.push_back(n);
    }
    const bool with_numbers = list.size() == bodies + labels.size() + 1;
    if (!with_numbers && list.size() != bodies + labels.size()) {
        ++counts.mismatched;
        note("count:" + std::to_string(front) + ":" + std::to_string(list.size()) + ":" + std::to_string(bodies + labels.size()),
             {{"kind", "mismatch"}, {"front", front}, {"records", list.size()}, {"bodies", bodies}, {"labels", labels.size()}});
        return;
    }
    const std::string locale = localization::catalog().locale;
    std::vector<sprites::PlacedText> items;
    std::vector<uint32_t> replaced;
    json shown = json::array();
    float bounds[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    const auto cover = [&](uint32_t rect) {
        const auto [x0, y0] = corner(ram, rect);
        const uint32_t w0 = word(ram, rect);
        bounds[0] = std::min(bounds[0], x0 / 4.f); bounds[1] = std::min(bounds[1], y0 / 4.f);
        bounds[2] = std::max(bounds[2], ((w0 >> 12) & 0xFFF) / 4.f); bounds[3] = std::max(bounds[3], (w0 & 0xFFF) / 4.f);
    };
    // 1. Check every label against its record and read what it shows.
    struct Cell { int x, y, width; uint16_t code; bool icon; };
    struct Label {
        uint32_t slot = 0, address = 0;
        uint16_t id = 0;
        int x = 0, y = 0;
        unsigned palette = 0;
        const Record* record = nullptr;
        std::vector<Cell> cells;
        std::string text, drawn;
        bool translated = false, consumed = false;
        // Text the caller printed (record 0: numbers, sprintf), drawn cell by cell. Record 0
        // is also a name, 平原 (the terrain window's Plains): that one is translated, so it
        // is laid out as any other record.
        bool printed = false;
    };
    std::vector<Label> found;
    for (size_t i = 0; i < labels.size(); ++i) {
        Label l;
        l.record = &list[bodies + i];
        l.slot = labels[i]; l.address = kLabels + l.slot * kLabelSize;
        l.palette = byte(ram, l.address + 3) & 7;
        l.x = int32_t(word(ram, l.address + 4)); l.y = int32_t(word(ram, l.address + 8));
        if (l.record->palette != palette_data(ram, l.palette)) {
            ++counts.mismatched;
            note("palette:" + std::to_string(l.slot), {{"kind", "mismatch"}, {"what", "palette"}, {"slot", l.slot}});
            return;
        }
        if (l.record->rects.empty()) continue;
        // The original cells: narrow 8, wide 14, space 8, 0xFFFE a new line 14 lower. The
        // fetcher does not check the length: a long label runs on into the next slot.
        int cx = l.x, cy = l.y;
        for (unsigned k = 0; k < kLabelGlyphs; ++k) {
            const uint16_t code = half(ram, l.address + 0xC + 2 * k);
            if (code == 0xFFFF || code == 0xFFFD) break;
            if (code == 0xFFFE) { cx = l.x; cy += kLine; continue; }
            const int width = code == 0 || code < kWideFirst ? kNarrow : kWide;
            // A glyph neither the map nor the symbol font names (map icons) stays original.
            const std::string name = dialogue::glyph_string(code);
            if (code) l.cells.push_back({cx, cy, width, code, icon(code).empty() && (name.empty() || name.rfind("〔", 0) == 0 || code == kCrown)});
            cx += width;
        }
        if (l.cells.size() != l.record->rects.size() || !at(ram, l.record->rects.front(), l.cells.front().x, l.cells.front().y)) {
            ++counts.mismatched;
            note("cells:" + std::to_string(l.slot) + ":" + std::to_string(l.cells.size()),
                 {{"kind", "mismatch"}, {"what", "cells"}, {"slot", l.slot}, {"cells", l.cells.size()}, {"rects", l.record->rects.size()}});
            return;
        }
        if (dialogue::reader_owns(l.slot, l.x, l.y)) { ++counts.reader; continue; }
        l.id = half(ram, l.address);
        l.drawn = dialogue::glyph_text(ram, l.address + 0xC, kLabelGlyphs);
        l.text = dialogue::label_text(ram, l.address);
        l.translated = !l.text.empty() && l.text != l.drawn;
        l.printed = l.id == 0 && !l.translated;
        if (only_names && !(l.translated && dialogue::name_label(ram, l.address))) continue;
        found.push_back(std::move(l));
    }
    // Bodies the reader does not show (choice and objective windows): the current page,
    // lines 16 apart, drawn whole once it is all there.
    struct Body { const Record* record; uint32_t address; int x, y; unsigned palette; };
    std::vector<Body> bodies_found;
    for (uint32_t n = 0, k = 0; n < kBodyCount && !front && !only_names; ++n) {
        const uint32_t address = kBodies + n * kBodySize;
        const uint8_t status = byte(ram, address + 2);
        if (status < 1 || status > 3) continue;
        const Record& record = list[k++];
        const unsigned palette = byte(ram, address + 3) & 7;
        const int x = int32_t(word(ram, address + 4)), y = int32_t(word(ram, address + 8));
        if (record.palette != palette_data(ram, palette) || record.rects.empty() || dialogue::reader_owns(n, x, y)) continue;
        // The page the engine draws: skip to it past the 0xFFFD page ends, then to 0xFFFF / 0xFFFD.
        const unsigned page = byte(ram, address + 0x214) && byte(ram, address + 0x215) ? byte(ram, address + 0x215) : 0;
        unsigned k2 = 0, seen = 0;
        while (seen < page && k2 < 256) seen += half(ram, address + 0xC + 2 * k2++) == 0xFFFD;
        unsigned glyphs = 0;
        int cx = x, cy = y;
        bool first = true, placed_ok = true;
        for (; k2 < 256; ++k2) {
            const uint16_t code = half(ram, address + 0xC + 2 * k2);
            if (code == 0xFFFF || code == 0xFFFD) break;
            if (code == 0xFFFE) { cx = x; cy += 16; continue; }
            const int width = code == 0 || code < kWideFirst ? kNarrow : kWide;
            if (code) {
                if (first && !at(ram, record.rects.front(), cx, cy)) placed_ok = false;
                first = false; ++glyphs;
            }
            cx += width;
        }
        if (!placed_ok || glyphs != record.rects.size()) {
            note("body:" + std::to_string(n) + ":" + std::to_string(glyphs), {{"kind", "mismatch"}, {"what", "body"}, {"glyphs", glyphs}, {"rects", record.rects.size()}});
            continue;
        }
        bodies_found.push_back({&record, address, x, y, palette});
    }
    for (const auto& body : bodies_found) {
        const std::string text = dialogue::body_page(ram, body.address);
        if (text.empty()) continue;
        // The widest line, and the widest up to its last glyph: titles come padded with
        // blanks up to the column a following label keeps. Lead: the blank every inked line
        // starts with (a choice's options leave one for the cursor bar, 「 OZに入り…」).
        int widest = 0, inked = 0, line = 0, lead = 1 << 20;
        bool started = false;
        for (unsigned k2 = 0; k2 < 256; ++k2) {
            const uint16_t code = half(ram, body.address + 0xC + 2 * k2);
            if (code == 0xFFFF) break;
            if (code == 0xFFFE || code == 0xFFFD) { line = 0; started = false; continue; }
            if (code && !started) { lead = std::min(lead, line); started = true; }
            line += code == 0 || code < kWideFirst ? kNarrow : kWide;
            widest = std::max(widest, line);
            if (code) inked = std::max(inked, line);
        }
        if (lead > widest) lead = 0;
        Style style = label_style(locale, 0, false);
        // The translation keeps the original's indent: its lines start where the original's
        // ink does, without blanks of their own.
        std::string shown_text = catalog_form(text);
        if (lead) shown_text = without_leading_blanks(shown_text);
        float body_x = float(body.x + lead);
        style.pitch = 16 / style.size;
        style.width = (widest - lead) * 1.1 + 6;
        // A choice (3D44): each option on its own row of the cursor bar, 16 apart, and only
        // squeezed (never smaller, a long one narrowing the others) to end where the bar does.
        const bool choice = word(ram, kScriptHandler) == kChoiceHandler;
        if (choice) {
            style.width = 0;
            style.max_width = body.x + kChoiceBarEnd - body_x;
            style.min_size = style.size;
            style.condense_min = .55;
        }
        // A story MOD's own 作戦目的 line (story_mod.hpp, 0xC800 up): one line on the centre
        // the original gave its glyphs (8008CE14 centres the line in the window), squeezed
        // rather than wrapped; the glyphs are Japanese, the text may be longer.
        else if (half(ram, body.address) >= story_mod::text_first && shown_text.find("<BR>") == std::string::npos) {
            style.width = 0;
            style.origin = Style::Origin::center;
            style.max_width = kObjectiveWidth;
            style.condense_min = .55;
            body_x = float(body.x) + float(widest) / 2;
        }
        // A label the original prints after a one-line body on the same line (発進！スイームルグ
        // クリア, 二大勢力 クリア: the original puts クリア after the title wherever it ends) joins
        // it as one sentence on the labels' line pitch, so it shares their baseline. It runs up
        // to whatever follows on that line; in the original's own width it would wrap.
        if (shown_text.find("<BR>") == std::string::npos) {
            Label* next = nullptr;
            for (auto& l : found) {
                if (l.printed || l.consumed || l.cells.empty() || l.palette != body.palette) continue;
                const auto& c0 = l.cells.front();
                if (std::abs(c0.y - body.y) > 2 || c0.x < body.x + inked - 2) continue;
                if (!next || c0.x < next->cells.front().x) next = &l;
            }
            const int gap = next ? next->cells.front().x - (body.x + inked) : 0;
            if (next && (gap <= int(kNarrow) || (locale != "ja" && gap <= 6 * int(kNarrow)))) {
                const int end = next->cells.back().x + next->cells.back().width;
                // Room to the next text on the line, or the narrower of the two windows these
                // lines sit in (the intermission's stage bar ends at x 288, the save list at 300).
                int after = 284;
                for (const auto& l : found)
                    if (&l != next && !l.cells.empty() && std::abs(l.cells.front().y - body.y) <= 2 && l.cells.front().x >= end)
                        after = std::min(after, l.cells.front().x - 4);
                const int inset = locale == "ja" ? 0 : kInset;
                // The original prints the label right after the title wherever it ends; so
                // does the translation, a space after its own last word.
                style.pitch = kLine / style.size;
                style.width = 0;
                body_x = float(body.x + lead + inset);
                shown_text += (localization::style(locale) == "en" ? " " : "") + (next->text.empty() ? next->drawn : next->text);
                style.max_width = std::max(end - trailing_blank(next->drawn), after) - body.x - lead - inset;
                next->consumed = true;
            }
        }
        float tint[3];
        colour(ram, body.palette, tint);
        if (choice) {
            float row_y = float(body.y);
            for (size_t from = 0;; row_y += 16) {
                const size_t to = shown_text.find("<BR>", from);
                const std::string row = shown_text.substr(from, to == std::string::npos ? std::string::npos : to - from);
                if (!row.empty()) items.push_back(placed(style, locale, row, "body", body_x, row_y, tint));
                if (to == std::string::npos) break;
                from = to + 4;
            }
        } else
            items.push_back(placed(style, locale, shown_text, "body", body_x, float(body.y), tint));
        for (const uint32_t rect : body.record->rects) { replaced.push_back(rect); cover(rect); }
        shown.push_back({{"body", body.address}, {"x", body.x}, {"y", body.y}, {"text", text}});
        note("body:" + locale + ":" + text, {{"kind", "body"}, {"record", half(ram, body.address)}, {"text", text}});
    }
    // 2. A translated sentence with a gap for a number: the number the caller printed in
    // that gap moves into the sentence, which then reads in its own word order.
    struct Part { int x, y, width; };
    const auto parts_of = [](const Label& l) {
        std::vector<Part> parts;
        const Cell* previous = nullptr;
        for (const auto& c : l.cells) {
            if (c.icon) { previous = nullptr; continue; }
            if (previous && c.y == previous->y && c.x - (previous->x + previous->width) < 2 * int(kNarrow))
                parts.back().width = c.x + c.width - parts.back().x;
            else parts.push_back({c.x, c.y, c.width});
            previous = &c;
        }
        return parts;
    };
    std::vector<std::string> composed(found.size());
    for (size_t i = 0; i < found.size(); ++i) {
        Label& l = found[i];
        if (l.printed || !l.translated) continue;
        const auto parts = parts_of(l);
        std::vector<std::string> fills;
        for (size_t k = 0; k + 1 < parts.size(); ++k) {
            if (parts[k].y != parts[k + 1].y) continue;
            const int gap0 = parts[k].x + parts[k].width, gap1 = parts[k + 1].x;
            for (auto& n : found) {
                if (!n.printed || n.consumed || n.cells.empty() || n.cells.front().y != parts[k].y) continue;
                const int n0 = n.cells.front().x, n1 = n.cells.back().x + n.cells.back().width;
                if (n0 >= gap0 - int(kNarrow) && n1 <= gap1 + int(kNarrow)) {
                    std::string value = n.drawn;
                    value.erase(0, value.find_first_not_of(' '));
                    value.erase(value.find_last_not_of(' ') + 1);
                    fills.push_back(value);
                    n.consumed = true;
                    break;
                }
            }
        }
        if (fills.empty()) continue;
        // Put them in the translation's own gaps (runs of two spaces), in order.
        std::string out;
        size_t used = 0;
        for (size_t c = 0; c < l.text.size();) {
            if (l.text[c] == ' ' && c + 1 < l.text.size() && l.text[c + 1] == ' ') {
                while (c < l.text.size() && l.text[c] == ' ') ++c;
                if (used < fills.size()) out += localization::style(locale) == "en" ? " " + fills[used++] + " " : fills[used++];
                else out += ' ';
                continue;
            }
            out += l.text[c++];
        }
        if (used < fills.size()) { for (auto& n : found) if (n.consumed) n.consumed = false; continue; }  // no gap to hold them
        out.erase(0, out.find_first_not_of(' '));
        out.erase(out.find_last_not_of(' ') + 1);
        composed[i] = out;
    }
    // A label the original prints twice, the second time inside a longer one at the same
    // place (the GB link page's / under its page number 1/ 1): pixel-identical there, but set
    // in the font the two copies land a pixel or two apart, so the copy is covered, not drawn.
    for (auto& a : found) {
        if (a.consumed || a.translated || a.cells.empty()) continue;
        for (const auto& b : found) {
            if (&b == &a || b.translated || b.cells.size() <= a.cells.size()) continue;
            const bool inside = std::all_of(a.cells.begin(), a.cells.end(), [&](const Cell& c) {
                return std::any_of(b.cells.begin(), b.cells.end(),
                                   [&](const Cell& d) { return d.x == c.x && d.y == c.y && d.code == c.code; });
            });
            if (inside) { a.consumed = true; break; }
        }
    }
    // What starts where on each line: label parts, printed numbers, number pool entries.
    // A piece of text may run until the next of these on its line.
    struct Start { int x, y; int owner; };   // owner: label index, -1 for the number pool
    std::vector<Start> starts;
    for (size_t i = 0; i < found.size(); ++i)
        for (const auto& part : parts_of(found[i])) starts.push_back({part.x, part.y, int(i)});
    for (uint32_t n = 0; n < kNumberCount; ++n) {
        const uint32_t entry = kNumbers + n * kNumberSize;
        const unsigned type = byte(ram, entry);
        if (!type || (front ? type < 7 : type >= 7)) continue;
        const std::string text = number_text(type, half(ram, entry + 2));
        const size_t lead = std::min(text.find_first_not_of(' '), text.size());
        starts.push_back({half(ram, entry + 4) + int(kCell * lead), half(ram, entry + 6), -1});
    }
    // Labels starting in one column on nearby lines share a window, so the widest original
    // among them is the room the window has: no less (ムゲ兵 under ムゲ小型戦闘機), and,
    // since the frame is out of sight, no more (変形 among the unit commands).
    // 0 for a label alone in its column.
    const auto column = [&](int x, int y) {
        std::vector<std::pair<int, int>> lines;   // y, original width
        for (size_t i = 0; i < found.size(); ++i) {
            if (found[i].consumed || found[i].printed) continue;
            const auto parts = parts_of(found[i]);
            if (!parts.empty() && std::abs(parts.front().x - x) <= 1) lines.push_back({parts.front().y, parts.front().width});
        }
        std::sort(lines.begin(), lines.end());
        const auto at = std::find_if(lines.begin(), lines.end(), [y](const auto& line) { return line.first == y; });
        if (at == lines.end()) return 0;
        int widest = 0;
        for (auto k = at; k + 1 != lines.end() && (k + 1)->first - k->first <= 24; ++k) widest = std::max(widest, (k + 1)->second);
        for (auto k = at; k != lines.begin() && k->first - (k - 1)->first <= 24; --k) widest = std::max(widest, (k - 1)->second);
        return widest ? std::max(widest, at->second) : 0;
    };
    // A label the original continues on the same line where it ends (ROMカートリッジ|のデータを
    // ロードします): the translation reads as one sentence from the first piece's start, in
    // the run's own width. The follower is alone in its column, so table cells stay apart, and
    // starts with a particle or punctuation, or its translation does (選択しま|す → 。): a word
    // of its own (レベルアップ|レベル 12) stays apart.
    std::vector<int> run(found.size(), 0);   // label -> the original run's width it now holds
    for (size_t i = 0; i < found.size(); ++i) {
        Label& a = found[i];
        if (a.printed || a.consumed) continue;
        const auto pa = parts_of(a);
        if (pa.size() != 1) continue;
        for (bool joined = true; joined;) {
            joined = false;
            const int end = pa.front().x + (run[i] ? run[i] : pa.front().width);
            for (size_t j = 0; j < found.size(); ++j) {
                Label& b = found[j];
                if (j == i || b.printed || b.consumed || b.palette != a.palette || (!a.translated && !b.translated)) continue;
                if (!continues(b.drawn) && !(b.translated && finishes(b.text))) continue;
                const auto pb = parts_of(b);
                if (pb.size() != 1 || std::abs(pb.front().y - pa.front().y) > 2) continue;
                if (pb.front().x < end - 2 || pb.front().x > end + int(kNarrow) || column(pb.front().x, pb.front().y)) continue;
                const std::string first = composed[i].empty() ? a.text : composed[i];
                const std::string second = composed[j].empty() ? (b.text.empty() ? b.drawn : b.text) : composed[j];
                // No space before the punctuation a continuation may start with (": enter a name").
                const bool spaced = localization::style(locale) == "en" && !second.empty() && std::string(":;,.!?)").find(second[0]) == std::string::npos;
                composed[i] = first + (spaced ? " " : "") + second;
                run[i] = pb.front().x + pb.front().width - pa.front().x - trailing_blank(b.drawn) + 1;
                a.translated = true; b.consumed = true; joined = true;
                break;
            }
        }
    }
    const auto widened = menu_widen::windows();
    const auto boxes = menu_widen::boxes();
    // The frame a label starts in: its inner edges, 3 pixels in from the cells' rectangle
    // (the line art), the smallest box around the point when frames nest.
    constexpr int kFrameInset = 3;
    // A translation bounded by its frame stops this much short of the inner edge: there its
    // outline met the line art (Meikyou at the weapon page's Skill Req. cell, 2026-12-04).
    constexpr int kEdgeGap = 2;
    const bool package = localization::is_package(locale);
    const auto frame_of = [&](int x, int y) {
        std::optional<menu_widen::Window> inner;
        for (const auto& b : boxes) {
            if (x < b.x0 || x >= b.x1 - kFrameInset || y < b.y0 || y >= b.y1 || b.x1 - b.x0 < 24) continue;
            if (!inner || (b.x1 - b.x0) * (b.y1 - b.y0) < (inner->x1 - inner->x0) * (inner->y1 - inner->y0)) inner = b;
        }
        return inner;
    };
    const auto room = [&](size_t self, int x, int y, int width) {
        int next = 316;   // the screen's right edge, less a margin
        for (const auto& start : starts) {
            if (start.owner >= 0 && (size_t(start.owner) == self || found[size_t(start.owner)].consumed)) continue;
            if (std::abs(start.y - y) <= 6 && start.x > x + 2) next = std::min(next, start.x - 4);
        }
        // A translation stays inside the frame its original starts in (必要技能 聖戦3 → 圣战士L3
        // at the status panel's right edge).
        if (found[self].translated)
            if (const auto f = frame_of(x, y)) next = std::min(next, int(f->x1) - kFrameInset - kEdgeGap);
        // Text as drawn keeps the original's width (its narrow kana set it); a translation
        // takes its column's width less the pixel the ROM's glyphs leave on their right, or
        // alone may run on a little where nothing follows.
        const int widest = column(x, y);
        double spare = !found[self].translated ? width + 2.0
                     : run[self] ? run[self] - 1.0 : widest ? widest - 1.0 : width * 1.35 + 4;
        // In a menu drawn wider than the original's (menu_widen.hpp), up to its inner edge.
        if (found[self].translated)
            for (const auto& w : widened)
                if (x >= w.x0 && x < w.x1 && y >= w.y0 - 2 && y <= w.y1) spare = w.x1 - x;
        const double limit = std::min(double(next - x), spare) - (found[self].translated ? kInset : 0);
        return std::max(double(width) - (found[self].translated ? 0 : 2), limit);
    };
    // Text printed glyph by glyph (カラオケ lyrics are one label per glyph): the ROM's kana are
    // half-width cells, the font's full-width, so where a run of touching cells is too
    // narrow for the font it is set as one line: each glyph gets a share of the run's width
    // by its font width, all narrowed alike and at the same size.
    struct Fit { float x; Style style; };
    std::map<std::pair<size_t, size_t>, Fit> fitted;   // (label, cell)
    {
        struct Glyph { size_t label, cell; int x, y, width; double em; };
        std::vector<Glyph> glyphs;
        for (size_t i = 0; i < found.size(); ++i) {
            const Label& l = found[i];
            if (!l.printed || l.consumed) continue;
            for (size_t k = 0; k < l.cells.size(); ++k) {
                const auto& c = l.cells[k];
                if (c.icon) continue;
                const std::string name = dialogue::glyph_string(c.code);
                // ー is drawn as a minus or a hyphen: as narrow as the digits beside it, so "ー10"
                // keeps its cells instead of being squeezed one share each.
                const bool narrow = !icon(c.code).empty() || name.empty() || uint8_t(name[0]) < 0x80 || c.code == kLongDash;
                glyphs.push_back({i, k, c.x, c.y, c.width, narrow ? .6 : 1.0});
            }
        }
        std::sort(glyphs.begin(), glyphs.end(), [](const Glyph& a, const Glyph& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
        const Style base = label_style("ja", 0, true);
        for (size_t a = 0, b = 0; a < glyphs.size(); a = b) {
            // Cells a space (8) or more apart start a new run: the lyrics' own gaps stay.
            for (b = a + 1; b < glyphs.size() && glyphs[b].y == glyphs[a].y; ++b) {
                const int gap = glyphs[b].x - (glyphs[b - 1].x + glyphs[b - 1].width);
                if (gap < -1 || gap >= int(kNarrow)) break;
            }
            double ems = 0;
            for (size_t n = a; n < b; ++n) ems += glyphs[n].em;
            const double span = glyphs[b - 1].x + glyphs[b - 1].width - glyphs[a].x, f = span / (ems * base.size);
            if (b - a < 2 || f >= 1) continue;
            const double narrowed = std::floor(f * 50) / 50;   // a few widths, so glyphs share renders
            double left = glyphs[a].x;
            for (size_t n = a; n < b; ++n) {
                const double share = span * glyphs[n].em / ems;
                Style s = base;
                s.min_size = s.size;
                s.max_width = glyphs[n].em * s.size * narrowed;
                s.condense_min = narrowed - .005;
                fitted[{glyphs[n].label, glyphs[n].cell}] = {float(left + share / 2), s};
                left += share;
            }
        }
    }
    // A printed number padded between its sign and its digits ("+     0", "+    5") has the
    // digits right-aligned but the sign at the string's own start, so rows whose numbers are
    // padded to different widths (the map's 資金 / 経験値 reward box) show their signs a cell
    // apart. Give the sign the leftmost column its row group uses, so it lines up the way the
    // digits already do. Signs written tight against their digits ("+30", "+10%") keep theirs.
    std::map<size_t, float> sign_x;   // label -> where its leading sign goes
    {
        struct Sign { size_t label; int x, y, right; };
        std::vector<Sign> signs;
        for (size_t i = 0; i < found.size(); ++i) {
            const Label& l = found[i];
            if (!l.printed || l.consumed || l.cells.size() < 2) continue;
            const auto& lead = l.cells.front();
            const std::string mark = lead.code == kLongDash ? std::string("-") : dialogue::glyph_string(lead.code);
            if (lead.icon || (mark != "+" && mark != "-")) continue;
            // Padded: a gap between the sign's cell and the digits that follow it.
            const auto& next = l.cells[1];
            if (next.y != lead.y || next.x <= lead.x + lead.width) continue;
            const auto& last = l.cells.back();
            signs.push_back({i, lead.x, lead.y, last.x + last.width});
        }
        for (const auto& a : signs) {
            int column = a.x;
            for (const auto& b : signs)
                if (std::abs(b.y - a.y) > int(kLine) && b.right == a.right)
                    column = std::min(column, b.x);
            if (column != a.x) sign_x[a.label] = float(column) + kNarrow / 2.f;
        }
    }
    // Lines the original centres in their window (マップをみる over 出撃決定, half-width kana
    // over kanji): nearby one-part labels whose originals share a centre but not a start. Their
    // translations are centred there too, or two of a length start apart.
    std::vector<std::optional<float>> centre(found.size());
    for (size_t i = 0; i < found.size(); ++i) {
        if (found[i].printed || found[i].consumed || !composed[i].empty()) continue;
        const auto pa = parts_of(found[i]);
        if (pa.size() != 1) continue;
        const float ca = pa.front().x + pa.front().width / 2.f;
        for (size_t j = 0; j < found.size(); ++j) {
            if (j == i || found[j].printed || found[j].consumed || !composed[j].empty()) continue;
            const auto pb = parts_of(found[j]);
            if (pb.size() != 1 || pb.front().y == pa.front().y || std::abs(pb.front().y - pa.front().y) > 24) continue;
            if (std::abs(pb.front().x - pa.front().x) < 2 || std::abs(pb.front().x + pb.front().width / 2.f - ca) > 1) continue;
            const auto fa = frame_of(pa.front().x, pa.front().y), fb = frame_of(pb.front().x, pb.front().y);
            if (!fa || !fb || fa->x0 != fb->x0 || fa->x1 != fb->x1) continue;
            centre[i] = ca;
            break;
        }
    }
    // A translation whose original is centred alone on its line in its frame (the 機体データ
    // page's unit name under the picture, ガイヤー at 224-256 in 176-302) is centred there too
    // and may take the frame's inner width: a MOD's longer name (クロスボーンガンダムX1) kept
    // the original's 32 and ran out of the frame (2026-12-01).
    std::vector<std::optional<float>> centre_room(found.size());
    for (size_t i = 0; i < found.size(); ++i) {
        if (centre[i] || !found[i].translated || found[i].printed || found[i].consumed || !composed[i].empty()) continue;
        const auto pa = parts_of(found[i]);
        if (pa.size() != 1) continue;
        const auto f = frame_of(pa.front().x, pa.front().y);
        if (!f) continue;
        const float ca = pa.front().x + pa.front().width / 2.f, cf = (f->x0 + f->x1) / 2.f;
        if (std::abs(ca - cf) > 2) continue;
        // One of a left-aligned column is not centred, however near the middle its long
        // original ends up: the map menu's フェイズ終了 and タイトルに戻る start at x 128
        // with the rows under them (2026-12-02).
        bool column = false;
        for (size_t j = 0; j < found.size() && !column; ++j) {
            if (j == i || found[j].consumed) continue;
            const auto pb = parts_of(found[j]);
            if (pb.empty() || pb.front().y == pa.front().y || std::abs(pb.front().x - pa.front().x) >= 2) continue;
            const auto fb = frame_of(pb.front().x, pb.front().y);
            column = fb && fb->x0 == f->x0 && fb->x1 == f->x1;
        }
        if (column) continue;
        bool alone = true;
        for (const auto& start : starts) {
            if (start.owner >= 0 && (size_t(start.owner) == i || found[size_t(start.owner)].consumed)) continue;
            if (std::abs(start.y - pa.front().y) <= 6 && start.x >= f->x0 && start.x < f->x1) { alone = false; break; }
        }
        if (!alone) continue;
        centre[i] = cf;
        centre_room[i] = float(f->x1 - f->x0 - 2 * kFrameInset - 4);
    }
    // 3. Draw.
    for (size_t i = 0; i < found.size(); ++i) {
        Label& l = found[i];
        const Record& record = *l.record;
        float tint[3];
        colour(ram, l.palette, tint);
        const auto take = [&](size_t k) { replaced.push_back(record.rects[k]); cover(record.rects[k]); };
        std::string text = composed[i].empty() ? l.text : composed[i];
        if (l.consumed) {
            // Printed into a translated sentence.
            for (size_t k = 0; k < l.cells.size(); ++k) take(k);
        } else if (const auto mark = small.find(l.slot); l.printed && mark != small.end() && !l.cells.empty() &&
                   mark->second.x == l.x && mark->second.y == l.y && mark->second.text == l.drawn) {
            if (mark->second.label) {
                // A labelled figure (mark_label): "label number" in the page's label face.
                text = localization::catalog().ui(mark->second.shown) + " " + mark->second.text;
                const Style style = label_style(locale, mark->second.width, false);
                items.push_back(placed(style, locale, text, "label", float(l.x), float(l.y), tint));
                for (size_t k = 0; k < l.cells.size(); ++k) take(k);
            } else {
                // A learning level: small, yellow and raised beside the name it follows.
                Style style = number_style(true);
                style.size = style.min_size = 7; style.origin = Style::Origin::left;
                const float yellow[3] = {1.f, .84f, .37f};
                items.push_back(placed(style, locale, mark->second.shown, "level", float(l.cells.front().x), float(l.cells.front().y) - 1, yellow));
                for (size_t k = 0; k < l.cells.size(); ++k) take(k);
                text = mark->second.shown;
            }
        } else if (l.printed) {
            // Text the caller printed (numbers, sprintf): each glyph in its own cell keeps
            // the columns.
            // A range printed "%d～%2d" leaves a blank cell before a one-digit end ("1～ 3"),
            // which the font's small ～ turns into a hole: the start and its ～ move up to
            // the end, so the range reads as one and keeps to the right like the lone "1".
            std::vector<int> shift(l.cells.size(), 0);
            for (size_t k = 0; k + 1 < l.cells.size(); ++k) {
                const auto& c = l.cells[k];
                const auto& next = l.cells[k + 1];
                if (c.icon || c.code != kWaveDash || next.y != c.y) continue;
                const int gap = next.x - (c.x + c.width);
                if (gap < int(kCell)) continue;
                for (size_t m = k + 1; m-- > 0;) {
                    shift[m] = gap;
                    if (m == 0 || l.cells[m - 1].y != c.y || l.cells[m - 1].x + l.cells[m - 1].width != l.cells[m].x) break;
                }
            }
            for (size_t k = 0; k < l.cells.size(); ++k) {
                const auto& c = l.cells[k];
                if (c.icon) continue;
                std::string glyph = icon(c.code);
                // ー before a digit is a minus; in a run of them (Ammo --/--) a placeholder,
                // where the hyphen keeps them apart.
                const bool sign = k + 1 < l.cells.size() && l.cells[k + 1].y == c.y &&
                                  std::isdigit(uint8_t(dialogue::glyph_string(l.cells[k + 1].code)[0]));
                if (glyph.empty()) glyph = c.code != kLongDash ? dialogue::glyph_string(c.code) : sign ? kMinus : "-";
                // Cell by cell the regular face in every language: Condensed digits leave gaps.
                if (const auto fit = fitted.find({i, k}); fit != fitted.end())
                    items.push_back(placed(fit->second.style, "ja", glyph, "glyph", fit->second.x + shift[k], float(c.y), tint));
                else {
                    float x = c.x + shift[k] + c.width / 2.f;
                    if (k == 0) if (const auto moved = sign_x.find(i); moved != sign_x.end()) x = moved->second;
                    items.push_back(placed(label_style("ja", 0, true), "ja", glyph, "glyph", x, float(c.y), tint));
                }
                take(k);
            }
            counts.glyphs += l.cells.size();
        } else if (!text.empty()) {
            // A weapon's list name: marker glyphs, not the letters standing for them. The letters
            // are converted where the original draws marker glyphs (as many at the end as it
            // draws), or all of them when a number MOD changed the weapon's kind
            // (mod_data::kind_change): then the text, not the original's cells, says which.
            const bool rekind = l.id >= mod_names::text_weapon_menu && l.id < mod_names::text_weapon_menu + mod_names::weapon_count &&
                                mod_data::kind_change(l.id - mod_names::text_weapon_menu).has_value();
            if (rekind || !icon(l.cells.front().code).empty()) {
                for (const auto& [letter, code] : {std::pair{"格", 0xF4}, std::pair{"射", 0xF3}})
                    if (text.rfind(letter, 0) == 0) { text = icon(uint16_t(code)) + text.substr(std::strlen(letter)); break; }
            }
            size_t marks = 0;
            for (size_t k = l.cells.size(); k-- > 0 && !icon(l.cells[k].code).empty();) ++marks;
            std::string tail;
            for (size_t n = 0; n < (rekind ? 3 : marks); ++n) {
                bool matched = false;
                for (const auto& [letter, code] : {std::pair{"MAP", 0x23F}, std::pair{"B", 0xF2}, std::pair{"P", 0xF1}}) {
                    const size_t len = std::strlen(letter);
                    if (text.size() >= len && text.compare(text.size() - len, len, letter) == 0) {
                        text.resize(text.size() - len); tail = icon(uint16_t(code)) + tail; matched = true; break;
                    }
                }
                if (!matched) break;
            }
            text += tail;
            // Glyphs with no name stay as the original draws them.
            for (size_t at = text.find("〔"); at != std::string::npos; at = text.find("〔")) {
                const size_t close = text.find("〕", at);
                if (close == std::string::npos) break;
                text.erase(at, close + std::strlen("〕") - at);
            }
            const auto parts = parts_of(l);
            const auto pieces = split(text);
            const int inset = l.translated ? kInset : 0;
            if (parts.empty() || pieces.empty()) {
            } else if (composed[i].empty() && pieces.size() == parts.size() && parts.size() > 1) {
                // Runs of two spaces or more hold places for numbers other labels draw:
                // each part goes to where the original part starts.
                for (size_t k = 0; k < parts.size(); ++k) {
                    const Style style = label_style(locale, room(i, parts[k].x, parts[k].y, parts[k].width), false);
                    items.push_back(placed(style, locale, pieces[k], "label", float(parts[k].x + inset), float(parts[k].y), tint));
                }
            } else {
                int widest = 0;
                for (const auto& part : parts) widest = std::max(widest, part.x + part.width - parts.front().x);
                const bool one_line = parts.back().y == parts.front().y && text.find('\n') == std::string::npos;
                double width = one_line ? room(i, parts.front().x, parts.front().y, widest) : widest * 1.15 + 3;
                float lx = float(parts.front().x + inset);
                const float ly = float(l.cells.front().icon ? parts.front().y : l.y);
                // A value the original pins at its frame's right edge (its cells end within 16
                // pixels of the line: 明鏡 at the weapon page's Skill Req. cell, 13), alone in its column, and a tenth or more too wide for the
                // room left: it starts further left instead of being squeezed, up to the last
                // text on its left or the frame's inner edge (圣战士L3 moves towards 必要技能).
                // Everything else is condensed in place, as list columns and headers must keep
                // their alignment.
                if (centre_room[i] && one_line) width = *centre_room[i];
                else if (l.translated && one_line) {
                    const int x = parts.front().x, y = parts.front().y;
                    const auto f = frame_of(x, y);
                    const double natural = image_width(locale, catalog_form(text));
                    double shift = 0;
                    if (f && parts.back().x + parts.back().width >= f->x1 - kFrameInset - 16 && !column(x, y) && natural > width * 1.1 + 1) {
                        int left = int(f->x0) + kFrameInset + 2;
                        for (const auto& start : starts) {
                            if (start.owner < 0 || size_t(start.owner) == i || found[size_t(start.owner)].consumed || std::abs(start.y - y) > 6 || start.x >= x) continue;
                            for (const auto& part : parts_of(found[size_t(start.owner)]))
                                if (std::abs(part.y - y) <= 6 && part.x < x) {
                                    const int end = part.x + part.width;
                                    left = std::max(left, end + 4);
                                    // Right beside it: a column line is halfway between the two (tight_style).
                                    if (package && x - end <= 14) left = std::max(left, std::min(x, (end + x) / 2 + 3));
                                }
                        }
                        shift = std::max(0.0, std::min(double(x - left), natural - width));
                        lx -= float(shift); width += shift;
                    }
                    // Every translation squeezed or moved, for finding the ones that come out badly.
                    if (natural > width + 1 || shift > 0)
                        note("squeeze:" + locale + ":" + text, {{"kind", "squeeze"}, {"text", text}, {"natural", natural}, {"room", width}, {"shift", shift}, {"x", x}, {"y", y}});
                }
                double cell = 0;
                if (package && l.translated && one_line && lx == float(parts.front().x + inset) && parts.back().x + parts.back().width - parts.front().x >= 20) {
                    const int end = parts.back().x + parts.back().width;
                    for (const auto& start : starts)
                        if (start.owner >= 0 && size_t(start.owner) != i && !found[size_t(start.owner)].consumed && std::abs(start.y - parts.front().y) <= 6
                            && start.x >= end - 2 && start.x <= end + 14) cell = end - parts.front().x - inset;
                }
                if (centre[i] && one_line && l.translated) {
                    Style style = label_style(locale, width, true);
                    if (package) style = tight_style(style, image_width(locale, catalog_form(text)), 0);
                    items.push_back(placed(style, locale, catalog_form(text), "label", *centre[i], ly, tint));
                } else {
                    Style style = label_style(locale, width, false);
                    if (package && l.translated && one_line) style = tight_style(style, image_width(locale, catalog_form(text)), cell);
                    items.push_back(placed(style, locale, catalog_form(text), "label", lx, ly, tint));
                }
            }
            counts.translated += l.translated;
            for (size_t k = 0; k < l.cells.size(); ++k) if (!l.cells[k].icon) take(k);
        }
        // The crown cell, kept original above as an unnamed icon, takes the user's W with the HD images.
        if (!l.consumed && crown_picture())
            for (size_t k = 0; k < l.cells.size(); ++k)
                if (l.cells[k].icon && l.cells[k].code == kCrown) { items.push_back(crown_item(float(l.cells[k].x), float(l.cells[k].y))); take(k); }
        ++counts.labels;
        shown.push_back({{"slot", l.slot}, {"record", l.id}, {"x", l.x}, {"y", l.y}, {"palette", l.palette},
                         {"text", text}, {"translated", l.translated}, {"consumed", l.consumed}});
        note("label:" + locale + ":" + text, {{"kind", "label"}, {"record", l.id}, {"text", text},
             {"original", l.drawn}, {"translated", l.translated}, {"front", front}});
    }
    if (with_numbers && !only_names) {
        const Record& record = list.back();
        size_t next = 0;
        bool fits = true;
        std::vector<std::pair<std::string, std::array<int, 3>>> numbers;   // text, x, y, type
        for (uint32_t n = 0; n < kNumberCount; ++n) {
            const uint32_t entry = kNumbers + n * kNumberSize;
            const unsigned type = byte(ram, entry);
            if (!type || (front ? type < 7 : type >= 7)) continue;
            numbers.push_back({number_text(type, half(ram, entry + 2)), {half(ram, entry + 4), half(ram, entry + 6), int(type)}});
        }
        size_t total = 0;
        for (const auto& [text, where] : numbers) total += text.size();
        if (total != record.rects.size()) fits = false;
        for (const auto& [text, where] : numbers) {
            if (!fits) break;
            if (!text.empty() && !at(ram, record.rects[next], where[0], where[1])) { fits = false; break; }
            const bool outlined = where[2] == 1 || where[2] == 2 || where[2] == 7 || where[2] == 8;
            const float white[3] = {1, 1, 1};
            for (size_t k = 0; k < text.size(); ++k, ++next) {
                const uint32_t rect = record.rects[next];
                replaced.push_back(rect); cover(rect);
                if (text[k] == ' ') continue;
                items.push_back(placed(number_style(outlined), "ja", std::string(1, text[k]), "number",
                                       where[0] + kCell * float(k) + kCell / 2.f, float(where[1]), white));
            }
            ++counts.numbers;
            shown.push_back({{"number", text}, {"x", where[0]}, {"y", where[1]}, {"type", where[2]}});
        }
        if (!fits) {
            ++counts.mismatched;
            note("numbers:" + std::to_string(front), {{"kind", "mismatch"}, {"what", "numbers"}, {"rects", record.rects.size()}, {"chars", total}});
            // Labels still go native; the numbers keep their original glyphs.
            replaced.erase(std::remove_if(replaced.begin(), replaced.end(), [&](uint32_t r) {
                return std::find(record.rects.begin(), record.rects.end(), r) != record.rects.end(); }), replaced.end());
            items.erase(std::remove_if(items.begin(), items.end(), [](const sprites::PlacedText& t) {
                return t.job.key.rfind("number|", 0) == 0; }), items.end());
        }
    }
    // The host's own labels (set_extra), with the back pass's labels.
    if (!front && !only_names)
        for (const auto& [id, e] : extras) {
            const float white[3] = {1, 1, 1};
            if (e.segments.empty()) {
                const auto text = localization::catalog().ui(e.key);
                items.push_back(placed(label_style(locale, e.width, false), locale, text, "label", float(e.x), float(e.y), white));
                shown.push_back({{"extra", id}, {"x", e.x}, {"y", e.y}, {"text", text}});
                continue;
            }
            // Several colours on one line: each segment at its natural width after the one
            // before, the whole line squeezed in the same share when it is wider than the room.
            std::vector<float> widths;
            float total = 0;
            for (const auto& seg : e.segments) { widths.push_back(segment_width(locale, seg.text)); total += widths.back(); }
            const float share = e.width > 0 && total > float(e.width) ? float(e.width) / total : 1;
            float x = float(e.x);
            std::string joined;
            for (size_t k = 0; k < e.segments.size(); ++k) {
                const float w = widths[k] * share;
                items.push_back(placed(label_style(locale, share < 1 ? w : 0, false), locale, e.segments[k].text, "label", x, float(e.y), e.segments[k].tint));
                x += w; joined += e.segments[k].text;
            }
            shown.push_back({{"extra", id}, {"x", e.x}, {"y", e.y}, {"text", joined}});
        }
    last[front] = shown;
    if (items.empty() || replaced.empty()) return;
    std::sort(replaced.begin(), replaced.end());
    const uint32_t marker = replaced.front();
    if (!sprites::place_texts(ram, marker, bounds, items)) return;
    for (const uint32_t rect : replaced)
        if (rect != marker)
            for (uint32_t k = 0; k < 24; k += 4) put(ram, rect + k, 0);
    ++counts.drawn;
}
}

namespace {
// Map battle figures (80209900, tactical map overlay): per cell 0-5 the 1159 cell index at
// 80228530, a shown flag at 80228536 and x, y words at 80228548. Cell indices: 0 blank,
// 1 '+', 2 '-', 3-12 the outlined digits, 13-22 the shadowed ones.
constexpr uint32_t kDamageCells = 0x228530, kDamageShown = 0x228536, kDamagePlaces = 0x228548;
// The real damage behind a figure the game draws as 65535 (real_figure).
std::atomic<uint64_t> real_map{0}, real_banner{0};
bool beyond(const std::string& figure) {
    std::string digits;
    for (const char c : figure) if (std::isdigit(static_cast<unsigned char>(c))) digits += c;
    return digits == "65535";
}
// A missed attack's figure (map_miss.hpp): the word in the reading language, in the
// figure's own style, centred on the cells it was given and moving with them.
bool miss_drawn(uint8_t* ram, const std::vector<uint32_t>& rects) {
    float bounds[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    float sum_x = 0, sum_y = 0;
    size_t next = 0, cells = 0;
    for (uint32_t k = 0; k < 6; ++k) {
        if (!byte(ram, kDamageShown + k)) continue;
        if (next >= rects.size()) return false;
        const uint32_t rect = rects[next++];
        const auto [x0, y0] = corner(ram, rect);
        const uint32_t w0 = word(ram, rect);
        bounds[0] = std::min(bounds[0], x0 / 4.f); bounds[1] = std::min(bounds[1], y0 / 4.f);
        bounds[2] = std::max(bounds[2], ((w0 >> 12) & 0xFFF) / 4.f); bounds[3] = std::max(bounds[3], (w0 & 0xFFF) / 4.f);
        sum_x += int32_t(word(ram, kDamagePlaces + 8 * k)) + kCell / 2.f;
        sum_y += int32_t(word(ram, kDamagePlaces + 8 * k + 4));
        ++cells;
    }
    if (!cells || next != rects.size()) return false;
    const auto& catalog = localization::catalog();
    Style style = number_style(true);
    style.pitch = 1;
    if (localization::style(catalog.locale) != "en") { style.size = 11; style.min_size = 11; }
    const float white[3] = {1, 1, 1};
    // The word is wider than the cells: room around them for the drawing.
    bounds[0] -= 16; bounds[2] += 16; bounds[1] -= 4; bounds[3] += 4;
    std::vector<sprites::PlacedText> items{placed(style, catalog.locale, catalog.ui("map_miss"), "miss", sum_x / cells, sum_y / cells, white)};
    if (!sprites::place_texts(ram, rects.front(), bounds, items)) return false;
    for (const uint32_t rect : rects)
        if (rect != rects.front())
            for (uint32_t k = 0; k < 24; k += 4) put(ram, rect + k, 0);
    return true;
}
void damage_drawn(uint8_t* ram, uint32_t begin, uint32_t end) {
    if (end <= begin || end > 0x800000 || !active()) return;
    std::lock_guard lock(mutex);
    const auto list = records(ram, begin, end);
    if (list.size() != 1) return;
    const auto& rects = list.front().rects;
    if (map_miss::state().showing) {
        if (miss_drawn(ram, rects)) ++counts.numbers;
        return;
    }
    std::vector<sprites::PlacedText> items;
    float bounds[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    size_t next = 0;
    std::string figure;
    struct Cell { float x, y; bool outlined; };
    std::vector<Cell> cells;   // the drawn ones, sign first
    for (uint32_t k = 0; k < 6; ++k) {
        if (!byte(ram, kDamageShown + k)) continue;
        if (next >= rects.size()) return;
        const uint32_t rect = rects[next++];
        const unsigned cell = byte(ram, kDamageCells + k);
        const int x = int32_t(word(ram, kDamagePlaces + 8 * k)), y = int32_t(word(ram, kDamagePlaces + 8 * k + 4));
        if (!at(ram, rect, x, y)) { note("damage-place", {{"kind", "mismatch"}, {"what", "damage"}}); return; }
        const auto [x0, y0] = corner(ram, rect);
        const uint32_t w0 = word(ram, rect);
        bounds[0] = std::min(bounds[0], x0 / 4.f); bounds[1] = std::min(bounds[1], y0 / 4.f);
        bounds[2] = std::max(bounds[2], ((w0 >> 12) & 0xFFF) / 4.f); bounds[3] = std::max(bounds[3], (w0 & 0xFFF) / 4.f);
        const std::string glyph = cell == 1 ? "+" : cell == 2 ? "-" : cell >= 3 && cell <= 12 ? std::string(1, char('0' + cell - 3))
                                  : cell >= 13 && cell <= 22 ? std::string(1, char('0' + cell - 13)) : std::string();
        figure += glyph.empty() ? " " : glyph;
        if (glyph.empty()) continue;
        const float white[3] = {1, 1, 1};
        items.push_back(placed(number_style(cell <= 12), "ja", glyph, "number", x + kCell / 2.f, float(y), white));
        cells.push_back({x + kCell / 2.f, float(y), cell <= 12});
    }
    if (next != rects.size() || items.empty()) return;
    // Damage past 65535: the sign and every digit, right-aligned on the last cell.
    if (const uint64_t real = real_map.load(); real > 65535 && beyond(figure)) {
        const char sign = figure.find('-') != std::string::npos ? '-' : figure.find('+') != std::string::npos ? '+' : 0;
        const std::string text = (sign ? std::string(1, sign) : std::string()) + std::to_string(real);
        const Cell last = cells.back();
        const float white[3] = {1, 1, 1};
        items.clear();
        for (size_t k = 0; k < text.size(); ++k)
            items.push_back(placed(number_style(k == 0 && sign ? cells.front().outlined : last.outlined), "ja", std::string(1, text[k]), "number",
                                   last.x - kCell * float(text.size() - 1 - k), last.y, white));
        bounds[0] -= kCell * float(text.size() > cells.size() ? text.size() - cells.size() : 0);
        figure = text;
    }
    if (!sprites::place_texts(ram, rects.front(), bounds, items)) return;
    for (const uint32_t rect : rects)
        if (rect != rects.front())
            for (uint32_t k = 0; k < 24; k += 4) put(ram, rect + k, 0);
    ++counts.numbers;
    // Which tactical-map state and sub-state is showing the figure. Needed to
    // replay the same display after a battle whose animation the player aborted.
    note("damage:" + figure, {{"kind", "damage"}, {"figure", figure},
        {"map_state", byte(ram, 0x172EB0)}, {"map_sub", byte(ram, 0x172EB2)},
        {"step", int32_t(word(ram, 0x22722C))}, {"step_frame", int32_t(word(ram, 0x22731C))},
        {"cell", int16_t(half(ram, 0x227BC6))}, {"side", byte(ram, 0x227B60)}});
}

// The number beside a battle banner (8009504C, sprite mode 10: クリティカル 3000). After the
// banner it resets the mode (E3000C00, 0), then per drawn cell loads 8x16 texels of 1159 at
// T = 40, S = 144 + 8 * digit (LOADTILE S in 8-bit texels: half the pixel), sets the tile
// size and draws one TEXRECT; leading zeros take no cell. Redrawn cell by cell in the
// banners' green and black rim (sprite_text.cpp banner_style), narrowed into the cell.
Style banner_digit_style() {
    Style s;
    s.bold = true; s.center = false; s.origin = Style::Origin::center;
    s.size = 15; s.min_size = 15; s.pitch = 16 / s.size;
    s.max_width = kCell; s.condense_min = .7;
    const float top[3] = {.90f, 1.f, .90f}, bottom[3] = {.29f, .87f, .55f};
    for (int c = 0; c < 3; ++c) { s.fill_top[c] = top[c]; s.fill_bottom[c] = bottom[c]; s.outline[c] = .02f; }
    s.outline_px = 1.0; s.outline_alpha = 1; s.shadow_px = .7; s.shadow_alpha = .45;
    return s;
}
void banner_number_drawn(uint8_t* ram, uint32_t begin, uint32_t end) {
    if (end <= begin || end > 0x800000 || !active()) return;
    uint32_t from = 0;
    for (uint32_t p = begin; p + 8 <= end; p += 8)
        if (word(ram, p) == 0xE3000C00 && word(ram, p + 4) == 0) from = p + 8;
    if (!from) return;
    std::lock_guard lock(mutex);
    std::vector<uint32_t> rects;
    std::vector<sprites::PlacedText> items;
    float bounds[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    uint32_t load = 0;
    std::string figure;
    float first_x = 0, first_y = 0;
    for (uint32_t p = from; p + 24 <= end; p += 8) {
        const uint32_t w0 = word(ram, p);
        if (w0 >> 24 == 0xF4) { load = w0; continue; }
        if (w0 >> 24 != 0xE4 || word(ram, p - 8) >> 24 != 0xF2 || word(ram, p + 8) >> 24 != 0xE1 || word(ram, p + 16) >> 24 != 0xF1) continue;
        const unsigned s = ((load >> 12) & 0xFFF) / 2;
        if (!load || (load & 0xFFF) != 40 * 4 || s < 144 || (s - 144) % 8 || s > 144 + 9 * 8) {
            note("banner-number", {{"kind", "mismatch"}, {"what", "banner number"}});
            return;
        }
        const auto [x0, y0] = corner(ram, p);
        bounds[0] = std::min(bounds[0], x0 / 4.f); bounds[1] = std::min(bounds[1], y0 / 4.f);
        bounds[2] = std::max(bounds[2], ((w0 >> 12) & 0xFFF) / 4.f); bounds[3] = std::max(bounds[3], (w0 & 0xFFF) / 4.f);
        const std::string glyph(1, char('0' + (s - 144) / 8));
        if (figure.empty()) { first_x = x0 / 4.f + kCell / 2.f; first_y = y0 / 4.f; }
        figure += glyph;
        const float white[3] = {1, 1, 1};
        items.push_back(placed(banner_digit_style(), "ja", glyph, "banner-digit", x0 / 4.f + kCell / 2.f, y0 / 4.f, white));
        rects.push_back(p);
        p += 16;
    }
    // Damage past 65535: every digit, from the first cell on.
    if (const uint64_t real = real_banner.load(); real > 65535 && figure == "65535") {
        const std::string text = std::to_string(real);
        const float white[3] = {1, 1, 1};
        items.clear();
        for (size_t k = 0; k < text.size(); ++k)
            items.push_back(placed(banner_digit_style(), "ja", std::string(1, text[k]), "banner-digit", first_x + kCell * float(k), first_y, white));
        bounds[2] += kCell * float(text.size() - figure.size());
        figure = text;
    }
    if (items.empty() || !sprites::place_texts(ram, rects.front(), bounds, items)) return;
    for (const uint32_t rect : rects)
        if (rect != rects.front())
            for (uint32_t k = 0; k < 24; k += 4) put(ram, rect + k, 0);
    ++counts.numbers;
    note("banner-number:" + figure, {{"kind", "banner number"}, {"figure", figure}});
}
}

void mark_small(unsigned slot, int x, int y, const std::string& text, const std::string& shown) { std::lock_guard lock(mutex); small[slot] = {x, y, text, shown}; }
void mark_label(unsigned slot, int x, int y, const std::string& text, const std::string& key, int width) {
    std::lock_guard lock(mutex); small[slot] = {x, y, text, key, width, true};
}
void clear_small() { std::lock_guard lock(mutex); small.clear(); }
void set_extra(const std::string& id, int x, int y, const std::string& key, int width) { std::lock_guard lock(mutex); extras[id] = {x, y, key, width}; }
void set_extra_line(const std::string& id, int x, int y, int width, const std::vector<Segment>& segments) { std::lock_guard lock(mutex); extras[id] = {x, y, {}, width, segments}; }
void clear_extra(const std::string& id) { std::lock_guard lock(mutex); extras.erase(id); }
bool native_numbers() { return active(); }
void real_figure(bool banner, uint64_t real) { (banner ? real_banner : real_map).store(real); }
void configure(const std::filesystem::path& output) {
    if (installed) return;
    installed = true;
    if (const char* value = std::getenv("SRW64_NATIVE_UI_TEXT"); value && std::string(value) == "0") disabled = true;
    if (!output.empty()) srw64::open_run_log(log,output / "ui-text.jsonl");
    srw64_game_hooks.ui_text_drawn = drawn;
    srw64_game_hooks.damage_drawn = damage_drawn;
    srw64_game_hooks.banner_number_drawn = banner_number_drawn;
    // The digits every battle draws, made now: on the Switch a glyph took several frames,
    // in which its place in the HP stayed blank.
    const float white[3] = {1, 1, 1};
    for (char digit = '0'; digit <= '9'; ++digit) {
        const std::string glyph(1, digit);
        for (bool outlined : {false, true}) sprites::warm(placed(number_style(outlined), "ja", glyph, "number", 0, 0, white).job);
        sprites::warm(placed(banner_digit_style(), "ja", glyph, "banner-digit", 0, 0, white).job);
    }
}

json state() {
    std::lock_guard lock(mutex);
    const auto texts = sprites::text_counts();
    return {{"enabled", installed && !disabled}, {"passes", counts.passes}, {"drawn", counts.drawn},
            {"mismatched", counts.mismatched}, {"labels", counts.labels}, {"translated", counts.translated},
            {"glyphs", counts.glyphs}, {"numbers", counts.numbers}, {"reader_owned", counts.reader},
            {"items_placed", texts.placed}, {"items_waiting", texts.waiting}, {"back", last[0]}, {"front", last[1]}};
}
}
