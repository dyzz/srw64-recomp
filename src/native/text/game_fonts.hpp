#pragma once
#include "portable_text.hpp"
namespace srw64::text {
// Application policy only. FontSet itself never searches the filesystem.
// With SRW64_FONT_DIR (the packaged fonts): HarmonyOS Sans SC for Chinese,
// SRW64 Sans JP then SC for Japanese, Condensed then SC for English, the symbol font behind all.
// Without it (unit tests, older probes): one system CJK face.
// weight picks the variable fonts' named instance (FontSource::weight); 0 is Regular.
std::shared_ptr<const FontSet> game_fonts(const std::string& locale,int weight=0);
// The same chain, for callers that keep their own FontSet (a worker thread).
std::vector<FontSource> game_font_sources(const std::string& locale,int weight=0);
// The chapter title cards' brush face ahead of that chain: the cards' own lettering for
// Japanese, Ma Shan Zheng for Simplified Chinese, Bakudai's brush (SRW64BrushTC) for
// Traditional Chinese, Protest Revolution for English and the rest (tools/content/build_title_fonts.py).
// Without it in SRW64_FONT_DIR the cards keep the plain chain.
std::vector<FontSource> title_font_sources(const std::string& locale,int weight=0);
// The battle banners' face ahead of the plain chain: Gmarket Sans Bold for Korean
// (SRW64BannerKO, tools/content/build_korean_fonts.py); the plain chain for the others.
std::vector<FontSource> banner_font_sources(const std::string& locale,int weight=0);
std::filesystem::path game_font_path();
// A language package's faces (docs/design/mod-language-packs.md): the chains above put its
// text faces (then, on the cards, its title face first) in front of its fallback's chain.
void set_locale_fonts(const std::string& locale,const std::string& fallback,
                      std::vector<std::filesystem::path> text,std::filesystem::path title);
// A package locale's text faces, for the shared UI; none for a built-in locale.
std::vector<std::filesystem::path> locale_fonts(const std::string& locale);
}
