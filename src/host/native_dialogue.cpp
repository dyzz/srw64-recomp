#include "present_trace.hpp"
#include "stall_watchdog.hpp"
#include "native_dialogue.hpp"
#include "table_window.hpp"
#include "mod_names.hpp"
#include "mod_data.hpp"
#include "librecomp/game.hpp"
#include "dialogue_data.hpp"
#include "localization/dialogue_layers.hpp"
#include "run_files.hpp"
#include "battle_hud.hpp"
#include "native_name_entry.hpp"
#include "game_hooks.hpp"
#include "funcs.h"
#include "script_skip.hpp"
#include "state_probe.hpp"
#include "presentation_settings.hpp"
#include "notices.hpp"
#include "text_update.hpp"
#include "upgrade_refund.hpp"
#include "story_mod.hpp"
#include "mod_languages.hpp"
#include "campaign.hpp"
#include "input_mode.hpp"
#include "text/button_prompts.hpp"
#include "text/game_fonts.hpp"
#include "game_adapter/dialogue_source.hpp"
#include "localization/dialogue_text.hpp"
#include "presentation/display_list_snapshots.hpp"
#include "json/json.hpp"
#include "title_row.hpp"
#include "battle_viewer.hpp"
#include "mouse.hpp"
#include <algorithm>
#include <atomic>
#include <ctime>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <stdexcept>

uint64_t srw64_current_vi();
uint32_t srw64_pad_state();
uint32_t srw64_keyboard_state();
namespace srw64::dialogue {
namespace {
using json=nlohmann::json;
constexpr uint32_t body_base=0xFBAB0, name_base=0x15CB00, stride=0x218;
// The screen transition (80099814): its task handle (zero only before the first one; the
// task then stays, drawing [0, 1) and [319, 320) when idle), and the per-line float spans
// its task 80099508 fills black each frame.
constexpr uint32_t transition_task=0x15E9C0, transition_left=0x15E9C8, transition_right=0x15ED88;
std::recursive_mutex mutex;
std::atomic<uint16_t> raw_buttons{};
// Buttons pressed since the reader last looked (read_keys, once a drawn frame): a press shorter
// than a frame's reads, the mouse's click (two reads, mouse.cpp) at 120 Hz, would otherwise
// fall between two looks and never turn the page (2026-12-18 Windows: clicks after the first
// were lost while Z turned every page).
// Only a press of the last few VIs counts: one long before (a menu's A) must not turn the
// first page of dialogue that opens later.
std::atomic<uint16_t> tapped{};
std::atomic<uint64_t> tapped_vi{};
// The reading controls bar (settings dialogue_hints): shown until bar_until, a VI.
// Shown 5 s when dialogue appears, 3 s again for a direction key or a change in how the
// player reads; fades out over its last 0.3 s. Fast-forward and skip keep it up.
constexpr uint64_t bar_first_vis=300,bar_again_vis=180,bar_fade_vis=18;
uint64_t bar_until{};
bool bar_dialogue{};                          // a box was visible in the last frame drawn
uint16_t bar_buttons{};                       // the buttons as last read, for presses
int bar_pad=-1;                               // pad_hints and pad_family last drawn
void show_bar(uint64_t vis){bar_until=std::max(bar_until,srw64_current_vi()+vis);}
std::atomic_bool bar_hidden{};               // set_hints_hidden: the bar never shows
std::atomic_bool auto_toggle{};              // an L2 press, for the next reading step
std::atomic_bool owns_input{};
uint16_t consumed_hold{};
bool enabled{}, observe{}, scene_supported{}, display_only{};
uint32_t overlay{}, executing_owner{}, reading_owner{}, skip_owner{};
uint64_t generation{}, event_serial{};
std::array<uint64_t,2> loads{}, events{};
// Each slot's text came from an event script (8009F4B4). The map's objectives (801C688C), the
// spirit and ability pages put their own text in the same slots outside any script.
std::array<bool,2> scripted{};
std::array<std::pair<uint64_t,unsigned>,2> identities{};
Reader reader;
LocaleStatus language_status;
unsigned reader_font_size=13;
std::array<Box,2> current;
std::map<uint16_t,std::string> glyphs;
std::filesystem::path output;
std::ofstream log;
presentation::DisplayListSnapshots<Frame> drawings;
std::map<uint64_t,std::shared_ptr<const Frame>> frames;
// Dialogue text files (docs/guide/dialogue-text.md): the catalogs as the profile
// built them, the bundled and the player's roots, and a pending F5 reload.
std::map<std::string,localization::Snapshot> base_catalogs;
std::filesystem::path text_bundled, text_overrides;
// @intro:<resource> text pages by locale, in catalog form; Japanese from their '>' lines.
std::mutex page_mutex;
std::map<std::string,std::map<std::string,std::string>> page_texts;
// Prepared data's intro pages (dialogue_data::tables()), under any text update's.
std::map<std::string,std::map<std::string,std::string>> prepared_pages;
json last_text_summary=json::object();   // the last load_text: entries and files per locale, problems
std::atomic_bool reload_requested{},reload_announce{};

uint8_t byte(const uint8_t* ram,uint32_t p) { return ram[p^3]; }
uint16_t half(const uint8_t* ram,uint32_t p) { uint16_t v;std::memcpy(&v,ram+(p^2),2);return v; }
uint32_t word(const uint8_t* ram,uint32_t p) { uint32_t v;std::memcpy(&v,ram+p,4);return v; }
void record(const char* kind,json extra=json::object()) {
    extra["schema"]="srw64.native-dialogue-event.v1";
    extra["kind"]=kind;extra["vi"]=srw64_current_vi();extra["overlay"]=overlay;
    log<<extra.dump()<<'\n';log.flush();
}
std::string glyph(uint16_t code) {
    auto it=glyphs.find(code);
    if(it!=glyphs.end())return it->second;
    // Keep an explicit visible diagnostic for an unresolved game-specific icon.
    char text[24];std::snprintf(text,sizeof(text),"〔%04X〕",code);return text;
}
std::string decode(const uint8_t* ram,uint32_t address,size_t limit) {
    if(address>=0x800000 || limit>(0x800000-address)/2)return {};
    std::string text;
    for(size_t i=0;i<limit;++i) {
        const uint16_t code=half(ram,address+2*i);
        if(code==0xFFFF)return text;
        if(code==0xFFFE)text+='\n';
        else if(code==0xFFFD)text+='\f';
        else text+=glyph(code);
    }
    return {}; // Unterminated guest buffers are not accepted as dialogue.
}
// The name fields the dynamic tokens <G:0124>..<G:012C> read, in token order: the
// protagonist's nickname, full, given and family name, the partner's the same, the unit.
struct NameSlot {uint32_t address;names::Field field;bool full;};
constexpr NameSlot name_slots[]={{0x10F638,names::Field::Nick,false},{0x10F650,names::Field::Name,true},
    {0x10F5F8,names::Field::Name,false},{0x10F618,names::Field::Surname,false},
    {0x10F644,names::Field::Nick,false},{0x10F674,names::Field::Name,true},
    {0x10F608,names::Field::Name,false},{0x10F628,names::Field::Surname,false},
    {0x10F698,names::Field::Unit,false}};
// A name field as the reading language shows it: a default in that language, any
// other name as stored (docs/native/default-names.md).
std::string shown_name(const std::string& stored,const NameSlot& slot,const std::string& locale) {
    const auto& table=names::default_names();
    return slot.full?table.display_full(stored,locale):table.display(slot.field,stored,locale);
}
std::string expand(const uint8_t* ram,const std::string& text,const std::string& locale) {
    std::string result;
    for(size_t i=0;i<text.size();) {
        if(text[i]!='<') {result+=text[i++];continue;}
        const auto end=text.find('>',i);
        if(end==std::string::npos)throw std::runtime_error("Invalid native text token");
        const auto token=text.substr(i+1,end-i-1);
        if(token=="BR")result+='\n';
        else if(token=="STOP")result+='\f';
        else if(token=="END")break;
        else if(token.rfind("G:",0)==0) {
            const auto code=std::stoul(token.substr(2),nullptr,16);
            if(code>=0x124 && code<=0x12C) {
                const auto& slot=name_slots[code-0x124];
                result+=shown_name(decode(ram,slot.address,16),slot,locale);
                // The guest encodes a name field as repeated copies of the
                // same token; the runtime expands that entire run once.
                const auto raw=text.substr(i,end-i+1);
                size_t next=end+1;
                while(text.compare(next,raw.size(),raw)==0)next+=raw.size();
                i=next;continue;
            }
            result+=glyph(uint16_t(code));
        }
        else throw std::runtime_error("Unsupported native text token");
        i=end+1;
    }
    return result;
}
// The original fetcher (8008CF14) swaps the protagonists' and partners' name
// records for the name fields; every other record is its text.
const NameSlot* entered_name(uint16_t id) {
    if(uint16_t(id-0x1137)<4)return &name_slots[0];
    if(uint16_t(id-0x113B)<4)return &name_slots[4];
    if(uint16_t(id-0x12A0)<4)return &name_slots[1];
    if(uint16_t(id-0x12A4)<4)return &name_slots[5];
    return nullptr;
}
// A weapon menu name with its name at [at, end): the printed 格／射 in front and P, B (then
// MAP) behind rewritten where the kind byte `now` differs from `was` in those bits.
std::string rewrite_markers(std::string text,size_t at,size_t end,uint8_t was,uint8_t now) {
    if((was^now)&mod_data::weapon_melee) {
        const std::string prefix=text.substr(0,at);
        if(prefix=="格" || prefix=="射") {
            const std::string wanted=(now&mod_data::weapon_melee)?"格":"射";
            text=wanted+text.substr(at);end+=wanted.size()-prefix.size();
        }
    }
    // The suffix is P and B in that order, then MAP when the weapon is one.
    std::string suffix=text.substr(end);
    const bool map=suffix.size()>=3 && suffix.compare(suffix.size()-3,3,"MAP")==0;
    const std::string body=map?suffix.substr(0,suffix.size()-3):suffix;
    if(body.find_first_not_of("PB")==std::string::npos) {
        bool p=body.find('P')!=std::string::npos,b=body.find('B')!=std::string::npos;
        if((was^now)&mod_data::weapon_post_move)p=now&mod_data::weapon_post_move;
        if((was^now)&mod_data::weapon_beam)b=now&mod_data::weapon_beam;
        text=text.substr(0,end)+(p?"P":"")+(b?"B":"")+(map?"MAP":"");
    }
    return text;
}
std::string record_text(const uint8_t* ram,const localization::Catalog& catalog,uint16_t id) {
    // A new unit's or weapon's name (a private record, table_window.hpp): the package's,
    // else the one it copies, whose record bytes the guest draws. A menu name keeps the
    // copied weapon's markers around the package's name.
    if(const auto of=table_window::name_of(id)) {
        const bool unit=of->kind==table_window::NameKind::unit;
        const bool pilot=of->kind==table_window::NameKind::pilot || of->kind==table_window::NameKind::pilot_full;
        std::optional<unsigned> source;
        if(pilot) {   // a new character's: the character it copies (mod_units.hpp pilots)
            const auto copies=mod_data::pilot_copies();
            if(const auto c=copies.find(of->number);c!=copies.end())source=c->second;
        } else source=unit?mod_data::unit_copy(of->number):mod_data::weapon_copy(of->number);
        // The guest draws the copied record's own bytes: the original fetcher (8008CF14) swaps
        // only the protagonists' own ids for their name fields, so a copy of one shows the
        // record as written (ブラッド), not the field holding this route's protagonist.
        std::string text;
        if(source) {
            const auto copied=table_window::name_record(of->kind,*source);
            if(pilot && entered_name(copied)) {
                const auto* value=catalog.resolve(localization::TextKey::base(0,copied));
                text=value?expand(ram,*value,catalog.locale):std::string();
            } else text=record_text(ram,catalog,copied);
        }
        if(catalog.locale=="ja" && names::guest_text_depth())return text;
        names::default_names();   // refreshes the packages' names
        if(of->kind!=table_window::NameKind::weapon_menu) {
            if(auto modded=mod_names::record(catalog.locale,id))return *modded;
            return text;
        }
        // The menu name the copied weapon shows, its name put in, and the markers set to the new
        // weapon's own kind byte (a number MOD may change it: data/weapons.json "@name").
        const auto modded=mod_names::record(catalog.locale,table_window::name_record(table_window::NameKind::weapon,of->number));
        if(!source)return modded?*modded:text;
        const auto plain=record_text(ram,catalog,table_window::name_record(table_window::NameKind::weapon,*source));
        const auto at=plain.empty()?std::string::npos:text.find(plain);
        if(at==std::string::npos)return modded?*modded:text;
        size_t end=at+plain.size();
        if(modded){text=text.substr(0,at)+*modded+text.substr(end);end=at+modded->size();}
        const auto rom=recomp::get_rom();
        const uint8_t was=upgrades::game_byte(rom,table_window::row(table_window::weapons,*source)+mod_data::weapon_kind);
        const uint8_t now=upgrades::game_byte(rom,table_window::row(table_window::weapons,of->number)+mod_data::weapon_kind);
        return (was^now)&mod_data::weapon_printed?rewrite_markers(text,at,end,was,now):text;
    }
    if(const auto* slot=entered_name(id))
        if(auto name=decode(ram,slot->address,16);!name.empty())return shown_name(name,*slot,catalog.locale);
    const auto* value=catalog.resolve(localization::TextKey::base(0,id));
    auto text=value?expand(ram,*value,catalog.locale):std::string();
    // A MOD's name for a pilot, unit or weapon (mod_names.hpp); never where the guest's own
    // Japanese is compared. A weapon's menu name keeps its markers around the new name, and
    // a number MOD that changes the weapon's kind (mod_data.hpp) gets the printed markers
    // rewritten to match (格／射 in front, P and B behind): they are text, not the record.
    if(catalog.locale!="ja" || !names::guest_text_depth()) {
        names::default_names();   // refreshes the packages' names
        if(auto modded=mod_names::record(catalog.locale,id))return *modded;
        if(id>=mod_names::text_weapon_menu && id<mod_names::text_weapon_menu+mod_names::weapon_count) {
            const uint16_t number=uint16_t(id-mod_names::text_weapon_menu);
            const auto modded=mod_names::record(catalog.locale,uint16_t(mod_names::text_weapon+number));
            const auto kind=mod_data::kind_change(number);
            if(!modded && !kind)return text;
            const auto* pure=catalog.resolve(localization::TextKey::base(0,uint16_t(mod_names::text_weapon+number)));
            auto plain=pure?expand(ram,*pure,catalog.locale):std::string();
            auto at=plain.empty()?std::string::npos:text.find(plain);
            // A plain name ending in MAP: the menu puts B between the name and that MAP.
            if(at==std::string::npos && plain.size()>3 && plain.compare(plain.size()-3,3,"MAP")==0) {
                plain.resize(plain.size()-3);
                at=plain.empty()?std::string::npos:text.find(plain);
            }
            if(at==std::string::npos)return modded?*modded:text;
            size_t end=at+plain.size();
            if(modded){text=text.substr(0,at)+*modded+text.substr(end);end=at+modded->size();}
            if(kind)text=rewrite_markers(text,at,end,kind->first,kind->second);
        }
    }
    return text;
}
// A record's Japanese as the guest draws it: names as stored, whatever a package names
// them, to compare against what a label or body holds.
std::string guest_record_text(const uint8_t* ram,const localization::Catalog& japanese,uint16_t id) {
    names::GuestText guest;
    return record_text(ram,japanese,id);
}
// The speaker label holds its record id at +0 and the glyphs it shows at +12.
// Show the record in the reading language while the label still shows that
// record's Japanese text, and a name field as shown_name does; anything else
// stays as drawn.
// In a battle viewer battle (issue #22) the eight protagonists and partners may meet
// whatever route is set, and the name fields hold only that route's two: a speaker label
// naming one of the eight (nickname 0x1137 + person, full name 0x12A0 + person) shows
// that person's own default name instead.
std::optional<std::string> viewer_person_name(uint16_t id,const std::string& locale) {
    if(!battle_viewer::busy())return std::nullopt;
    const bool nick=uint16_t(id-0x1137)<names::people,full=uint16_t(id-0x12A0)<names::people;
    if(!nick && !full)return std::nullopt;
    const auto& table=names::default_names();
    const unsigned person=nick?id-0x1137u:id-0x12A0u;
    const auto text=[&](names::Field field){const auto* row=table.find(field,person);return row?table.default_text(*row,locale):std::string();};
    if(nick)return text(names::Field::Nick);
    const auto given=text(names::Field::Name),family=text(names::Field::Surname);
    if(given.empty() || family.empty())return std::nullopt;
    return given+names::separator(locale)+family;
}
std::string speaker_name(const uint8_t* ram,uint32_t label,const localization::Catalog& language) {
    const auto shown=decode(ram,label+12,20);
    const uint16_t id=half(ram,label);
    if(auto own=viewer_person_name(id,language.locale);own && !own->empty())return *own;
    if(const auto* slot=entered_name(id))return shown_name(shown,*slot,language.locale);
    const auto japanese=localization::find("ja");
    if(!japanese || guest_record_text(ram,*japanese,id)!=shown)return shown;
    return record_text(ram,language,id);
}
// A battle quote cannot be paged: the original advances it on its own clock.
// Shrink the text until it fits the box; the log names any that still overflow.
Layout fitted(const std::u16string& body,double size,double width) {
    for(double s=size;s>9;s-=1)if(auto layout=typeset_body(body,s,{},{},width);layout.pages.size()<=1)return layout;
    return typeset_body(body,9,{},{},width);
}
std::string segment(const std::string& text,unsigned number) {
    size_t start=0;
    for(unsigned i=0;i<number;++i) {
        auto p=text.find('\f',start);if(p==std::string::npos)return {};
        start=p+1;
    }
    return text.substr(start,text.find('\f',start)-start);
}
// A story record in one language. The game runs the Japanese ROM record, so
// its pages decide how many the host confirms: a translation with fewer
// original pages confirms the rest at its end, extra ones just flow on.
Record story_record(const uint8_t* ram,const localization::Catalog& catalog,uint16_t text_id,uint32_t p) {
    // A story MOD's line (story_mod.hpp): one original page, the reader pages it.
    if(const auto line=story_mod::line(text_id,catalog.locale))return joined_record(utf16(expand(ram,*line,catalog.locale)),catalog.locale);
    const auto key=game_adapter::standard_dialogue_key(text_id);
    const auto* message=catalog.resolve(key);
    auto record=joined_record(utf16(message?expand(ram,*message,catalog.locale):decode(ram,p+12,256)),catalog.locale);
    const auto japanese=localization::find("ja");
    if(const auto* original=japanese?japanese->resolve(key):nullptr) {
        const auto end=original->find("<END>");
        size_t stops=0;
        for(auto at=original->find("<STOP>");at<end;at=original->find("<STOP>",at+6))++stops;
        record.stops.resize(stops,record.text.size());
    }
    return record;
}
void cancel(const char* reason,bool clear=false) {
    if(reader.active || reader.skipping || reader.history_open)record("boundary",{{"reason",reason}});
    reader.boundary(clear);current={};owns_input=false;reading_owner=skip_owner=0;script_skip::end();
}
void refresh(uint8_t* ram,bool create_events) {
    if(!scene_supported) {current={};owns_input=false;return;}
    unsigned active_count=0;
    for(unsigned slot=0;slot<2;++slot) {
        const uint32_t p=body_base+slot*stride, np=name_base+slot*52;
        const auto status=byte(ram,p+2), name_status=byte(ram,np+2);
        Box box;box.slot=slot;
        const int x=int32_t(word(ram,p+4)),y=int32_t(word(ram,p+8));
        // 作戦目標 fills both slots as dialogue would; a reader taking it held every key, so the
        // screen never closed (a player, 2026-10-12). Story text is loaded by a script.
        if(status<1 || status>3 || name_status!=1 || x<0 || x>135 || y<15 || y>190 || !(display_only || scripted[slot])) {
            current[slot]={};continue;
        }
        // Normal script dialogue has a 189 x 61 panel and a speaker name;
        // standalone menu/title strings never qualify for this adapter.
        const auto object=0xFFA70+((0x20+slot)*0xC4);
        float panel_width{},panel_height{};
        auto w=word(ram,object+0x10),h=word(ram,object+0x14);
        std::memcpy(&panel_width,&w,4);std::memcpy(&panel_height,&h,4);
        if(panel_width!=189 || panel_height!=61) {current[slot]={};continue;}
        box.visible=true;box.active=status==1;box.text_id=half(ram,p);
        box.segment=byte(ram,p+0x215);box.palette=byte(ram,p+3);
        box.x=x+4;box.y=y+4;
        // A battle quote's box follows the portrait to the picture's edge, wider (battle_hud.hpp).
        if(display_only){const auto moved=battle_hud::quote();box.shift_x=moved.dx;box.shift_y=moved.dy;box.width+=moved.extra;}
        box.speaker=utf16(speaker_name(ram,np,localization::catalog()));
        if(box.speaker.empty()) {current[slot]={};continue;}
        // A battle quote follows the original page by page; a story record is read whole.
        Record source;
        if(display_only) {
            const auto& catalog=localization::catalog();
            const auto* message=catalog.resolve(game_adapter::standard_dialogue_key(box.text_id));
            // A package's battle quote (mod_quotes.hpp): one page of its own.
            const auto line=message?std::nullopt:story_mod::line(box.text_id,catalog.locale);
            source.text=utf16(segment(message?expand(ram,*message,catalog.locale):line?expand(ram,*line,catalog.locale):decode(ram,p+12,256),box.segment));
        } else source=story_record(ram,localization::catalog(),box.text_id,p);
        const auto& body=source.text;
        if(body.empty()) {current[slot]={};continue;}
        const std::pair<uint64_t,unsigned> identity{loads[slot],display_only?box.segment:0};
        if(identity!=identities[slot]) {
            // A battle quote's next page keeps its load; a new load is the next quote.
            if(display_only && identity.first!=identities[slot].first && battle_quote_opened) {
#ifdef __SWITCH__
                PresentStage timing("quote_open", box.text_id);
#endif
                battle_quote_opened(box.text_id);
            }
            identities[slot]=identity;events[slot]=++event_serial;
        }
        box.event=events[slot];
        if(current[slot].event==box.event && current[slot].layout.text==body &&
           reader.font_size==reader_font_size && current[slot].width==box.width)box.layout=current[slot].layout;
        else {
#ifdef __SWITCH__
            PresentStage timing("dialogue_layout", box.text_id);
#endif
            box.layout=display_only?fitted(body,body_size(reader.font_size),box.width):typeset_body(body,body_size(reader.font_size),source.stops);
            if(display_only && box.layout.pages.size()>1)record("battle_overflow",{{"text_id",box.text_id},{"segment",box.segment},{"pages",box.layout.pages.size()}});
        }
        box.page=0;box.revealed=body.size();
        if(display_only) {
            if(box.event!=current[slot].event)record("battle_quote",{{"event",box.event},{"slot",slot},{"text_id",box.text_id},
                {"segment",box.segment},{"speaker",utf8(box.speaker)},{"text",utf8(body)},{"guest_mode",byte(ram,p+0x20E)}});
        } else if(box.active) {
            ++active_count;
            if(create_events && reader.event!=box.event) {
                reader.begin(box.event,box.text_id,box.speaker,box.layout,srw64_current_vi(),source.stops);
                auto& entry=reader.history.back();
                for(const auto& [locale,catalog]:localization::registered()) {
                    auto localized=story_record(ram,*catalog,box.text_id,p);
                    entry.localized[locale]=std::move(localized.text);
                    entry.localized_stops[locale]=std::move(localized.stops);
                    entry.localized_speaker[locale]=utf16(speaker_name(ram,np,*catalog));
                }
                srw64::state_probe::capture(ram,"dialogue-fragment",(uint32_t(box.text_id)<<8)|box.segment);
                record("fragment",{{"event",box.event},{"slot",slot},{"text_id",box.text_id},
                    {"text_key",game_adapter::standard_dialogue_key(box.text_id).value},
                    {"segment",box.segment},{"stops",source.stops},{"speaker",utf8(box.speaker)},{"text",utf8(body)},
                    {"pages",box.layout.pages.size()},{"owner",reading_owner},
                    {"guest_mode",byte(ram,p+0x20E)},{"guest_wait",half(ram,p+0x210)}});
            }
            if(reader.event==box.event) {
                box.layout=reader.layout;box.page=reader.page;box.revealed=reader.visible;
                reader.guest=box.segment;
            }
        } else if(current[slot].event==box.event && reader.font_size==reader_font_size) {
            box.page=std::min<size_t>(current[slot].page,box.layout.pages.size()-1);box.revealed=body.size();
        } else box.page=box.layout.pages.size()-1;
        current[slot]=std::move(box);
    }
    reader_font_size=reader.font_size;
    reader.active=!display_only && active_count==1;
    owns_input=reader.active && !observe;
}
json state_snapshot() {
    json state={{"schema","srw64.native-dialogue-state.v1"},{"vi",srw64_current_vi()},
        {"locale",localization::catalog().locale},{"catalog",localization::catalog().revision},
        {"active",reader.active},{"event",reader.event},{"page",reader.page},
        {"pages",reader.layout.pages.size()},{"revealed_utf16",reader.visible},
        {"font_size",reader.font_size},{"speed",reader.speed},{"automatic",reader.auto_read},{"fast",reader.fast},
        {"history_open",reader.history_open},{"history_entries",reader.history.size()},
        {"history_offset",reader.history_offset},{"skipping",reader.skipping},
        {"guest_segment",reader.guest},{"stops",reader.stops},{"page_start",reader.page_start()},
        {"page_end",reader.layout.pages.empty()?0:reader.layout.pages[reader.page].end},{"pending",reader.pending},
        {"owner",reading_owner},{"boxes",json::array()},{"history",json::array()}};
    for(const auto& entry:reader.history)state["history"].push_back({{"event",entry.event},
        {"text_id",entry.text_id},{"complete",entry.complete},{"notice",entry.notice},
        {"text",utf8(entry.text)}});
    for(const auto& box:current)if(box.visible)state["boxes"].push_back({{"active",box.active},
        {"event",box.event},{"text_id",box.text_id},{"text_key",game_adapter::standard_dialogue_key(box.text_id).value},
                    {"segment",box.segment},{"speaker",utf8(box.speaker)},
        {"text",utf8(box.layout.text)},{"page",box.page},{"pages",box.layout.pages.size()}});
    return state;
}
// Upgrade refund (upgrade_refund.hpp): a history line in every language and a
// banner in the current one, the machine named in each language.
std::string grouped(uint32_t value) {
    const auto digits=std::to_string(value);
    std::string result;
    for(size_t i=0;i<digits.size();++i){if(i && (digits.size()-i)%3==0)result+=',';result+=digits[i];}
    return result;
}
std::string filled(std::string text,const std::string& token,const std::string& value) {
    for(size_t at=text.find(token);at!=std::string::npos;at=text.find(token,at+value.size()))text.replace(at,token.size(),value);
    return text;
}
void refund_notice(const uint8_t* ram,uint16_t unit,uint32_t amount) {
    std::string name;
    for(const uint16_t code:refund::unit_name(unit))name+=glyph(code);
    std::map<std::string,std::u16string> localized;
    for(const auto& [locale,catalog]:localization::registered()) {
        // The unit's name in each language; the ROM glyphs when a catalog lacks it.
        auto local=record_text(ram,*catalog,table_window::unit_name(unit));
        localized[locale]=utf16(filled(filled(catalog->ui("refund_notice"),"{unit}",local.empty()?name:local),"{amount}",grouped(amount)));
    }
    const auto locale=localization::catalog().locale;
    const auto text=utf8(localized[locale]);
    {
        std::lock_guard lock(mutex);
        reader.note(++event_serial,std::move(localized),locale);
        record("refund_notice",{{"unit",unit},{"name",name},{"amount",amount},{"text",text}});
    }
    notices::post("refund",text);
}
// The intermission menu's EW swap for a machine already past its cap (issue #34): the
// upgrade list's "X has been refitted as Y", as a banner since no list is open.
void refitted_notice(const uint8_t* ram,uint16_t from,uint16_t to) {
    const auto rom_name=[](uint16_t unit){std::string name;for(const uint16_t code:refund::unit_name(unit))name+=glyph(code);return name;};
    const std::string from_rom=rom_name(from),to_rom=rom_name(to);
    std::map<std::string,std::u16string> localized;
    for(const auto& [locale,catalog]:localization::registered()) {
        auto a=record_text(ram,*catalog,table_window::unit_name(from)),b=record_text(ram,*catalog,table_window::unit_name(to));
        localized[locale]=utf16(filled(filled(catalog->ui("upgrade_refitted"),"{from}",a.empty()?from_rom:a),"{to}",b.empty()?to_rom:b));
    }
    const auto locale=localization::catalog().locale;
    const auto text=utf8(localized[locale]);
    {
        std::lock_guard lock(mutex);
        reader.note(++event_serial,std::move(localized),locale);
        record("refitted_notice",{{"from",from},{"to",to},{"text",text}});
    }
    notices::post("refit",text);
}
// Layer every locale's text files over the profile's catalog and swap them in.
// The report lists each problem; broken entries fall back to the layer below.
// Returns the entries loaded per locale and the problems in all of them.
std::pair<std::map<std::string,size_t>,size_t> load_text() {
    std::map<std::string,localization::Snapshot> next;
    std::vector<localization::dialogue_text::Problem> problems;
    json summary=json::object();std::map<std::string,size_t> entries;
    std::map<std::string,std::map<std::string,std::string>> pages=prepared_pages;
    // A text update (text_update.hpp) lies between the shipped text and the player's;
    // language packages' layers (mod_languages.hpp) between the update and the player's.
    const auto update=text_update::layer();
    std::map<std::string,localization::dialogue_layers::Text> effective;
    // The languages that stand on no other first: a package's language starts from its
    // fallback's text, dialogue files and pages included; ours that stand on another (Korean
    // on English, docs/design/korean.md) from its shipped catalog, which has the fallback's
    // labels and records, and the fallback's dialogue files under its own.
    std::vector<std::string> order;
    for(const bool stands:{false,true})
        for(const auto& [locale,shipped]:base_catalogs)if((localization::style(locale)!=locale)==stands)order.push_back(locale);
    for(const auto& locale:order) {
        const auto& shipped=base_catalogs.at(locale);
        const auto fallback=localization::style(locale);
        const bool package=localization::is_package(locale);
        localization::Snapshot base=package?next.at(fallback)->as_locale(locale):update?update->apply(shipped):shipped;
        localization::dialogue_layers::Text own;
        bool legacy=false;
        if(!package) {
            if(const auto* tables=dialogue_data::tables()) {
                if(auto saved=localization::dialogue_layers::prepared(*tables,locale))own=std::move(*saved);
                else {
                    own=localization::dialogue_layers::legacy(*shipped,prepared_pages[locale]);
                    legacy=fallback!=locale;
                }
            }
            // A supplied bundle can restore exact ownership even with legacy prepared data.
            if(!text_bundled.empty())own=localization::dialogue_text::load({text_bundled/locale},*base);
        }
        std::vector<std::filesystem::path> roots;
        if(update && !package)roots.push_back(update->dialogue(locale));
        const auto layers=mod_languages::layers(locale);
        for(const auto& layer:layers) {
            // Labels only where ours has the label and the same {marks}, as a text update's.
            localization::Catalog::Table labels;
            for(const auto& [key,text]:layer.ui) {
                const auto& ours=base->ui_labels();
                const auto found=ours.find(key);
                if(found==ours.end())continue;
                if(mod_languages::marks(text)!=mod_languages::marks(found->second)) {
                    problems.push_back({locale+"/"+layer.package+"/terms.json",0,key,"its {marks} differ from the label's"});continue;
                }
                labels[key]=text;
            }
            base=base->with_labels(labels,"mod:"+layer.package);
            base=base->with_translations(layer.entries,"mod:"+layer.package);
            roots.push_back(layer.folder);
        }
        if(!text_overrides.empty())roots.push_back(text_overrides/locale);
        auto result=localization::dialogue_layers::load(
            fallback==locale?localization::dialogue_layers::Text{}:effective.at(fallback),own,roots,*base);
        effective[locale]=result;
        for(auto problem:result.problems){problem.path=locale+"/"+problem.path;problems.push_back(std::move(problem));}
        summary[locale]={{"entries",result.targets.size()},{"intro",result.intro.size()},{"files",result.files},{"problems",result.problems.size()},
            {"legacy_ownership_pinned",legacy && text_bundled.empty()}};
        entries[locale]=result.targets.size();
        next[locale]=result.targets.empty()?base:base->with_translations(std::move(result.targets),"dialogue-text");
        for(auto& [key,value]:result.intro)pages[locale][key]=std::move(value);
        for(auto& [key,value]:result.intro_source)pages["ja"].try_emplace(key,std::move(value));
    }
    localization::replace(std::move(next));
    {std::lock_guard lock(page_mutex);page_texts=std::move(pages);}
    json listed=json::array();
    std::string report="SRW64 dialogue text report\n";
    if(update)report+="text update: r"+std::to_string(update->revision)+"\n";
    for(const auto& [locale,row]:summary.items()) {
        if(row.at("legacy_ownership_pinned").get<bool>())
            report+=locale+": legacy prepared dialogue pinned; regenerate data for exact fallback inheritance\n";
        report+=locale+": "+std::to_string(row.at("entries").get<size_t>())+" entries from "+std::to_string(row.at("files").get<unsigned>())+" files, "+
            std::to_string(row.at("problems").get<size_t>())+" problems\n";
    }
    for(const auto& problem:problems) {
        listed.push_back({{"path",problem.path},{"line",problem.line},{"key",problem.key},{"message",problem.message}});
        report+=problem.path+":"+std::to_string(problem.line)+"  "+(problem.key.empty()?"-":problem.key)+"  "+problem.message+"\n";
    }
    if(!text_overrides.empty()) {
        std::error_code error;std::filesystem::create_directories(text_overrides,error);
        if(!error)std::ofstream(text_overrides/"dialogue-report.txt")<<report;
    }
    record("dialogue_text",{{"bundled",text_bundled.string()},{"overrides",text_overrides.string()},
        {"text_update",update?json(update->revision):json()},{"locales",summary},
        {"problems",listed.size()>20?json(std::vector<json>(listed.begin(),listed.begin()+20)):listed}});
    {std::lock_guard lock(page_mutex);last_text_summary={{"locales",summary},{"problems",problems.size()}};}
    return {entries,problems.size()};
}
// The banner counts the reading language's entries; problems in any language.
void announce_text(const std::map<std::string,size_t>& entries,size_t problems) {
    const auto& catalog=localization::catalog();
    const auto found=entries.find(catalog.locale);
    notices::post("dialogue-text",filled(filled(catalog.ui("dialogue_text_status"),"{n}",std::to_string(found==entries.end()?0:found->second)),
        "{k}",std::to_string(problems)));
}
// F5: read the files again, rebuild every record the history holds, and resume
// the current record at the original's page, as a language switch does.
void reload_text(uint8_t* ram,bool announce) {
    try {
        const auto [entries,problems]=load_text();
        for(auto& entry:reader.history)if(!entry.notice)
            for(const auto& [locale,catalog]:localization::registered())
                if(catalog->resolve(game_adapter::standard_dialogue_key(entry.text_id))) {
                    auto localized=story_record(ram,*catalog,entry.text_id,body_base);
                    entry.localized[locale]=std::move(localized.text);entry.localized_stops[locale]=std::move(localized.stops);
                }
        language_status.locale=localization::snapshot()->locale;language_status.error.clear();++language_status.request;
        if(announce)announce_text(entries,problems);
    } catch(const std::exception& error) {
        record("dialogue_text_error",{{"error",error.what()}});
        notices::post("dialogue-text",error.what());
    }
}
void service_locale(uint8_t* ram) {
    // Also the scheduler thread's presentation step (game_hooks.cpp, 80085F30): the game
    // thread's step holds this lock across the original's calls, so only when free; a
    // reload or a locale switch then waits for the next frame.
    std::unique_lock lock(mutex,std::try_to_lock);if(!lock)return;
    if(!reload_requested.load() && language_status.request==language_status.completed)return;
    // Loading every line again holds this thread: seconds on a phone, over ten on a Switch.
    const stall::Busy long_work;
    if(reload_requested.exchange(false))reload_text(ram,reload_announce.exchange(false));
    if(language_status.request==language_status.completed)return;
    refresh(ram,true);
    if(language_status.request!=language_status.completed) {
        const auto previous_catalog=localization::snapshot();
        const auto previous_reader=reader;
        const auto previous_boxes=current;
        const auto previous_skip_owner=skip_owner;
        try {
            auto target=localization::find(language_status.locale);
            if(!target)throw std::runtime_error("Requested locale is unavailable");
            if(target!=localization::snapshot()) {
                Reader next=reader;
                localization::Scope scope(target);
                std::u16string body;std::vector<size_t> stops;
                for(const auto& entry:reader.history)if(entry.event==reader.event) {
                    const auto found=entry.localized.find(target->locale);
                    if(found!=entry.localized.end())body=found->second;
                    if(const auto at=entry.localized_stops.find(target->locale);at!=entry.localized_stops.end())stops=at->second;
                }
                if(reader.active && body.empty())throw std::runtime_error("Current record has no language snapshot");
                // The new layout starts a page where the original page the game shows begins.
                const size_t anchor=reader.guest && reader.guest<=stops.size()?stops[reader.guest-1]:0;
                next.switch_language(typeset_body(body,body_size(reader.font_size),stops,{anchor}),stops,target->locale,srw64_current_vi());
                next.previous=raw_buttons.load();
                // Preflight the inactive box too before publishing anything.
                for(const auto& box:current)if(box.visible) {
                    const auto* text=target->resolve(game_adapter::standard_dialogue_key(box.text_id));
                    if(!text)continue;
                    if(display_only)typeset_body(utf16(segment(expand(ram,*text,target->locale),box.segment)),body_size(reader.font_size));
                    else {
                        const auto source=story_record(ram,*target,box.text_id,body_base+box.slot*stride);
                        typeset_body(source.text,body_size(reader.font_size),source.stops);
                    }
                }
                state_probe::capture(ram,"locale-before",uint32_t(language_status.request));
                reader=std::move(next);current={};skip_owner=0;
                localization::activate(target);refresh(ram,false);
                state_probe::capture(ram,"locale-after",uint32_t(language_status.request));
                record("locale_changed",{{"locale",target->locale},{"request",language_status.request},
                    {"event",reader.event},{"history_entries",reader.history.size()}});
            }
        } catch(const std::exception& error) {
            localization::activate(previous_catalog);reader=previous_reader;current=previous_boxes;skip_owner=previous_skip_owner;
            language_status.error=error.what();
        }
        language_status.completed=language_status.request;
    }
}
// The reader takes this frame's keys. The log gets each press and release of
// fast-forward and each page the reader turns, with what was held.
void read_keys() {
    const uint16_t taps=tapped.exchange(0),buttons=uint16_t(raw_buttons.load()|(srw64_current_vi()-tapped_vi.load()<=8?taps:0)),directions=Reader::UP|Reader::DOWN|Reader::LEFT|Reader::RIGHT;
    if(buttons&directions&~bar_buttons)show_bar(bar_again_vis);
    bar_buttons=buttons;
    const bool was_fast=reader.fast,was_pending=reader.pending,was_skip=reader.skipping;
    const uint64_t was_event=reader.event;const size_t was_page=reader.page;
    reader.update(buttons,srw64_current_vi());
    if(was_skip && !reader.skipping && script_skip::active()) {
        script_skip::end();skip_owner=0;record("skip_cancelled");
    }
    const json state={{"event",reader.event},{"page",reader.page},{"pending",reader.pending},{"fast",reader.fast},
        {"automatic",reader.auto_read},{"skip",reader.skipping}};
    if(was_fast!=reader.fast)record("fast",state);
    if(reader.event && reader.event==was_event && (reader.page!=was_page || reader.pending!=was_pending))record("turn",state);
}
bool step(uint8_t* ram,recomp_context* ctx) {
    std::lock_guard lock(mutex);
#ifdef __SWITCH__
    PresentStage timing("dialogue_step_locked", 0);
#endif
    service_locale(ram);
    const auto font=settings::dialogue_font_size();
    if(reader.font_size!=font) {
        reader.font_size=font;
        if(!reader.layout.text.empty())
            reader.relayout(typeset_body(reader.layout.text,body_size(font),reader.stops,{reader.page_start()}));
        record("font",{{"size",font},{"pages",reader.layout.pages.size()}});
        show_bar(bar_again_vis);
    }
    refresh(ram,true);
    if(observe)return false;
    if(settings::owns_input() && reader.active) {
        const auto now=srw64_current_vi();reader.page_started+=now-reader.tick;reader.tick=now;
        auto_toggle=false;return true;
    }
    if(!reader.active) {
        auto_toggle=false;read_keys();return false;
    }
    const auto old_font=reader.font_size,old_speed=reader.speed;
    const bool was_history=reader.history_open,was_skip=reader.skipping,was_auto=reader.auto_read,was_fast=reader.fast;
    if(auto_toggle.exchange(false)) {
        reader.toggle_auto(srw64_current_vi());
        record("auto",{{"automatic",reader.auto_read},{"level",reader.speed}});
    }
    read_keys();
    // The original sounds 0xB7 for every A it takes in an A-wait box (modes 0/1, 8008D924), but
    // the As below follow its pages, not the player's: a record whose first page here reaches
    // past a <STOP> sounded again right after the last record's, unpressed, and a page turned
    // inside one of its pages was silent (a player, 0.4.8). One sound per press instead.
    if(reader.pressed_turn)
        for(unsigned i=0;i<2;++i)
            if(current[i].active && current[i].event==reader.event && byte(ram,body_base+i*stride+0x20E)<2) {
                auto call=*ctx;call.r4=0xB7;resident_func_8007E8A8(ram,&call);break;
            }
    if(reader.skipping && !was_skip) {
        if(reading_owner) {skip_owner=reading_owner;script_skip::start(skip_owner);record("skip_start",{{"owner",skip_owner}});}
        else {reader.skipping=false;record("skip_unavailable");}
    }
    if(old_font!=reader.font_size) {
        settings::set_dialogue_font_size(reader.font_size);
        // The current page keeps its first character; only what follows moves.
        reader.relayout(typeset_body(reader.layout.text,body_size(reader.font_size),reader.stops,{reader.page_start()}));
        record("font",{{"size",reader.font_size},{"pages",reader.layout.pages.size()}});
    }
    if(old_speed!=reader.speed)record("speed",{{"level",reader.speed},{"automatic",reader.auto_read}});
    // How the player reads changed: the bar says so for a while.
    if(old_font!=reader.font_size || old_speed!=reader.speed || was_history!=reader.history_open || was_skip!=reader.skipping ||
       was_auto!=reader.auto_read || was_fast!=reader.fast)show_bar(bar_again_vis);
    if(was_history!=reader.history_open)record("history",{{"open",reader.history_open},{"entries",reader.history.size()},
        {"buttons",raw_buttons.load()}});
    if(reader.history_open && !was_history) {
        // As the panel lays them out (dialogue_scene.cpp): a name line for each record
        // but a notice, its text, a gap.
        size_t lines=0;
        for(const auto& entry:reader.history)if(!entry.text.empty()) {
            const auto layout=typeset(entry.text,10,270,10000);
            lines+=entry.notice?1:2;
            for(const auto& page:layout.pages)lines+=page.lines.size();
        }
        reader.history_scroll_limit=lines>Reader::history_shown?lines-Reader::history_shown:0;
    }
    // The exact original routine owns STOP increments and completion status.
    // Only its local A trigger is substituted, then restored to avoid leakage:
    // once for each original page the reader reaches, once more for <END>.
    const auto confirm=reader.confirmation(srw64_current_vi());
    const bool advance=confirm!=Confirm::none;
    const auto saved=half(ram,0x15CAF0);
    const uint16_t mask=advance ? uint16_t(saved|Reader::A):uint16_t(saved&~Reader::A);
    std::memcpy(ram+(0x15CAF0^2),&mask,2);
    if(!reader.history_open) {
        // Timed text headers (modes 2/3) also wait for native reading pages.
        std::array<uint16_t,2> timers{};
        for(unsigned i=0;i<2;++i) {
            const auto p=body_base+i*stride;
            timers[i]=half(ram,p+0x210);
            if(current[i].active && byte(ram,p+0x20E)>=2) {
                uint16_t value=advance?0:std::max<uint16_t>(timers[i],2);std::memcpy(ram+((p+0x210)^2),&value,2);
            }
        }
        srw64_sound_effects_muted=true;srw64_original_dialogue_step(ram,ctx);srw64_sound_effects_muted=false;
        for(unsigned i=0;i<2;++i) {
            const auto p=body_base+i*stride;
            if(current[i].active && byte(ram,p+0x20E)>=2 && !advance)
                std::memcpy(ram+((p+0x210)^2),&timers[i],2);
        }
    }
    std::memcpy(ram+(0x15CAF0^2),&saved,2);
    if(confirm==Confirm::stop)record("guest_stop",{{"event",reader.event},{"segment",reader.guest},{"page",reader.page}});
    if(confirm==Confirm::end)record("guest_confirm",{{"event",reader.event},{"page",reader.page},{"skip",reader.skipping},
        {"stops",reader.stops.size()}});
    refresh(ram,true);
    return true;
}
void loaded(uint8_t*,unsigned slot) {
    std::lock_guard lock(mutex);
    if(slot<2) {
        if(reader.skipping && executing_owner && executing_owner!=skip_owner)cancel("script_owner_changed");
        loads[slot]=++generation;scripted[slot]=executing_owner!=0;if(executing_owner)reading_owner=executing_owner;
    }
}
void drawn(uint8_t* ram,uint32_t begin,uint32_t end) {
    std::lock_guard lock(mutex);
#ifdef __SWITCH__
    PresentStage timing("dialogue_drawn_locked", 0);
#endif
    if(!scene_supported || end<begin || end>0x800000)return;
    refresh(ram,false);
    auto frame=std::make_shared<Frame>();
    frame->vi=srw64_current_vi();frame->boxes=current;frame->font_size=reader.font_size;
    frame->catalog=localization::snapshot();
    frame->reading_event=reader.event;frame->advance=reader.advance_progress();
    frame->speed=reader.speed;frame->auto_read=reader.auto_read;frame->fast=reader.fast;
    frame->history_open=reader.history_open;frame->skipping=reader.skipping;frame->display_only=display_only;
    frame->pad_hints=input::pad_hints.load();frame->pad_family=input::pad_family.load();
    frame->bar_scale=settings::ui_scale(settings::ui_size());
    {
        const bool shown=std::any_of(current.begin(),current.end(),[](const Box& box){return box.visible && !box.layout.pages.empty();});
        if(shown && !bar_dialogue)show_bar(bar_first_vis);
        bar_dialogue=shown;
        const int pad=int(frame->pad_hints)<<8|frame->pad_family;
        if(bar_pad>=0 && pad!=bar_pad)show_bar(bar_again_vis);  // the hints change their icons
        bar_pad=pad;
        if(reader.fast || reader.skipping)show_bar(bar_again_vis);
        frame->bar_fade=bar_hidden.load()?0.0:settings::dialogue_hints_always()?1:
            std::clamp(double(int64_t(bar_until)-int64_t(frame->vi))/double(bar_fade_vis),0.0,1.0);
    }
    {
        // The hints name what the player bound (input_bindings.hpp); copied again only when that changes.
        static input::Bindings bindings=input::live_bindings().get();
        static uint64_t revision=input::live_bindings().revision();
        if(const auto now=input::live_bindings().revision();now!=revision){bindings=input::live_bindings().get();revision=now;}
        const text::PromptContext context{frame->pad_hints,text::PadFamily(frame->pad_family),&bindings,settings::key_display_name};
        frame->controls_text=text::expand_prompts(localization::catalog().ui(frame->pad_hints?"controls_pad":"controls"),context);
        frame->history_controls_text=text::expand_prompts(localization::catalog().ui(frame->pad_hints?"history_controls_pad":"history_controls"),context);
    }
    frame->history=reader.history;frame->history_offset=reader.history_offset;
    // A wipe or fade covers the game's own text with black lines; this frame's are read
    // after the transition task has drawn them, so the overlay goes black the same way.
    if(word(ram,transition_task)) {
        frame->cover.resize(240);
        bool any=false;
        for(uint32_t y=0;y<240;++y) {
            const uint32_t l=word(ram,transition_left+y*4),r=word(ram,transition_right+y*4);
            std::memcpy(&frame->cover[y].first,&l,4);std::memcpy(&frame->cover[y].second,&r,4);
            any|=frame->cover[y].second>frame->cover[y].first;
        }
        if(!any)frame->cover.clear();
    }
    drawings.publish(begin,end,frame);
}
}

nlohmann::json state() {
    std::lock_guard lock(mutex);
    if(!enabled)return nullptr;
    return state_snapshot();
}
bool reading() {
    std::lock_guard lock(mutex);
    return enabled && reader.active;
}
void set_hints_hidden(bool hidden){bar_hidden=hidden;}
bool hints_hidden(){return bar_hidden.load();}
ReadingControls reading_controls() {
    std::lock_guard lock(mutex);
    return {enabled && !observe && reader.active, reader.history_open, reader.skipping};
}
// The enabled packages' reading languages (mod_languages.hpp), each over its fallback's
// catalog until load_text() lays the text on; then the language the launcher could not
// choose (SRW64_LOCALE names a package's).
void register_languages() {
    const auto japanese=localization::find("ja");
    if(!japanese)return;
    auto found=mod_languages::collect(mods::installed(mods::game_version()),*japanese);
    std::vector<mod_languages::Language> added;
    for(auto& language:found.languages) {
        try {
            // Faces open by path: a package file's come out of it into the MOD cache first
            // (mods::local_file); a folder's are where they are.
            for(auto& path:language.text_fonts)path=mods::local_file(path);
            if(!language.title_font.empty())language.title_font=mods::local_file(language.title_font);
            // A face FreeType cannot open would fail every layout of the language: check
            // them here and leave the language out instead.
            for(const auto& path:language.text_fonts)text::FontSet({{path,0,0}});
            if(!language.title_font.empty())text::FontSet({{language.title_font,0,0}});
            // With the packages' name records on already: the default names (protagonists,
            // the unit) are taken from the registered catalogs before load_text() runs.
            auto catalog=localization::find(language.fallback)->as_locale(language.locale);
            if(const auto layers=found.layers.find(language.locale);layers!=found.layers.end())
                for(const auto& layer:layers->second)catalog=catalog->with_translations(layer.entries,"mod:"+layer.package);
            localization::add_locale(catalog,language.name,language.fallback);
            text::set_locale_fonts(language.locale,language.fallback,language.text_fonts,language.title_font);
            added.push_back(std::move(language));
        } catch(const std::exception& error) {
            found.problems.push_back(language.package+" dialogue/"+language.locale+"/: "+error.what());
            found.layers.erase(language.locale);
        }
    }
    found.languages=std::move(added);
    mod_languages::set(std::move(found));
    if(const char* wanted=std::getenv("SRW64_LOCALE"))
        if(const auto catalog=localization::find(wanted);catalog && localization::is_package(wanted))localization::activate(catalog);
}
void configure(const std::filesystem::path& directory) {
    const auto* document=dialogue_data::document();if(!document)return;
    const json& data=*document;
    localization::initialize(data,dialogue_data::tables());
    register_languages();
    base_catalogs=localization::registered();
    for(const auto& [locale,catalog]:localization::registered()) {
        localization::Scope scope(catalog);typeset(u"Aa 日本語 简体中文",13);
    }
    reader.font_size=data.at("config").at("font_size").get<unsigned>();
    if(reader.font_size<10 || reader.font_size>18)throw std::runtime_error("Native font size outside 10..18");
    settings::set_dialogue_font_size(reader.font_size,false);
    for(const auto& [key,value]:data.at("glyphs").items())glyphs.emplace(std::stoul(key),value.get<std::string>());
    {
        // The other way round, for the records of a story MOD's choices and objectives.
        auto codes=std::make_shared<std::map<std::string,uint16_t>>();
        for(const auto& [code,text]:glyphs)if(!text.empty() && !codes->count(text))codes->emplace(text,code);
        story_mod::glyph_of()=[codes](const std::string& c)->std::optional<uint16_t> {
            const auto found=codes->find(c);
            return found==codes->end()?std::nullopt:std::optional<uint16_t>(found->second);
        };
    }
    enabled=true;observe=data.at("config").value("mode","replace")=="observe";
    output=directory;srw64::open_run_log(log,directory/"dialogue-events.jsonl");
    {
        // The protagonists' and partners' defaults in every reading language.
        std::vector<std::string> locales;
        for(const auto& [locale,catalog]:base_catalogs)locales.push_back(locale);
        const auto unsplit=names::add_people(names::default_names(),locales,[](const std::string& locale,unsigned id) {
            const auto catalog=localization::find(locale);
            const auto* text=catalog?catalog->resolve(localization::TextKey::base(0,uint16_t(id))):nullptr;
            return text?*text:std::string();
        });
        for(const auto& locale:unsplit)record("default_names_unsplit",{{"locale",locale}});
    }
    if(const char* value=std::getenv("SRW64_DIALOGUE_TEXT"))text_bundled=value;
    if(const char* value=std::getenv("SRW64_DIALOGUE_OVERRIDES"))text_overrides=value;
    if(const auto* tables=dialogue_data::tables()) {
        // Prepared data (the PS Vita's, tools/release/vita/prepare_data.cpp): the dialogue
        // text files are already in the catalogs, their intro pages in the string tables.
        std::lock_guard lock(page_mutex);
        constexpr std::string_view intro="intro/";
        for(const auto& [name,table]:*tables)
            if(name.starts_with(intro))page_texts[name.substr(intro.size())]=*table;
        prepared_pages=page_texts;
    }
    { // Always load: player overrides also apply to prepared data without updates or MODs.
        const auto [entries,problems]=load_text();
        localization::activate(localization::find(localization::snapshot()->locale));
        if(problems)announce_text(entries,problems);
    }
    srw64_game_hooks.presentation_step=service_locale;
    srw64_game_hooks.dialogue_step=step;srw64_game_hooks.text_loaded=loaded;srw64_game_hooks.text_drawn=drawn;
    srw64_game_hooks.reset=[](uint8_t*) {std::lock_guard lock(mutex);cancel("dialogue_reset",true);};
    srw64_game_hooks.script_before=[](uint8_t* ram,uint32_t owner) {
        std::lock_guard lock(mutex);executing_owner=owner;
        if(reader.skipping && skip_owner==owner && half(ram,(owner&0x1FFFFFFF)+0x24)==0x80)cancel("script_ended");
        const bool pause=!observe && reader.history_open && reading_owner==owner;
        if(pause)executing_owner=0;
        return pause;
    };
    srw64_game_hooks.script_after=[](uint8_t* ram,uint32_t owner,uint16_t status) {
        std::lock_guard lock(mutex);executing_owner=0;
        if(const char* stop=script_skip::take_stop())cancel(stop);
        // An event ends two ways: 8009EFDC meeting FFFF clears vm+0x1C and sets +0x24 to 0x80;
        // the fetch 8009EED0 meeting it (after 8009F0E8 stepped over conditions) leaves +0x1C,
        // clears +0x24 and only sets the engine's status (+0x97C) to 0x80. 8009E180 then polls
        // no more, so a skip left on would hold the input on the map (a player, 2026-10-12).
        const bool ended=status==0x80 || !word(ram,(owner&0x1FFFFFFF)+0x1C) || half(ram,(owner&0x1FFFFFFF)+0x24)==0x80;
        if(ended && (reading_owner==owner || (reader.skipping && skip_owner==owner)))cancel("script_ended");
    };
    srw64_game_hooks.choice=[](uint8_t*) {std::lock_guard lock(mutex);cancel("choice");};
    // A page the short skip read without showing goes to the history in every language:
    // the name is the record the original's name panel shows, 0x111E + the header's
    // speaker digits (8008F648), which also covers the protagonists' fields.
    script_skip::state().skipped=[](const uint8_t* ram,uint16_t text_id,uint16_t speaker) {
        std::lock_guard lock(mutex);
        Entry entry;entry.event=++event_serial;entry.text_id=text_id;
        for(const auto& [locale,catalog]:localization::registered()) {
            entry.localized[locale]=story_record(ram,*catalog,text_id,body_base).text;
            entry.localized_speaker[locale]=utf16(record_text(ram,*catalog,table_window::pilot_name(speaker)));
        }
        const auto& locale=localization::catalog().locale;
        entry.text=entry.localized[locale];entry.speaker=entry.localized_speaker[locale];
        if(entry.text.empty())return;
        record("skipped",{{"text_id",text_id},{"speaker",speaker},{"name",utf8(entry.speaker)}});
        reader.skipped(std::move(entry));
    };
    srw64_game_hooks.refund=[](uint8_t* ram,uint16_t unit,uint32_t amount) {refund_notice(ram,unit,amount);};
    srw64_game_hooks.refitted=[](uint8_t* ram,uint16_t from,uint16_t to) {refitted_notice(ram,from,to);};
    record("configured",{{"mode",observe?"observe":"replace"},{"font_size",reader.font_size},
        {"locale",localization::catalog().locale},{"catalog",localization::catalog().revision}});
}
uint64_t request_locale(const std::string& locale) {
    std::lock_guard lock(mutex);
    if(!localization::find(locale))throw std::runtime_error("Requested locale is unavailable");
    language_status.locale=locale;language_status.error.clear();return ++language_status.request;
}
LocaleStatus locale_status(){std::lock_guard lock(mutex);return language_status;}
void request_reload(bool announce){if(!enabled)return;if(announce)reload_announce=true;reload_requested=true;}
uint16_t input(uint16_t buttons) {
    // The controller's triggers are the reader's alone (docs/design/steam-deck-controls.md):
    // R2 held reads as R + A, fast-forward, the same chord as E + Z (Reader::update: a press
    // turns one page, held it runs, let go reading is manual); with Menu as R + START, the
    // segment skip, which R2 letting go does not stop. An L2 press toggles automatic
    // reading. The game never sees either trigger. Keys bound to them (input_bindings.hpp)
    // count the same, so this reads the keyboard state, which holds the controller's too.
    const uint32_t pad=srw64_keyboard_state();
    static bool l2_before=false;
    if((pad&srw64::input::pad_l2) && !l2_before)auto_toggle=true;
    l2_before=pad&srw64::input::pad_l2;
    // The stick counts as the D-pad, as the original folds it in (original-controls.md), so
    // the auto speed and the history scroll take it too.
    uint16_t stick=0;
    if(pad&(1u<<16))stick|=Reader::UP;
    if(pad&(1u<<17))stick|=Reader::DOWN;
    if(pad&(1u<<18))stick|=Reader::LEFT;
    if(pad&(1u<<19))stick|=Reader::RIGHT;
    // The mouse's left button held after a page turn reads as R2 (mouse.hpp).
    const bool fast=(pad&srw64::input::pad_r2) || srw64::mouse::fast_forward();
    const uint16_t now=uint16_t(buttons|stick|(fast?(Reader::R|Reader::A):0));
    if(const uint16_t rising=uint16_t(now&~raw_buttons.load())) {tapped|=rising;tapped_vi=srw64_current_vi();}
    raw_buttons=now;
    consumed_hold &= buttons;
    if(owns_input || script_skip::active())consumed_hold |= buttons & (Reader::A|Reader::B|Reader::START|Reader::UP|Reader::DOWN|Reader::L|Reader::R|Reader::BIGGER|Reader::SMALLER);
    return buttons & ~consumed_hold;
}
void overlay_loaded(uint32_t rom) {
    if(!enabled)return;
    std::lock_guard lock(mutex);
    // World map and tactical map script dialogue; battle quotes (0x121560) use the
    // same boxes but are only redrawn, never read or paced by the native reader.
    overlay=rom;scene_supported=rom==0xA7EC0 || rom==0xAB160 || rom==0x121560;display_only=rom==0x121560;
    cancel("overlay_changed");drawings.clear();identities={};loads={};events={};scripted={};
}
std::shared_ptr<const Frame> take_frame(uint32_t start,uint32_t size,std::vector<uint8_t>& display,const uint8_t* ram) {
    if(!enabled)return {};
    std::lock_guard lock(mutex);
    if(start>0x800000 || size>0x800000-start)return {};
    std::shared_ptr<Frame> frame;
    if(auto drawing=drawings.take(start,size)) {
        frame=std::make_shared<Frame>(*drawing->frame);
        if(observe)return {};
        if(display.size()<start+size)display.resize(start+size);
        std::memcpy(display.data()+start,ram+start,size);
        bool font=false;std::array<unsigned,2> removed{};
        for(uint32_t p=drawing->begin;p+24<=drawing->end;p+=8) {
            const auto a=word(ram,p),b=word(ram,p+4);
            if((a>>24)==0xFD) {
                const auto texture=b&0x1FFFFFFF;
                font=texture>=8 && texture<0x800000 && game_adapter::dialogue_font_image(
                    a,word(ram,texture-8),word(ram,texture-4));
            }
            if((a>>24)!=0xE4 || !font)continue;
            const double x=((b>>12)&4095)/4.0,y=(b&4095)/4.0;
            for(auto& box:frame->boxes) {
                if(!box.visible || x<box.x-4 || x>box.x+177 || y<box.y-19 || y>box.y+32)continue;
                if((word(ram,p+8)>>24)!=0xE1 || (word(ram,p+16)>>24)!=0xF1)
                    throw std::runtime_error("Native dialogue glyph command shape differs");
                for(unsigned offset=0;offset<24;offset+=8) {
                    uint32_t nop=0xE0000000,zero=0;std::memcpy(display.data()+p+offset,&nop,4);
                    std::memcpy(display.data()+p+offset+4,&zero,4);
                }
                ++removed[box.slot];break;
            }
        }
        for(auto& box:frame->boxes)box.visible &= removed[box.slot]!=0;
    }
    return observe?nullptr:frame;
}
void queue_frame(uint64_t workload,std::shared_ptr<const Frame> frame) {
    if(!enabled)return;
    std::lock_guard lock(mutex);frames[workload]=std::move(frame);
    while(frames.size()>64)frames.erase(frames.begin());
}
std::shared_ptr<const Frame> presented_frame(uint64_t workload) {
#ifdef __SWITCH__
    std::unique_lock lock(mutex, std::defer_lock);
    {
        PresentStage timing("frame_lock", workload);
        lock.lock();
    }
#else
    std::lock_guard lock(mutex);
#endif
    auto it=frames.find(workload);return it==frames.end()?nullptr:it->second;
}
}

namespace srw64::dialogue {
// 明鏡止水, Domon's skill: the original names it with record 241, the song of that name
// (the map's pilot window's skill column; the status pages' 800A4BB8 check),
// and song titles stay Japanese in every language. Record 320, scene 39's title, is the
// same four characters with a translation (2026-12-04, an English player's screenshot).
// Read as a record, not as the chapter title, which a campaign may rename.
constexpr uint16_t meikyo_song=241,meikyo_words=320;
constexpr uint32_t game_mode=0x0015DA02,title_mode=7;
std::string meikyo_shisui(const uint8_t* ram){return record_text(ram,localization::catalog(),meikyo_words);}
std::string label_text(const uint8_t* ram,uint32_t label) {
    if(!enabled)return {};
    // As speaker_name, but a label may run past its 20 glyphs into the next slot:
    // the original fetcher does not check the length.
    label&=0x1FFFFFFF;
    const auto shown=decode(ram,label+12,64);
    const uint16_t id=half(ram,label);
    if(const auto* slot=entered_name(id))return shown_name(shown,*slot,localization::catalog().locale);
    // The host's own row in the map's blank-tile menu and the intermission menu (title_row.hpp).
    if(id==title_row::record)return localization::catalog().ui("title_return_open");
    // Record 0 is what the caller printed (numbers, sprintf), but also a name: 平原, the
    // terrain window's Plains. That one is translated when the label still shows it.
    const auto japanese=localization::find("ja");
    if(!japanese || guest_record_text(ram,*japanese,id)!=shown)return shown;
    // The song itself is named only on the title's music pages.
    if(id==meikyo_song && byte(ram,game_mode)!=title_mode)return meikyo_shisui(ram);
    return record_text(ram,localization::catalog(),id);
}
bool name_label(const uint8_t* ram,uint32_t label) {
    if(!enabled)return false;
    const uint16_t id=half(ram,label&0x1FFFFFFF);
    if(entered_name(id))return true;
    // A record a MOD names in the reading language (a weapon's menu name by its plain one),
    // or a weapon's menu name whose markers a number MOD changed (mod_data.hpp).
    const auto& locale=localization::catalog().locale;
    const bool menu=id>=mod_names::text_weapon_menu && id<mod_names::text_weapon_menu+mod_names::weapon_count;
    if(menu && mod_data::kind_change(uint16_t(id-mod_names::text_weapon_menu)))return true;
    const uint16_t plain=menu?uint16_t(id-mod_names::text_weapon_menu+mod_names::text_weapon):id;
    return mod_names::record(locale,id) || mod_names::record(locale,plain);
}
std::string glyph_text(const uint8_t* ram,uint32_t address,size_t limit) {
    return enabled?decode(ram,address&0x1FFFFFFF,limit):std::string();
}
std::string glyph_string(uint16_t code){return enabled?glyph(code):std::string();}
std::string body_page(const uint8_t* ram,uint32_t body) {
    if(!enabled)return {};
    body&=0x1FFFFFFF;
    const unsigned page=byte(ram,body+0x214) && byte(ram,body+0x215)?byte(ram,body+0x215):0;
    const auto shown=segment(decode(ram,body+12,256),page);
    const uint16_t id=half(ram,body);
    // A story MOD's choice or objective (0xC800 up): its own text in the reading language.
    if(id>=story_mod::text_first)
        if(const auto line=story_mod::line(id,localization::catalog().locale))return segment(*line,page);
    const auto japanese=localization::find("ja");
    if(!id || !japanese || segment(guest_record_text(ram,*japanese,id),page)!=shown)return shown;
    const auto translated=segment(record_text(ram,localization::catalog(),id),page);
    return translated.empty()?shown:translated;
}
bool reader_owns(unsigned label_slot,double x,double y) {
    std::lock_guard lock(mutex);
    for(const auto& box:current) {
        if(!box.visible)continue;
        if(label_slot==box.slot)return true;
        // take_frame's box area: speaker row above, text area below.
        if(x>=box.x-4 && x<=box.x+177 && y>=box.y-19 && y<=box.y+32)return true;
    }
    return false;
}
bool reader_configured(){return enabled;}
void (*battle_quote_opened)(unsigned record){};
std::filesystem::path text_overrides_dir(){return text_overrides;}
nlohmann::json text_summary(){std::lock_guard lock(page_mutex);return last_text_summary;}
std::string page_text(const std::string& locale,unsigned resource) {
    std::lock_guard lock(page_mutex);
    const auto language=page_texts.find(locale);
    if(language==page_texts.end())return {};
    const auto found=language->second.find("intro:"+std::to_string(resource));
    return found==language->second.end()?std::string():found->second;
}
std::string ui_text(const uint8_t* ram,uint16_t id) {
    // Chapter titles are record 281 + scene everywhere (title card, intermission,
    // save list); a campaign's stage names the scene it borrows.
    if(id>=281 && id<281+256)
        if(auto title=campaign::title(id-281u,localization::snapshot()->locale))return *title;
    auto text=record_text(ram,localization::catalog(),id);
    return text.empty() && !localization::catalog().resolve(localization::TextKey::base(0,id))?std::to_string(id):text;
}
}

namespace srw64::campaign {
std::string notice(const std::string& key,uint32_t scene) {
    return dialogue::filled(localization::catalog().ui(key),"{n}",std::to_string(scene));
}
}
