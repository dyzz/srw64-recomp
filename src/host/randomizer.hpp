#pragma once
#include "json/json.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <random>
#include <string>

// The randomizer (docs/design/randomizer.md): a package's rules.json offers it, the new
// game's last page takes the player's choices, and they stay with that game. This file
// keeps the choices and how a save carries them; mod_data.hpp randomize() works out the
// numbers from them each time the packages' bytes are put together.
//
// The game recomputes a pilot from the ROM records on every load and level, so a save
// needs only the seed and the choices: 48 bits in the story variables 176-199, which no
// original script reads or writes and both save records carry with the others.
namespace srw64::randomizer {
using json=nlohmann::json;
inline constexpr unsigned version=1;             // of the numbers a seed gives; the save names it
inline constexpr uint32_t seeds=100000000;       // eight decimal digits
enum class Skills : unsigned { off, keep, full };   // keep: Newtype, Enhanced and Holy Warrior stay
struct Options {
    bool stats{},spirits{};
    Skills skills{Skills::off};
    uint32_t seed{};
    bool any() const {return stats || spirits || skills!=Skills::off;}
    bool operator==(const Options&) const=default;
};

inline uint64_t mix(uint64_t x) {   // splitmix64's step
    x+=0x9E3779B97F4A7C15ull;
    x=(x^(x>>30))*0xBF58476D1CE4E5B9ull;x=(x^(x>>27))*0x94D049BB133111EBull;
    return x^(x>>31);
}
// The numbers of one seed for one use and record: turning one choice off changes no other,
// and every platform gets the same (integers only).
class Stream {
    uint64_t state;
public:
    Stream(uint32_t seed,unsigned use,unsigned record=0):state(mix(mix(mix(seed)^use)^record)){}
    uint64_t next(){state+=0x9E3779B97F4A7C15ull;return mix(state);}
    unsigned below(unsigned n){return unsigned(next()%n);}
};
inline uint32_t new_seed(){std::random_device device;return uint32_t(((uint64_t(device())<<32)|device())%seeds);}

// --- In a save: three halfwords (variables 176-199) ------------------------------------
// seed 27 bits, stats 1, spirits 1, skills 2, version 4, check 13. Every variable of a new
// game is 3 (all ones) and a cleared record all zeros: neither passes the check.
inline constexpr unsigned first_halfword=22, halfwords=3;
inline constexpr uint32_t variables=0x8015E818;
inline uint64_t check_bits(uint64_t body){return (mix(body)^0x0A5A)&0x1FFF;}
inline uint64_t pack(const Options& o) {
    const uint64_t body=uint64_t(o.seed)|uint64_t(o.stats)<<27|uint64_t(o.spirits)<<28|uint64_t(o.skills)<<29|uint64_t(version)<<31;
    return body|check_bits(body)<<35;
}
inline std::optional<Options> unpack(uint64_t word) {
    const uint64_t body=word&((1ull<<35)-1);
    if(word>>35!=check_bits(body) || (body>>31&15)!=version)return std::nullopt;
    Options o{(body>>27&1)!=0,(body>>28&1)!=0,Skills(body>>29&3),uint32_t(body&((1u<<27)-1))};
    if(unsigned(o.skills)>2 || o.seed>=seeds || !o.any())return std::nullopt;
    return o;
}
// `read16(address)` and `write16(address,value)`: the game's halfwords, the first variable
// halfword at `base` (the live ones, or a save record's copy).
template<class Read> std::optional<Options> load(uint32_t base,Read read16) {
    uint64_t word=0;
    for(unsigned i=0;i<halfwords;++i)word=word<<16|uint16_t(read16(base+2*(first_halfword+i)));
    return unpack(word);
}
template<class Write> void store(const Options& o,Write write16) {
    const auto word=pack(o);
    for(unsigned i=0;i<halfwords;++i)write16(variables+2*(first_halfword+i),uint16_t(word>>(16*(halfwords-1-i))));
}

// On the title: the last game's choices out of the live variables. A stage or campaign
// entered directly does not reset them, and would save them as its own.
template<class Read,class Write> void forget(Read read16,Write write16) {
    if(load(variables,read16))for(unsigned i=0;i<halfwords;++i)write16(variables+2*(first_halfword+i),0xFFFF);
}

// --- rules.json --------------------------------------------------------------------------
// {"randomizer": {"stats": true, "spirits": true, "skills": "keep"}}: the page comes up
// with these; what is left out is off. "" and `out` set, or why not.
inline std::string parse_rules(const json& document,std::optional<Options>& out) {
    if(!document.is_object())return "要是对象";
    for(const auto& [key,_]:document.items())if(key!="randomizer")return "未知规则 "+key+"（randomizer）";
    const auto found=document.find("randomizer");
    if(found==document.end())return {};
    if(!found->is_object())return "randomizer：要是对象";
    Options o;
    for(const auto& [key,value]:found->items()) {
        if(key=="stats" || key=="spirits") {
            if(!value.is_boolean())return "randomizer."+key+"：要是 true 或 false";
            (key=="stats"?o.stats:o.spirits)=value.get<bool>();
        } else if(key=="skills") {
            const auto name=value.is_string()?value.get<std::string>():std::string();
            if(name=="off")o.skills=Skills::off;
            else if(name=="keep")o.skills=Skills::keep;
            else if(name=="full")o.skills=Skills::full;
            else return "randomizer.skills：要是 off、keep 或 full";
        } else return "randomizer：未知字段 "+key+"（stats、spirits、skills）";
    }
    out=o;
    return {};
}

// --- This run ------------------------------------------------------------------------------
struct State {
    std::mutex mutex;
    std::optional<Options> offer;    // the top active package's defaults: the page is shown
    std::optional<Options> chosen;   // the page's, until the new game's variables are written
    std::optional<Options> game;     // the running game's
    std::atomic<unsigned> revision{1};
};
inline State& state(){static State value;return value;}
inline std::optional<Options> offer(){auto& s=state();std::lock_guard lock(s.mutex);return s.offer;}
inline void set_offer(const std::optional<Options>& o){auto& s=state();std::lock_guard lock(s.mutex);s.offer=o;}
inline std::optional<Options> game(){auto& s=state();std::lock_guard lock(s.mutex);return s.game;}
inline void set_game(const std::optional<Options>& o) {
    auto& s=state();std::lock_guard lock(s.mutex);
    if(s.game==o)return;
    s.game=o;s.revision.fetch_add(1);
}
inline void choose(const std::optional<Options>& o){auto& s=state();std::lock_guard lock(s.mutex);s.chosen=o && o->any()?o:std::nullopt;}
inline std::optional<Options> chosen(){auto& s=state();std::lock_guard lock(s.mutex);return s.chosen;}
// A new game starts: its choices into the variables, or none. The page's confirmation and
// the reset of the variables (800A4790) both call it, whichever comes last.
template<class Write> void start(Write write16) {
    const auto o=chosen();
    if(o)store(*o,write16);
    set_game(o);
}
}
