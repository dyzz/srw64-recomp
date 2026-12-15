#pragma once
// A battle quote waits for its MOD voice (docs/design/audio-mods.md §12). The original shows
// each quote for a time fixed in its text record (32 logic frames for nearly all of them,
// about a second), and the animation's quote states (801C840C, states 2/7/13/18) wait for the
// box to close before the attack goes on. A spoken line is usually longer, so the next line
// cut it off. Here the box stays open while its own line is still being spoken: where the
// animation waits for the box, it waits for the voice too, as in later games where the pilot
// finishes the shout before the attack plays.
//
// The text engine (8008D748, every logic frame, slots at D_800FBAB0 step 0x218): +0x02 the
// status (1 shown), +0x20E the mode (2 timed, 3 timed and followed by the next record, as in
// a combination attack's exchange), +0x210 the timer, counted down; when it goes below zero
// the box turns to its next segment (+0x215 of +0x214) or, on the last, closes (mode 2) or
// loads the next record (mode 3). During extra voice time the wrapper compensates for this decrement.
//
// Not while the game is hurried (the voice is then spoken faster instead, music.cpp
// voice_speed), nor past `limit` frames of holding one line. A pressed A lets the line go.
#include "guest_memory.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace srw64::voice_wait {

constexpr uint32_t slots=0x800FBAB0, stride=0x218, pressed=0x8015CAF0;
constexpr uint16_t a_button=0x8000;
constexpr unsigned limit=300;   // logic frames, 10 s at the original speed
// The animation state in overlay load_00121560; states 0/1 begin a battle.
constexpr uint32_t state=0x80250000;

struct Box {uint8_t status{};int8_t mode{};int16_t timer{};uint8_t segments{},segment{};uint16_t record{};};

inline Box read_box(const uint8_t* ram,unsigned slot) {
    const uint32_t p=slots+slot*stride;
    return {uint8_t(guest::read(ram,p+2,1)),int8_t(guest::read(ram,p+0x20E,1)),int16_t(guest::read(ram,p+0x210,2)),
            uint8_t(guest::read(ram,p+0x214,1)),uint8_t(guest::read(ram,p+0x215,1)),uint16_t(guest::read(ram,p,2))};
}

// A timed box: each segment shows for the timer and turns the page; the last closes it.
inline bool timed(const Box& b) {return b.status==1 && (b.mode==2 || b.mode==3);}
// A timed box's last segment closes on the update after its timer reaches zero.
inline bool timed_last(const Box& b) {
    return timed(b) && (b.segments==0 || b.segment==b.segments);
}

// Each segment's share of the line (§12.4): its spoken characters in the Japanese record the
// game shows (the box's text at +0x0C, glyph codes; FFFD ends a segment, FFFE a line, FFFF the
// text). Punctuation and spaces are not counted.
constexpr uint32_t text=0x0C;
constexpr unsigned text_limit=256;
inline bool spoken(std::string_view glyph) {
    if(glyph.empty())return true;   // no glyph table: every code counts
    if(glyph.size()>3 && glyph.substr(0,3)=="\xE3\x80\x94")return false;   // 〔XXXX〕: an icon without a glyph
    for(size_t i=0;i<glyph.size();) {
        const auto c=uint8_t(glyph[i]);
        uint32_t cp=c;size_t n=1;
        if(c>=0xF0){cp=c&7;n=4;}else if(c>=0xE0){cp=c&15;n=3;}else if(c>=0xC0){cp=c&31;n=2;}
        for(size_t k=1;k<n && i+k<glyph.size();++k)cp=(cp<<6)|(uint8_t(glyph[i+k])&63);
        i+=n;
        const bool quiet=cp<0x30 || (cp>=0x3A && cp<=0x40) || (cp>=0x5B && cp<=0x60) || (cp>=0x7B && cp<=0x7F)
            || (cp>=0x2000 && cp<=0x206F)                              // general punctuation: … ‥ — “ ”
            || (cp>=0x3000 && cp<=0x303F && cp!=0x3005 && cp!=0x3006)  // 、。「」『』〜 (not 々 〆)
            || cp==0x30FB                                              // ・
            || (cp>=0xFF01 && cp<=0xFF0F) || (cp>=0xFF1A && cp<=0xFF20) || (cp>=0xFF3B && cp<=0xFF40)
            || (cp>=0xFF5B && cp<=0xFF65);                             // ！？（）：etc.
        if(!quiet)return true;
    }
    return false;
}
// Spoken characters per segment of glyph codes; `glyph` names a code (empty when unknown).
inline std::vector<unsigned> weights(const std::vector<uint16_t>& codes,const std::function<std::string(uint16_t)>& glyph) {
    std::vector<unsigned> out(1,0);
    for(const auto code : codes) {
        if(code==0xFFFF)break;
        if(code==0xFFFD){out.push_back(0);continue;}
        if(code==0xFFFE)continue;
        if(spoken(glyph(code)))++out.back();
    }
    return out;
}
inline std::vector<uint16_t> codes(const uint8_t* ram,unsigned slot) {
    std::vector<uint16_t> out;
    const uint32_t p=slots+slot*stride+text;
    for(unsigned i=0;i<text_limit;++i) {
        const auto code=uint16_t(guest::read(ram,p+2*i,2));
        out.push_back(code);
        if(code==0xFFFF)break;
    }
    return out;
}
// Seconds of the line that belong to the segments after this one: the length of the line
// times their share. Shares by spoken characters; equal shares when the record's segments do
// not match the box or none are spoken (a line of "……！").
inline double after(const Box& b,double length,const std::vector<unsigned>& w) {
    const unsigned count=b.segments+1u,at=std::min<unsigned>(b.segment,b.segments);
    if(b.segments==0 || at+1>=count)return 0;
    unsigned total=0,later=0;
    for(unsigned i=0;i<w.size();++i){total+=w[i];if(i>at)later+=w[i];}
    if(w.size()!=count || total==0)return length*double(count-1-at)/count;
    return length*double(later)/total;
}

// The state of the wait across frames: the line held and for how long, and a line let go.
struct Wait {int record{-1};unsigned frames{};int released{-1};};
inline Wait wait;   // the game's (game_hooks.cpp hold_quote_for_voice)

// Each segment of a timed box ends at its own moment in the line (§12.4): its share of the
// line, counted from the start. `seconds` is what is left of the line (delay included, unknown
// while decoding), `later` the part of it that belongs to the segments after this one. When
// what this segment still has to say is longer than its window, the excess plays first with
// the animation held; then the original frames run with the rest. The last segment has
// `later` 0: the line ends with the box. A segment that took longer than its share leaves
// less for the next ones. `limit` counts the whole line.
inline bool hold(Wait& w,const Box& b,std::optional<double> seconds,bool hurried,bool a_pressed,double later=0) {
    if(!timed(b) || hurried)return false;
    if(int(b.record)!=w.record){w.record=b.record;w.frames=0;}
    // A lets a spoken line go whenever it is pressed, also while the original frames run.
    if(a_pressed && (!seconds || *seconds>0))w.released=b.record;
    if(seconds && *seconds-later<=std::max(0,int(b.timer))/30.0)return false;
    if(w.released==int(b.record) || w.frames>=limit)return false;
    ++w.frames;
    return true;
}

// What runs in a frame added for the voice (§12.4): what has no progress. A sub-record's
// looping animation steps (80098738: +0x1A bit0 plays once, bit1 stopped or stepped by hand);
// one played once is the action's progress and stays where it is.
constexpr uint32_t sprite_slots=0x800FFA70,sprite_size=0xC4,sprite_subs=0x34,sub_size=0x30;
constexpr unsigned sprite_count=300;
inline uint32_t sub_record(unsigned slot,unsigned sub){return sprite_slots+slot*sprite_size+sprite_subs+sub*sub_size;}
inline bool once(const uint8_t* ram,uint32_t part) {
    return guest::read(ram,part,1) && (guest::read(ram,part+0x1A,2)&3)==1;
}
inline bool looping(const uint8_t* ram,uint32_t part) {
    return guest::read(ram,part,1) && guest::read(ram,part+8,1) && !(guest::read(ram,part+0x1A,2)&3);
}
// The full-screen fades (D_800FF9D8, 16 bytes a layer; 8009AFCC steps layers 0 and 1): +4 the
// type. Behaviour routines wait for a type 1 fade to reach its alpha (801C95AC, 61 calls), so
// it is progress; a type 2 flash (8009AE9C) goes out by itself and nothing waits for it.
constexpr uint32_t fades=0x800FF9D8,fade_size=16;
constexpr unsigned fade_layers=2;
inline bool flash(const uint8_t* ram,unsigned layer){return guest::read(ram,fades+layer*fade_size+4,1)==2;}

// A quote that opens while another line is still being spoken: the reaction to a hit, which
// opens in the middle of the animation (states 9/20) and so is not waited for, is often still
// speaking when the counterattack's quote opens. That quote then waits: its voice is held back
// and the animation's state machine stopped (game_hooks.cpp, wait_for_previous_line) until the
// previous line has been spoken, so the next line no longer cuts it off. The picture is still
// drawn and the text engine still runs; the waiting quote's box is kept full meanwhile.
struct Pending {int record{-1};unsigned frames{};};
inline Pending pending;

// The quote `record` opened while `current` (-1 for none) is being spoken: whether it waits.
// Not for a line A let go (`released`, Wait::released): the player chose to go on.
inline bool defer(int current,unsigned record,bool enabled,bool hurried,int released=-1) {
    return enabled && !hurried && current>=0 && current!=int(record) && current!=released;
}

// One logic frame with a quote waiting: true while it goes on waiting (the animation stays
// stopped). False lets it go: its voice is then started. Not past `limit` frames, nor once A is
// pressed or the game is hurried.
inline bool keep(Pending& p,int current,bool enabled,bool hurried,bool a_pressed) {
    if(p.record<0)return false;
    if(!enabled || hurried || a_pressed || current<0 || current==p.record || p.frames>=limit)return false;
    ++p.frames;
    return true;
}
}
