#pragma once
#include "native_name_entry.hpp"
#include "randomizer.hpp"
#include <chrono>
#include <RmlUi/Core.h>
#include <SDL.h>
#include <functional>
#include <map>

namespace srw64::ui {
std::string utf8(const std::u16string& value);
std::u16string utf16(const std::string& value);
struct NameActions {
    std::function<void(uint64_t,unsigned)> select, choose;
    std::function<void(uint64_t,bool)> review;
    // An image file as an RmlUi resource, resampled for the given width in dp; "" while
    // the file is still being read (the page asks again every frame until it has it).
    std::function<std::string(const std::string&,int)> image;
    // Shrinks the page's one-line texts marked 'fit' that run past their box (frontend.cpp fit_lines).
    std::function<void(Rml::ElementDocument*)> fit;
    // Breaks an element's text into lines that fit it: RmlUi breaks only at spaces (text_wrap.hpp).
    std::function<void(Rml::Element*,const std::string&)> wrap;
    // The randomizer (randomizer.hpp): what a package offers, if one does, and the player's
    // choices when the story starts. With an offer the review leads to a third page.
    std::function<std::optional<randomizer::Options>()> random_offer;
    std::function<void(const std::optional<randomizer::Options>&)> random_choose;
    // Whether the touch controls are drawn over the page (touch_pad.hpp).
    std::function<bool()> touch;
};
// The protagonist selection and the review of both names (docs/native/native-name-entry.md).
// Consumes an immutable Request whose names are already in the reading language, and
// semantic actions. No RDRAM, original engine functions, settings, or game advancement.
class NamePage final : public Rml::EventListener {
    Rml::Context& context;
    NameActions actions;
    Rml::ElementDocument* document{};
    names::Request request;
    std::map<std::string,std::string> labels;
    std::string locale;
    int page_w{},page_h{};   // the page's room in dp; the layout is sized to it
    float area_x{},area_y{},area_w{},area_h{};   // that room in screen pixels (set_area)
    int inset_x{},inset_y{};
    bool waiting{}, hd{}, art_changed{};
    struct Picture { std::string id, path; int width; std::string style; };
    std::vector<Picture> pictures;   // the pictures still being read, by their holders' ids
    std::optional<randomizer::Options> random;   // the page's choices, for one visit of the pages
    bool random_page{},visited{};
    unsigned random_row{};                       // stats, spirits, skills, the die, start
    std::chrono::steady_clock::time_point rolling_until{},rolling_next{};   // the die still tumbling
    std::chrono::steady_clock::time_point random_opened{};   // a double press of the review's button ends here
    void roll();
    void show_seed(uint32_t value);
    void tumble();
    std::string random_body(float margin) const;
    void refresh_random();
    bool random_key(int key);
    bool just_opened() const;
    void random_action(const std::string& what);
    void build();
    std::string label(const std::string& key) const;
    void advance();
public:
    NamePage(Rml::Context& context, NameActions actions);
    ~NamePage();
    void set_hd(bool value) { if(hd!=value){hd=value;art_changed=true;} }
    // The pages' room in screen pixels (frontend.cpp page_area: the 4:3 picture, or the window).
    void set_area(float x, float y, float w, float h) { area_x=x; area_y=y; area_w=w; area_h=h; }
    void sync(const names::Request& next, const std::map<std::string,std::string>& next_labels, const std::string& next_locale);
    void ProcessEvent(Rml::Event& event) override;
    bool event(SDL_Event& event);
    void action(const std::string& id);
    Rml::ElementDocument* view() const { return document; }
    bool pending() const { return waiting; }
};
}
