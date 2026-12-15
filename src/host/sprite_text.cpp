#include "sprite_text.hpp"
#include "table_window.hpp"
#include "native_dialogue.hpp"
#include "story_cards.hpp"
#include "campaign.hpp"
#include "localization/catalog.hpp"
#include "text/game_fonts.hpp"
#include "text/portable_text.hpp"
#include "text/unicode.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string_view>
#include <limits>
#include <map>
#include <tuple>
#include <mutex>

namespace srw64::sprite_text {
namespace {
using sprites::TextImage;
using sprites::TextJob;

// Resources (docs/native/native-title-and-story-images.md).
constexpr uint16_t kTitleAtlas = 623, kPressStart = 651, kMenuLast = 655;
constexpr uint16_t kIntroPalette = 5536, kIntroFirst = 5506, kIntroLast = 5535;
constexpr uint16_t kEndingPalette = 5564, kEndingFirst = 5570, kEndingLast = 5576, kEndingClose = 5576;
constexpr uint16_t kStaffFirst = 5544, kStaffLast = 5563;           // staff roll, between the epilogue and 終
constexpr uint16_t kCopyrightAtlas = 620, kCopyrightPalette = 621;  // boot copyright page (scene 622)
constexpr uint32_t kTitleSlot = 0x9C;          // 801C72C8: the card's title; 0x9D draws 第 N 話
constexpr uint32_t kStageScene = 0x0010F5F0;   // current stage scene, physical
constexpr const char* kMenuLabels[] = {"title_press_start", "title_start", "title_load", "title_continue", "title_option"};
// Battle HUD scenes in atlas 1159 / palette 1160 (docs/native/native-ui-text.md §4): the
// ability banners 1142-1153 and 1157, ダミー 1158 (a decoy took the hit), the response
// badges 反 防 回 1154-1156. Banner text records, 0 where the table has none and a UI
// label stands in.
constexpr uint16_t kHudAtlas = 1159, kHudPalette = 1160, kBannerFirst = 1142, kBadgeFirst = 1154, kHyperJammer = 1157,
                   kDummy = 1158;
constexpr uint16_t kBannerRecords[] = {1020, 1019, 1026, 1022, 1021, 1024, 1025, 1023, 0, 0, 1100, 1101};
constexpr const char* kBannerLabels[] = {"", "", "", "", "", "", "", "", "hud_shield_defense", "hud_critical", "", ""};
constexpr const char* kBadgeLabels[] = {"hud_counter", "hud_defend", "hud_evade"};
// Title demo names (docs/native/native-title-and-story-images.md): the works flying past
// the title (801C5500: scene 628 + n, atlas 623, palette 624) and the unit named before
// each demo battle (801C9EA8: scene 658 + n, atlas 656, palette 657).
constexpr uint16_t kWorkPalette = 624, kWorkFirst = 628, kWorkLast = 650;
constexpr uint16_t kUnitAtlas = 656, kUnitPalette = 657, kUnitFirst = 658, kUnitLast = 680;
constexpr uint16_t kWorkTitles = 60, kWorkTitlesSplit = 85, kUnitNames = 527;   // text records: + work, + work, + unit
// Per work scene: its work (records 60/85 + work); the record over it when the split title
// has no caption (機動戦士ガンダム over 逆襲のシャア and 第08MS小隊); what the image shows under it.
// Giant Robo's subtitle line is a UI label (地球が静止する日 has no text record).
struct DemoWork { uint8_t work; uint16_t caption; const char* below; const char* subtitle = ""; };
constexpr DemoWork kDemoWorks[] = {
    {0, 0, ""}, {3, 0, ""}, {4, 0, ""}, {5, kWorkTitles, ""}, {6, 0, ""}, {2, 0, "STARDUST MEMORY"},
    {8, 0, ""}, {9, 0, ""}, {1, kWorkTitles, ""}, {13, 0, ""}, {14, 0, ""}, {10, 0, ""}, {11, 0, ""},
    {12, 0, ""}, {16, 0, ""}, {17, 0, ""}, {18, 0, ""}, {19, 0, ""}, {23, 0, ""}, {20, 0, ""},
    {21, 0, ""}, {22, 0, ""}, {24, 0, "THE ANIMATION", "title_demo_giant_robo_subtitle"}};
// Per unit scene: the unit (the demo table 801CB124 names マジンガーZ(JS), 263; the image
// says マジンガーZ, 262) and the model number over the name, as the image shows it.
struct DemoUnit { uint16_t unit; const char* model; };
constexpr DemoUnit kDemoUnits[] = {
    {262, ""}, {48, "MSZ-006"}, {171, ""}, {47, "MSZ-010"}, {150, ""}, {50, "RX-93"}, {174, ""}, {42, ""},
    {158, ""}, {44, "RX-78GP03"}, {196, ""}, {1, "GF13-017NJII"}, {206, ""}, {119, "XXXG-00W0"}, {216, ""},
    {248, ""}, {184, ""}, {273, "SPT-LZ-00X"}, {224, ""}, {177, ""}, {207, ""}, {74, "RX-79(G)"}, {187, ""}};
static_assert(std::size(kDemoWorks) == kWorkLast - kWorkFirst + 1 && std::size(kDemoUnits) == kUnitLast - kUnitFirst + 1);

std::u16string utf16(const std::string& text) {
    std::u16string out;
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        char32_t code;
        int extra;
        if (c < 0x80) { code = c; extra = 0; }
        else if ((c >> 5) == 6) { code = c & 0x1F; extra = 1; }
        else if ((c >> 4) == 14) { code = c & 0x0F; extra = 2; }
        else { code = c & 0x07; extra = 3; }
        if (i + extra >= text.size() + (extra ? 0 : 1)) break;
        for (int k = 1; k <= extra; ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        i += extra + 1;
        if (code >= 0x10000) { code -= 0x10000; out += char16_t(0xD800 + (code >> 10)); out += char16_t(0xDC00 + (code & 0x3FF)); }
        else out += char16_t(code);
    }
    return out;
}

// Catalog form -> paragraphs; <STOP> leaves one blank line.
std::vector<std::u16string> paragraphs(std::string text) {
    if (const auto end = text.find("<END>"); end != std::string::npos) text.erase(end);
    std::vector<std::u16string> out;
    std::string line;
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 4, "<BR>") == 0) { out.push_back(utf16(line)); line.clear(); i += 4; }
        else if (text.compare(i, 6, "<STOP>") == 0) { out.push_back(utf16(line)); out.emplace_back(); line.clear(); i += 6; }
        else line += text[i++];
    }
    out.push_back(utf16(line));
    return out;
}

// Fonts for the worker thread only, apart from the dialogue's own FontSets.
std::shared_ptr<const text::FontSet> fonts(const std::string& locale, bool bold, bool title, bool banner = false) {
    static std::mutex mutex;
    static std::map<std::tuple<std::string, bool, bool, bool>, std::shared_ptr<const text::FontSet>> cache;
    std::lock_guard lock(mutex);
    auto& set = cache[{locale, bold, title, banner}];
    if (set) return set;
    // Bold is the variable fonts' Bold instance; the symbol font stays in the chain.
    const int weight = bold ? 700 : 0;
    return set = std::make_shared<const text::FontSet>(title ? text::title_font_sources(locale, weight)
                                                       : banner ? text::banner_font_sources(locale, weight)
                                                                : text::game_font_sources(locale, weight));
}

// The Japanese cards' own lettering alone (title_font_sources puts it first), for the
// cards laid out as the originals: its em is their 24-row glyph cell. Null without it.
std::shared_ptr<const text::FontSet> lettering() {
    static const auto set = []() -> std::shared_ptr<const text::FontSet> {
        const auto sources = text::title_font_sources("ja");
        if (sources.empty() || sources.front().path.filename() != "SRW64ChapterTitle.ttf") return nullptr;
        return std::make_shared<const text::FontSet>(std::vector<text::FontSource>{sources.front()});
    }();
    return set;
}

// Squared Euclidean distance transform of one row or column (Felzenszwalb & Huttenlocher).
void edt(const double* f, double* d, int n, std::vector<int>& v, std::vector<double>& z) {
    constexpr double inf = std::numeric_limits<double>::infinity();
    v.resize(size_t(n)); z.resize(size_t(n) + 1);
    const auto meet = [&](int q, int r) { return ((f[q] + double(q) * q) - (f[r] + double(r) * r)) / (2.0 * (q - r)); };
    int k = 0;
    v[0] = 0; z[0] = -inf; z[1] = inf;
    for (int q = 1; q < n; ++q) {
        double s = meet(q, v[k]);
        while (s <= z[k]) { --k; s = meet(q, v[k]); }
        ++k; v[k] = q; z[k] = s; z[k + 1] = inf;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q) ++k;
        d[q] = double(q - v[k]) * (q - v[k]) + f[v[k]];
    }
}

// Distance in texels from every texel to the nearest texel at least half covered.
std::vector<float> distance(const std::vector<float>& cover, int w, int h) {
    constexpr double far = 1e20;
    std::vector<double> grid(size_t(w) * h), line(size_t(std::max(w, h))), out(size_t(std::max(w, h)));
    std::vector<int> v;
    std::vector<double> z;
    for (size_t i = 0; i < grid.size(); ++i) grid[i] = cover[i] >= .5f ? 0.0 : far;
    for (int y = 0; y < h; ++y) {
        edt(&grid[size_t(y) * w], out.data(), w, v, z);
        std::copy(out.begin(), out.begin() + w, grid.begin() + size_t(y) * w);
    }
    std::vector<float> result(grid.size());
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) line[size_t(y)] = grid[size_t(y) * w + x];
        edt(line.data(), out.data(), h, v, z);
        for (int y = 0; y < h; ++y) result[size_t(y) * w + x] = float(std::sqrt(out[size_t(y)]));
    }
    return result;
}

struct Line { text::TextLayout layout; size_t index = 0; double width = 0; bool blank = false; };

Style menu_style(bool press) {
    Style s;
    s.size = press ? 11.5 : 14; s.max_width = press ? 150 : 110; s.min_size = 8;
    s.fill_top[0] = s.fill_top[1] = s.fill_top[2] = 1;
    s.fill_bottom[0] = .72f; s.fill_bottom[1] = .76f; s.fill_bottom[2] = .84f;
    s.outline[0] = .04f; s.outline[1] = .05f; s.outline[2] = .09f;
    s.outline_px = 1.0; s.shadow_px = .8; s.shadow_alpha = .45;
    return s;
}
Style banner_style(bool badge, const std::string& locale) {
    Style s;
    s.bold = true; s.banner = true;
    s.size = badge ? (localization::style(locale) == "en" ? 7.5 : 12) : 11; s.min_size = 6; s.pitch = badge ? 1.1 : 1.3;
    s.max_width = badge ? 26 : 200;
    const float green_top[3] = {.90f, 1.f, .90f}, green_bottom[3] = {.29f, .87f, .55f};
    const float yellow_top[3] = {1.f, 1.f, .09f}, yellow_bottom[3] = {.64f, .64f, .03f};
    for (int c = 0; c < 3; ++c) {
        s.fill_top[c] = badge ? yellow_top[c] : green_top[c];
        s.fill_bottom[c] = badge ? yellow_bottom[c] : green_bottom[c];
        s.outline[c] = .02f;
    }
    // Only the badges have a plate in atlas 1159; a banner is its letters in a black rim
    // over the battle, which shows around them.
    if (!badge) { s.outline_px = 1.0; s.outline_alpha = 1; s.shadow_px = .7; s.shadow_alpha = .45; return s; }
    s.outline_px = .6; s.outline_alpha = .8;
    s.plate[0] = .12f; s.plate[1] = .14f; s.plate[2] = .42f; s.plate[3] = .95f;
    s.plate_pad = 1.5;
    s.min_plate[0] = 16; s.min_plate[1] = 16;
    s.border[0] = 1; s.border[1] = 1; s.border[2] = .1f; s.border_px = 1;
    return s;
}
Style card_style(double size) {
    Style s;
    s.title = true;
    s.size = size; s.min_size = 11; s.pitch = 1.3;
    s.fill_bottom[0] = .80f; s.fill_bottom[1] = .83f; s.fill_bottom[2] = .90f;
    s.outline[0] = s.outline[1] = s.outline[2] = .03f;
    s.outline_px = 1.6; s.shadow_px = 1.2; s.shadow_alpha = .55;
    return s;
}
Style page_style(const std::string& locale, bool center) {
    Style s;
    s.bold = false; s.center = center;
    s.size = localization::style(locale) == "en" ? 13 : 13.5; s.min_size = 8; s.pitch = localization::style(locale) == "en" ? 1.45 : 1.62;
    s.width = 256; s.max_height = 204;
    for (int c = 0; c < 3; ++c) { s.fill_top[c] = .95f; s.fill_bottom[c] = .88f; s.outline[c] = 0; }
    s.outline_px = 1.1; s.outline_alpha = .8; s.shadow_px = .8; s.shadow_alpha = .5;
    return s;
}
// Staff roll: centred, rows about 30 units apart like the original pages.
Style staff_style(const std::string& locale) {
    Style s = page_style(locale, true);
    s.width = 288; s.pitch = localization::style(locale) == "en" ? 2.0 : 2.15; s.max_height = 236;
    return s;
}
// Copyright page: left-aligned lines under the © column, as in the original.
Style copyright_style(const std::string& locale) {
    Style s = page_style(locale, false);
    s.size = localization::style(locale) == "en" ? 12.5 : 13; s.pitch = 1.45; s.width = 288; s.max_height = 196;
    return s;
}
// Title demo names: white over a dark rim like the originals' grey ramps; one line each,
// narrowed rather than shrunk when a translation runs long.
Style demo_style(double size, double max_width) {
    Style s;
    s.size = size; s.min_size = size * .7; s.pitch = 1.15; s.max_width = max_width; s.condense_min = .72;
    s.fill_bottom[0] = s.fill_bottom[1] = s.fill_bottom[2] = .80f;
    s.outline[0] = s.outline[1] = s.outline[2] = .06f;
    s.outline_px = size < 10 ? .7 : 1.0; s.shadow_px = .7; s.shadow_alpha = .5;
    return s;
}

// Lines in their own styles, one under another and centred: each drawn alone, then laid
// over each other (premultiplied) with the padding between them taken out.
struct Piece { Style style; std::string text; };
TextImage stacked(const std::vector<Piece>& pieces, const std::string& locale) {
    constexpr double density = 8;
    std::vector<TextImage> images;
    std::vector<double> pads;
    for (const auto& piece : pieces) {
        if (piece.text.empty()) continue;
        images.push_back(draw(piece.style, locale, piece.text, density));
        pads.push_back(piece.style.outline_px + piece.style.shadow_px + 1);
    }
    TextImage out;
    if (images.empty()) return out;
    std::vector<int> top(images.size());
    int width = 0, height = 0;
    for (size_t i = 0; i < images.size(); ++i) {
        if (i) height -= int(std::lround((pads[i - 1] + pads[i] - 1.5) * density));
        top[i] = height;
        height += int(images[i].height);
        width = std::max(width, int(images[i].width));
    }
    out.width = uint32_t(width); out.height = uint32_t(height);
    out.units[0] = float(width / density); out.units[1] = float(height / density);
    out.rgba.assign(size_t(width) * height * 4, 0);
    for (size_t i = 0; i < images.size(); ++i) {
        const auto& image = images[i];
        const int left = (width - int(image.width)) / 2;
        for (int y = 0; y < int(image.height); ++y)
            for (int x = 0; x < int(image.width); ++x) {
                const uint8_t* s = &image.rgba[(size_t(y) * image.width + x) * 4];
                uint8_t* d = &out.rgba[(size_t(top[i] + y) * width + left + x) * 4];
                const float keep = 1 - s[3] / 255.f;
                for (int c = 0; c < 4; ++c) d[c] = uint8_t(std::min(255.f, s[c] + d[c] * keep + .5f));
            }
    }
    return out;
}

// The record's text without its end mark.
std::string record(const uint8_t* rdram, uint16_t id) {
    std::string text = dialogue::ui_text(rdram, id);
    if (const auto end = text.find("<END>"); end != std::string::npos) text.erase(end);
    return text;
}

// Hash for cache keys: the style's numbers and the text.
std::string style_key(const Style& s) {
    char buffer[160];
    std::snprintf(buffer, sizeof buffer, "%d%d%d%d%d%d/%.2f/%.2f/%.3f/%.1f/%.1f/%.1f/%.2f/%.2f/%.2f/%.2f/%.2f", s.bold, s.center, s.title, s.banner, s.balance, int(s.origin), s.size,
                  s.min_size, s.pitch, s.width, s.max_width, s.max_height, s.outline_px, s.shadow_px, s.outline_alpha, s.shadow_alpha,
                  s.condense_min);
    return buffer;
}

void job_for(TextJob& job, const Style& style, const std::string& locale, const std::string& text, const char* kind) {
    job.key = std::string(kind) + "|" + locale + "|" + style_key(style) + "|" + text;
    job.render = [style, locale, text] { return draw(style, locale, text); };
}

float brightest(const sprites::SceneId& id, int channel) {
    int best = 1;
    double lum = -1;
    for (int i = 1; i < 14; ++i) {
        const uint16_t c = id.colors[i];
        if (!(c & 1)) continue;
        const double l = .3 * ((c >> 11) & 31) + .59 * ((c >> 6) & 31) + .11 * ((c >> 1) & 31);
        if (l > lum) { lum = l; best = i; }
    }
    const uint16_t c = id.colors[best];
    return float((c >> (11 - 5 * channel)) & 31) / 31.f;
}
}

std::string key(const Style& style) { return style_key(style); }

sprites::TextImage render(const text::FontSet& set, const Style& style, const std::string& locale,
                          const std::string& body, double density) {
    const auto source = paragraphs(body);
    std::vector<Line> lines;
    double size = style.size, block_width = 0;
    for (;; size -= .5) {
        lines.clear(); block_width = 0;
        bool overflow = false;
        for (const auto& paragraph : source) {
            if (paragraph.empty()) { lines.push_back({{}, 0, 0, true}); continue; }
            const auto layout = style.balance && style.width > 0
                ? set.layout_balanced(paragraph, size, style.width, locale)
                : set.layout(paragraph, size, style.width > 0 ? style.width : 100000, locale);
            for (size_t i = 0; i < layout.lines().size(); ++i) {
                const auto& line = layout.lines()[i];
                overflow = overflow || line.overflow || (style.max_width > 0 && line.width * style.condense_min > style.max_width);
                block_width = std::max(block_width, line.width);
                lines.push_back({layout, i, line.width, false});
            }
        }
        const double height = lines.size() * size * style.pitch;
        if (size - .5 < style.min_size || (!overflow && (style.max_height <= 0 || height <= style.max_height))) break;
    }
    const double pitch = size * style.pitch;
    const double pad = style.outline_px + style.shadow_px + 1;
    TextImage image;
    image.units[0] = float(block_width + 2 * pad);
    image.units[1] = float(lines.size() * pitch + 2 * pad);
    // Where the text block starts, and the plate box (units) when there is one.
    double left = pad, top = pad, plate_box[4]{};
    const bool plated = style.plate[3] > 0;
    if (plated) {
        const double w = std::max(block_width + 2 * style.plate_pad, style.min_plate[0]);
        const double h = std::max(lines.size() * pitch + 2 * style.plate_pad, style.min_plate[1]);
        image.units[0] = float(w + 2); image.units[1] = float(h + 2);
        plate_box[0] = 1; plate_box[1] = 1; plate_box[2] = 1 + w; plate_box[3] = 1 + h;
        left = 1 + (w - block_width) / 2; top = 1 + (h - lines.size() * pitch) / 2;
    }
    image.origin[0] = float(left + (style.origin == Style::Origin::right ? block_width
                                    : style.origin == Style::Origin::center ? block_width / 2 : 0));
    image.origin[1] = float(top);
    image.width = uint32_t(std::ceil(image.units[0] * density));
    image.height = uint32_t(std::ceil(image.units[1] * density));
    if (image.width > 4096 || image.height > 4096) {
        const double fit = std::min(4096.0 / image.width, 4096.0 / image.height);
        return render(set, style, locale, body, density * fit);
    }
    presentation::Bgra8Surface surface(image.width, image.height);
    std::vector<float> top_of(image.height, -1);    // texel row -> top of its glyph line, in texels
    double glyph_height = size * 1.22;
    for (size_t n = 0; n < lines.size(); ++n) {
        const auto& line = lines[n];
        const double box_top = top + n * pitch;
        if (line.blank) continue;
        glyph_height = line.layout.line_height();
        const double y = box_top + (pitch - glyph_height) / 2;
        const double x = left + (style.center ? (block_width - line.width) / 2 : 0);
        text::TextDraw options;
        options.x = x * density; options.y = y * density; options.scale = density;
        options.first_line = line.index; options.line_count = 1;
        line.layout.draw(surface, options);
        for (int r = int(box_top * density); r < int((box_top + pitch) * density) && r < int(image.height); ++r)
            if (r >= 0) top_of[size_t(r)] = float(y * density);
    }
    const int w = int(image.width), h = int(image.height);
    std::vector<float> cover(size_t(w) * h);
    for (size_t i = 0; i < cover.size(); ++i) cover[i] = surface.pixels[i * 4 + 3] / 255.f;
    const auto dist = distance(cover, w, h);
    const float radius = float(style.outline_px * density);
    std::vector<float> ring(cover.size());
    for (size_t i = 0; i < ring.size(); ++i)
        ring[i] = std::max(cover[i], std::clamp(radius + .5f - dist[i], 0.f, 1.f)) * float(style.outline_alpha);
    const int shift = int(std::lround(style.shadow_px * density));
    image.rgba.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        float t = 0;
        if (top_of[size_t(y)] >= 0) t = std::clamp(float((y - top_of[size_t(y)]) / (glyph_height * density)), 0.f, 1.f);
        float fill[3];
        for (int c = 0; c < 3; ++c) fill[c] = style.fill_top[c] + (style.fill_bottom[c] - style.fill_top[c]) * t;
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            float a = 0, rgb[3] = {0, 0, 0};
            if (plated) {
                // Premultiplied plate, its border a band just inside the edge; edges antialiased.
                const double ux = (x + .5) / density, uy = (y + .5) / density;
                const double inside = std::min({ux - plate_box[0], plate_box[2] - ux, uy - plate_box[1], plate_box[3] - uy});
                const float cover_plate = float(std::clamp(inside * density + .5, 0.0, 1.0));
                const float edge = style.border_px > 0 ? float(std::clamp((style.border_px - inside) * density + .5, 0.0, 1.0)) : 0.f;
                const float plate_a = style.plate[3] * cover_plate * (1 - edge), border_a = cover_plate * edge;
                for (int c = 0; c < 3; ++c) rgb[c] = style.plate[c] * plate_a + style.border[c] * border_a;
                a = plate_a + border_a;
            }
            if (shift > 0 && x >= shift && y >= shift) {
                const float s2 = ring[size_t(y - shift) * w + (x - shift)] * float(style.shadow_alpha);
                for (int c = 0; c < 3; ++c) rgb[c] *= 1 - s2;
                a = s2 + a * (1 - s2);
            }
            const float o = ring[i];
            for (int c = 0; c < 3; ++c) rgb[c] = style.outline[c] * o + rgb[c] * (1 - o);
            a = o + a * (1 - o);
            const float f = cover[i];
            for (int c = 0; c < 3; ++c) rgb[c] = fill[c] * f + rgb[c] * (1 - f);
            a = f + a * (1 - f);
            for (int c = 0; c < 3; ++c) image.rgba[i * 4 + c] = uint8_t(std::lround(std::clamp(rgb[c], 0.f, 1.f) * 255));
            image.rgba[i * 4 + 3] = uint8_t(std::lround(std::clamp(a, 0.f, 1.f) * 255));
        }
    }
    // Narrowed to max_width: area-average each row onto fewer texels (premultiplied).
    if (style.max_width > 0 && block_width > style.max_width && style.condense_min < 1) {
        const double f = std::max(style.condense_min, style.max_width / block_width);
        const int nw = std::max(1, int(std::ceil(w * f)));
        std::vector<uint8_t> out(size_t(nw) * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < nw; ++x) {
                const double s0 = x / f, s1 = std::min(double(w), (x + 1) / f);
                double sum[4]{}, total = 0;
                for (int sx = int(s0); sx < int(std::ceil(s1)); ++sx) {
                    const double wgt = std::min(s1, sx + 1.0) - std::max(s0, double(sx));
                    if (wgt <= 0) continue;
                    for (int c = 0; c < 4; ++c) sum[c] += wgt * image.rgba[(size_t(y) * w + sx) * 4 + c];
                    total += wgt;
                }
                for (int c = 0; c < 4; ++c) out[(size_t(y) * nw + x) * 4 + c] = uint8_t(std::lround(total > 0 ? sum[c] / total : 0));
            }
        image.rgba = std::move(out);
        image.width = uint32_t(nw);
        image.units[0] = float(image.units[0] * f);
        image.origin[0] = float(image.origin[0] * f);
    }
    return image;
}

sprites::TextImage draw(const Style& style, const std::string& locale, const std::string& body, double density) {
    return render(*fonts(locale, style.bold, style.title, style.banner), style, locale, body, density);
}

namespace {
// A Japanese title card in the cards' own lettering, each piece where the original card puts
// it (story_cards.hpp): x is the piece's first letter (centre: the middle of its letters), y
// the top of its 24-row glyph cell, in card units. The image is the card's size plus an even
// margin, so centred on the original frame every piece lands where the original's does.
struct Placed { std::string text; double x, y; bool centre = false; };
TextImage laid_out(const std::vector<Placed>& pieces, double width, double height) {
    constexpr double density = 8;
    Style style = card_style(24);
    style.center = false;
    style.pitch = 1.22;   // the layout's own pitch: the glyph cell starts at the image origin
    const double pad = style.outline_px + style.shadow_px + 1;
    TextImage out;
    out.units[0] = float(width + 2 * pad); out.units[1] = float(height + 2 * pad);
    out.width = uint32_t(std::ceil(out.units[0] * density)); out.height = uint32_t(std::ceil(out.units[1] * density));
    out.rgba.assign(size_t(out.width) * out.height * 4, 0);
    for (const auto& piece : pieces) {
        const auto image = render(*lettering(), style, "ja", piece.text, density);
        // The letters' extent: the opaque outline runs outline_px outside them (the shadow is fainter).
        int first = int(image.width), last = -1;
        for (int y = 0; y < int(image.height); ++y)
            for (int x = 0; x < int(image.width); ++x)
                if (image.rgba[(size_t(y) * image.width + x) * 4 + 3] > 200) { first = std::min(first, x); last = std::max(last, x); }
        if (last < 0) continue;
        const double ink_left = first / density + style.outline_px, ink_right = (last + 1) / density - style.outline_px;
        const double x = piece.centre ? piece.x - (ink_right - ink_left) / 2 : piece.x;
        const int dx = int(std::lround((pad + x - ink_left) * density));
        const int dy = int(std::lround((pad + piece.y - image.origin[1]) * density));
        for (int y = 0; y < int(image.height); ++y) {
            if (dy + y < 0 || dy + y >= int(out.height)) continue;
            for (int x = 0; x < int(image.width); ++x) {
                if (dx + x < 0 || dx + x >= int(out.width)) continue;
                const uint8_t* src = &image.rgba[(size_t(y) * image.width + x) * 4];
                uint8_t* dst = &out.rgba[(size_t(dy + y) * out.width + dx + x) * 4];
                const float keep = 1 - src[3] / 255.f;
                for (int c = 0; c < 4; ++c) dst[c] = uint8_t(std::min(255.f, src[c] + dst[c] * keep + .5f));
            }
        }
    }
    return out;
}

// The card's lines for a record (戦え!熱き血のファイターたち, OZ分裂 （前）) as story_cards.hpp
// lays them out; empty when the record does not fit the layout.
std::vector<Placed> card_lines(const story_cards::Layout& layout, const std::string& record) {
    std::u16string words = text::to_utf16(record), part;
    if (const auto open = words.rfind(u'\uFF08'); open != std::u16string::npos && open + 3 == words.size() &&
        words[open + 2] == u'\uFF09' && std::u16string_view(u"\u524D\u4E2D\u5F8C").find(words[open + 1]) != std::u16string_view::npos) {
        part = std::u16string{words[open + 1], u'\u7DE8'};   // （前） -> 前編
        words.resize(open);
    }
    std::erase_if(words, [](char16_t c) { return c == u' ' || c == u'\u3000'; });
    if ((layout.lines == (layout.split ? 3 : 2)) != !part.empty() || layout.split >= words.size() || layout.gap >= words.size())
        return {};
    std::vector<std::u16string> lines;
    if (layout.split) lines = {u"\u300C" + words.substr(0, layout.split), words.substr(layout.split) + u"\u300D"};
    else lines = {u"\u300C" + words + u"\u300D"};
    if (!part.empty()) lines.push_back(part);
    const uint8_t xs[] = {layout.x0, layout.x1, layout.x2}, ys[] = {layout.y0, layout.y1, layout.y2};
    std::vector<Placed> pieces;
    for (size_t i = 0; i < lines.size(); ++i) pieces.push_back({text::to_utf8(lines[i]), double(xs[i]), double(ys[i])});
    // The card's space: the words after it are a piece of their own, where the card starts them.
    if (layout.gap_x) {
        const bool second = layout.split && layout.gap >= layout.split;
        auto& line = lines[second ? 1 : 0];
        const size_t at = (second ? layout.gap - layout.split : layout.gap) + (second ? 0 : 1);   // past 「
        if (at == 0 || at >= line.size()) return {};
        pieces[second ? 1 : 0].text = text::to_utf8(line.substr(0, at));
        pieces.push_back({text::to_utf8(line.substr(at)), double(layout.gap_x), double(ys[second ? 1 : 0])});
    }
    return pieces;
}
}

bool describe(const uint8_t* rdram, const sprites::SceneId& id, TextJob& job) {
    const auto catalog = localization::snapshot();
    const std::string locale = catalog->locale;
    const bool cjk = localization::style(locale) != "en";
    // Battle HUD: ability banners and the response badges.
    if (id.atlas == kHudAtlas && id.palette == kHudPalette && id.scene >= kBannerFirst && id.scene <= kDummy) {
        const bool badge = id.scene >= kBadgeFirst && id.scene < kHyperJammer;
        std::string text;
        if (badge) text = catalog->ui(kBadgeLabels[id.scene - kBadgeFirst]);
        else if (id.scene == kHyperJammer) text = dialogue::ui_text(rdram, 1116);
        else if (id.scene == kDummy) text = catalog->ui("hud_dummy");
        else if (const uint16_t record = kBannerRecords[id.scene - kBannerFirst]) text = dialogue::ui_text(rdram, record);
        else text = catalog->ui(kBannerLabels[id.scene - kBannerFirst]);
        if (const auto end = text.find("<END>"); end != std::string::npos) text.erase(end);
        if (text.empty()) return false;
        job_for(job, banner_style(badge, locale), locale, text, badge ? "hud-badge" : "hud-banner");
        return true;
    }
    // Title demo: a work's title (its caption above, small lines below) or a unit's name
    // (its model number above).
    const bool work = id.atlas == kTitleAtlas && id.palette == kWorkPalette && id.scene >= kWorkFirst && id.scene <= kWorkLast;
    const bool unit = id.atlas == kUnitAtlas && id.palette == kUnitPalette && id.scene >= kUnitFirst && id.scene <= kUnitLast;
    if (work || unit) {
        std::vector<Piece> pieces;
        if (work) {
            const auto& entry = kDemoWorks[id.scene - kWorkFirst];
            std::string caption, title = record(rdram, uint16_t(kWorkTitlesSplit + entry.work));
            if (const auto br = title.find('\n'); br != std::string::npos) {   // <BR>, as the record expands
                caption = title.substr(0, br);
                title.erase(0, br + 1);
                // "Dancouga:<BR>Super Beast Machine God": the name is the big line.
                if (!caption.empty() && caption.back() == ':') { caption.pop_back(); std::swap(caption, title); }
            } else if (entry.caption) {
                caption = record(rdram, entry.caption);
            }
            pieces.push_back({demo_style(cjk ? 9.5 : 8.5, 220), caption});
            pieces.push_back({demo_style(cjk ? 16 : 14, 230), title});
            pieces.push_back({demo_style(7.5, 220), entry.below});
            if (*entry.subtitle) pieces.push_back({demo_style(cjk ? 11 : 10, 220), catalog->ui(entry.subtitle)});
        } else {
            const auto& entry = kDemoUnits[id.scene - kUnitFirst];
            pieces.push_back({demo_style(7.5, 200), entry.model});
            pieces.push_back({demo_style(cjk ? 16 : 14, 230), record(rdram, uint16_t(table_window::unit_name(entry.unit)))});
        }
        job.key = std::string(work ? "demo-work|" : "demo-unit|") + locale;
        for (const auto& piece : pieces) job.key += "|" + style_key(piece.style) + "|" + piece.text;
        job.render = [pieces, locale] { return stacked(pieces, locale); };
        return true;
    }
    // Title ring menu and PRESS START BUTTON; the palette's brightest colour tints it.
    if (id.atlas == kTitleAtlas && id.scene >= kPressStart && id.scene <= kMenuLast) {
        const auto label = catalog->ui(kMenuLabels[id.scene - kPressStart]);
        job_for(job, menu_style(id.scene == kPressStart), locale, label, "menu");
        for (int c = 0; c < 3; ++c) job.tint[c] = brightest(id, c);
        return true;
    }
    // Chapter title card: 第 N 話 (slot 0x9D) and the title (slot 0x9C).
    if (id.palette == story_cards::palette) {
        const bool number = id.scene >= story_cards::number_first && id.scene <= story_cards::number_last;
        uint16_t record = 0;
        if (number && id.slot != kTitleSlot) {
            const std::string n = std::to_string(id.scene - story_cards::number_first + 1);
            if (locale == "ja" && lettering()) {
                // As the card: 第 and 話 in place, the digits centred between them.
                using namespace story_cards;
                const std::vector<Placed> pieces{{"\xE7\xAC\xAC", number_dai, number_y},   // 第
                                                 {n, number_digits_x2 / 2.0, number_digit_y, true},
                                                 {"\xE8\xA9\xB1", number_wa, number_y}};  // 話
                job.key = "chapter-number-card|" + n;
                job.render = [pieces] { return laid_out(pieces, number_width, number_height); };
                return true;
            }
            std::string label = catalog->ui("intermission_episode");
            const auto at = label.find("{n}");
            if (at != std::string::npos) label.replace(at, 3, n);
            job_for(job, card_style(24), locale, label, "chapter-number");
            return true;
        }
        const story_cards::Layout* layout = nullptr;
        if (number || campaign::title(rdram[kStageScene ^ 3], locale)) {
            // The two 第１話 placeholder cards: the stage's own title record. A
            // campaign stage's title replaces whichever card its scene shows.
            record = uint16_t(281 + rdram[kStageScene ^ 3]);
        } else {
            for (size_t i = 0; i < std::size(story_cards::cards); ++i)
                if (story_cards::cards[i].scene == id.scene) {
                    record = story_cards::cards[i].text; layout = &story_cards::layouts[i];
                    break;
                }
        }
        if (!record) return false;
        std::string title = dialogue::ui_text(rdram, record);
        if (title.empty()) return false;
        // Japanese: the card's own lines in its own lettering, where the card puts them.
        if (locale == "ja" && layout && layout->lines && lettering()) {
            if (auto pieces = card_lines(*layout, title); !pieces.empty()) {
                job.key = "chapter-title-card|" + title;
                job.render = [pieces, w = layout->width, h = layout->height] { return laid_out(pieces, w, h); };
                return true;
            }
        }
        // As the card has them: the part ((上), (Part 2)) on a line of its own, and where the card
        // breaks after its first ！, a break after the translation's first ！ or ，.
        std::string part;
        if (layout && layout->lines > (layout->split ? 2 : 1) && (title.ends_with(")") || title.ends_with("\xEF\xBC\x89"))) {
            size_t open = std::string::npos;
            for (const std::string mark : {"(", "\xEF\xBC\x88"})   // ( （
                if (const auto found = title.rfind(mark); found != std::string::npos && (open == std::string::npos || found > open))
                    open = found;
            if (open != std::string::npos && open > 0) {
                part = title.substr(open);
                title.erase(title.find_last_not_of(' ', open - 1) + 1);
            }
        }
        if (layout && layout->split) {
            const std::string marks[] = {"\xEF\xBC\x81", "!", "\xEF\xBC\x9F", "?", "\xEF\xBC\x8C", ","};   // ！ ! ？ ? ， ,
            size_t at = std::string::npos;
            for (const auto& mark : marks)
                if (const auto found = title.find(mark); found < at) at = found;
            if (at != std::string::npos) {
                size_t after = at;
                for (bool more = true; more;) {   // past a run of marks (!?)
                    more = false;
                    for (const auto& mark : marks)
                        if (title.compare(after, mark.size(), mark) == 0) { after += mark.size(); more = true; break; }
                }
                if (const auto next = title.find_first_not_of(' ', after); next != std::string::npos)
                    title = title.substr(0, after) + "<BR>" + title.substr(next);
            }
        }
        if (cjk) title = "\xE3\x80\x8C" + title + "\xE3\x80\x8D";   // 「」
        if (!part.empty()) title += "<BR>" + part;
        Style style = card_style(cjk ? 19 : 22);   // English larger (user, 2026-10-20); a tall title shrinks to the height
        style.width = 280; style.max_height = 84; style.balance = true;
        job_for(job, style, locale, title, "chapter-title");
        job.anchor = TextJob::Anchor::top;
        return true;
    }
    // Opening, ending, staff roll and copyright pages: the dialogue text files' @intro:<resource> entries.
    const bool intro = id.palette == kIntroPalette && id.atlas >= kIntroFirst && id.atlas <= kIntroLast;
    const bool ending = id.palette == kEndingPalette && id.atlas >= kEndingFirst && id.atlas <= kEndingLast;
    const bool staff = id.palette == kEndingPalette && id.atlas >= kStaffFirst && id.atlas <= kStaffLast;
    const bool copyright = id.palette == kCopyrightPalette && id.atlas == kCopyrightAtlas;
    if (intro || ending || staff || copyright) {
        std::string words = dialogue::page_text(locale, id.atlas);
        if (words.empty()) words = dialogue::page_text("ja", id.atlas);
        if (words.empty()) return false;
        if (id.atlas == kEndingClose) job_for(job, card_style(30), locale, words, "ending-close");
        else if (staff) job_for(job, staff_style(locale), locale, words, "staff");
        else if (copyright) job_for(job, copyright_style(locale), locale, words, "copyright");
        else job_for(job, page_style(locale, ending), locale, words, intro ? "intro" : "ending");
        return true;
    }
    return false;
}
}
