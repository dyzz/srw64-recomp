// MOD music and battle voices (src/host/music.hpp, docs/design/audio-mods.md): music.json and
// voice.json, which package's file wins for a song or a quote, and how a decoded track is
// mixed into the game's audio.
#include "music.hpp"
#include "voice_wait.hpp"
#include "battle_impact.hpp"
#include <cstdio>
#include <map>
#include <fstream>

using namespace srw64;
using json=nlohmann::json;

static int failures=0;
static void check(bool ok,const std::string& what){if(!ok){std::fprintf(stderr,"FAIL %s\n",what.c_str());++failures;}}

static void touch(const std::filesystem::path& path,const std::string& text="x") {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path,std::ios::binary)<<text;
}
static mods::Package package(const std::filesystem::path& folder,bool active=true) {
    mods::Package p;p.folder=folder;p.active=active;
    mods::Manifest m;m.id=folder.filename().string();p.manifest=m;
    return p;
}
// A track of `frames` frames: left = index, right = -index.
static std::shared_ptr<music::Pcm> ramp(unsigned frames,unsigned rate=44100) {
    auto pcm=std::make_shared<music::Pcm>();pcm->rate=rate;
    for(unsigned i=0;i<frames;++i){pcm->samples.push_back(int16_t(i));pcm->samples.push_back(int16_t(-int(i)));}
    return pcm;
}

int main(int argc,char** argv) {
    // music.json.
    {
        const auto s=music::settings(json::parse(R"({"schema":"srw64.music.v1","tracks":{
            "7":{"loop":[100,2000],"gain":-6,"title":{"en":"Main"}},"38":{"loop":false},"x":{},"9":{"loop":[5,5]}}})"));
        check(s.size()==3 && s.at(7).loop==std::pair<uint64_t,uint64_t>{100,2000} && s.at(7).gain_db==-6 && s.at(7).title["en"]=="Main","a track's settings");
        check(s.at(38).once==true && !s.at(9).loop,"loop false plays once; an empty loop is ignored");
        check(s.at(7).once==false && !s.at(9).once,"a section to loop loops (the jingle's too); an ignored one leaves the default");
        check(music::settings(json::parse(R"({"schema":"other","tracks":{"7":{}}})")).empty(),"another schema reads nothing");
    }
    // Which file wins: the package higher in the list (later), active ones only.
    {
        namespace fs=std::filesystem;
        const fs::path root=argc>1?fs::path(argv[1]):fs::temp_directory_path()/"srw64-music-test";
        fs::remove_all(root);
        touch(root/"low"/"audio"/"music"/"7.ogg");touch(root/"low"/"audio"/"music"/"12.ogg");touch(root/"low"/"audio"/"music"/"intro.ogg");
        touch(root/"low"/"audio"/"music"/"300.ogg");touch(root/"low"/"audio"/"music"/"13.mp3");
        touch(root/"high"/"audio"/"music"/"7.OGG");
        touch(root/"high"/"audio"/"music.json",R"({"schema":"srw64.music.v1","tracks":{"7":{"title":"New main","loop":[1,9]}}})");
        touch(root/"off"/"audio"/"music"/"12.ogg");
        // A name that is not a number is a package's own song (intro, theme, a-side, b-side),
        // numbered from 128 in the packages' order, then the names'; capitals are no name.
        touch(root/"low"/"audio"/"music"/"theme.ogg");
        touch(root/"high"/"audio"/"music"/"b-side.ogg");touch(root/"high"/"audio"/"music"/"a-side.ogg");touch(root/"high"/"audio"/"music"/"Upper.ogg");
        touch(root/"off"/"audio"/"music"/"gone.ogg");
        touch(root/"high"/"audio"/"music.json",R"({"schema":"srw64.music.v1","tracks":{"7":{"title":"New main","loop":[1,9]},"@a-side":{"gain":-3},"@none":{"gain":-1}}})");
        const std::vector<srw64::mods::Package> all{package(root/"low"),package(root/"high"),package(root/"off",false)};
        const auto names=music::named_songs(all);
        check(names.size()==4 && names.at("low@intro")==128 && names.at("low@theme")==129 && names.at("high@a-side")==130 && names.at("high@b-side")==131,
              "named songs: 128 up, bottom package first, names in order; turned-off packages and capitals left out");
        const auto table=music::collect(all);
        check(table.size()==6,"two numbered songs and four named: other formats, numbers past 255 and turned-off packages are left out");
        check(table.at(7).package=="high" && table.at(7).title=="New main" && table.at(7).loop==std::pair<uint64_t,uint64_t>{1,9},"the higher package wins, with its settings");
        check(table.at(12).package=="low","a song only one package has");
        check(table.at(130).package=="high" && table.at(130).gain_db==-3 && table.at(130).file.filename()=="a-side.ogg","a named song's file and its settings by @name");
        const auto own=music::named_in(names,"high");
        check(own("@a-side")==130 && own("low@theme")==129 && !own("@theme") && !own("a-side"),"@name is the package's own, other@name another's");
        fs::remove_all(root);
    }
    // Who fights to which song: music.json "battle", the higher package winning per entry,
    // looked up by the ROM address 801E07C4 reads.
    {
        const auto b=music::battle_settings(json::parse(R"({"schema":"srw64.music.v1","battle":{
            "pilot":{"36":7,"999":3,"4":0,"x":2,"70":"7"},"unit":{"50":12,"362":4}}})"));
        check(b.pilot.size()==1 && b.pilot.at(36)==7,"pilots: out of range, song 0, bad keys and strings are left out");
        check(b.unit.size()==2 && b.unit.at(50)==12 && b.unit.at(362)==4,"units, the last one included");
        // A package's new unit by name (mod_ids.hpp gives its number); a name for a pilot is left out.
        const auto named=music::battle_settings(json::parse(R"({"schema":"srw64.music.v1","battle":{
            "pilot":{"@final":3},"unit":{"@final":21,"@gone":5}}})"),[](const std::string& key)->std::optional<unsigned>{
                return key=="@final"?std::optional<unsigned>(995):std::nullopt;});
        check(named.pilot.empty() && named.unit.size()==1 && named.unit.at(995)==21,"a new unit's song by its name");
        check(music::battle_song(named,table_window::base(table_window::unit_songs)+2*995)==21,"its entry in the window's unit table");
        // A new character by name, and a package's own song by name.
        const auto mine=music::battle_settings(json::parse(R"({"schema":"srw64.music.v1","battle":{
            "pilot":{"@kai":"@theme","@gone":5,"36":"@nothing"},"unit":{"@final":"@theme"}}})"),
            [](const std::string& key)->std::optional<unsigned>{return key=="@final"?std::optional<unsigned>(995):std::nullopt;},
            [](const std::string& key)->std::optional<unsigned>{return key=="@kai"?std::optional<unsigned>(434):std::nullopt;},
            [](const std::string& key)->std::optional<int>{return key=="@theme"?std::optional<int>(128):std::nullopt;});
        check(mine.pilot.size()==1 && mine.pilot.at(434)==128 && mine.unit.at(995)==128,"a new character's and unit's own song; unknown names left out");
        check(music::battle_song(mine,table_window::base(table_window::pilot_songs)+2*434)==128,"its entry in the window's pilot table");
        namespace fs=std::filesystem;
        const fs::path root=(argc>1?fs::path(argv[1]):fs::temp_directory_path()/"srw64-music-test")/"battle";
        fs::remove_all(root);
        touch(root/"low"/"audio"/"music.json",R"({"schema":"srw64.music.v1","battle":{"pilot":{"36":7,"4":5}}})");
        touch(root/"high"/"audio"/"music.json",R"({"schema":"srw64.music.v1","battle":{"pilot":{"36":9},"unit":{"97":20}}})");
        touch(root/"off"/"audio"/"music.json",R"({"schema":"srw64.music.v1","battle":{"pilot":{"4":1}}})");
        const auto songs=music::collect_battle({package(root/"low"),package(root/"high"),package(root/"off",false)});
        check(songs.pilot.at(36)==9 && songs.pilot.at(4)==5 && songs.unit.at(97)==20,"the higher package wins per pilot; a turned-off package counts for nothing");
        check(music::battle_song(songs,music::pilot_songs+2*36)==9,"Amuro's entry in the pilot table");
        check(music::battle_song(songs,music::unit_songs+2*97)==20,"the Zaku II's entry in the unit table");
        check(!music::battle_song(songs,music::pilot_songs+2*37) && !music::battle_song(songs,music::pilot_songs+2*36+1)
              && !music::battle_song(songs,music::unit_songs+2*music::unit_count),"no entry, an odd address or past the table: the original's song");
        fs::remove_all(root);
    }
    // Mixing at the track's own rate: the samples arrive as they are, added to the game's.
    {
        music::Voice v;v.pcm=ramp(1000);
        std::vector<int16_t> out(2*4,10);
        check(music::mix(v,out.data(),4,44100,false),"mixing goes on");
        check(out[0]==10 && out[2]==11 && out[3]==9 && out[6]==13 && out[7]==7,"added to the game's samples");
        check(v.position==4,"the position moves a frame per frame");
    }
    // Resampling: a 22050 Hz track into 44100 Hz output moves half a frame per frame.
    {
        music::Voice v;v.pcm=ramp(100,22050);
        std::vector<int16_t> out(2*3,0);
        music::mix(v,out.data(),3,44100,false);
        check(out[0]==0 && out[2]==0 && out[4]==1,"halfway samples interpolate (0, 0.5, 1)");
        check(v.position==1.5,"half a frame per output frame");
    }
    // Looping: the whole track, then a loop range.
    {
        music::Voice v;v.pcm=ramp(4);v.position=3;
        std::vector<int16_t> out(2*2,0);
        music::mix(v,out.data(),2,44100,false);
        check(out[2]==0 && !v.finished,"after the last frame the track starts again");
        music::Voice r;r.pcm=ramp(10);r.loop_start=2;r.loop_end=6;r.position=5;
        std::vector<int16_t> o2(2*2,0);
        music::mix(r,o2.data(),2,44100,false);
        check(o2[0]==5 && o2[2]==2,"a loop range jumps back to its start");
    }
    // Once: the jingle ends and says so.
    {
        music::Voice v;v.pcm=ramp(3);v.once=true;
        std::vector<int16_t> out(2*5,0);
        check(!music::mix(v,out.data(),5,44100,false) && v.finished,"a track played once ends");
        check(out[4]==2 && out[6]==0,"nothing after its end");
    }
    // Fading, gain, mono and clamping.
    {
        music::Voice v;v.pcm=ramp(100);v.position=50;v.fade_total=v.fade_left=2;
        std::vector<int16_t> out(2*3,0);
        check(!music::mix(v,out.data(),3,44100,false) && v.finished,"a fade ends the track");
        check(out[0]==50 && out[2]==25 && out[4]==0,"the fade ramps down");
        check(std::abs(music::gain_of(-6.0206)-0.5)<1e-4 && music::gain_of(0)==1,"-6 dB is half");
        music::Voice g;g.pcm=ramp(100);g.position=40;g.gain=0.5;
        std::vector<int16_t> o2(2,0);
        music::mix(g,o2.data(),1,44100,false);
        check(o2[0]==20,"the gain scales the track");
        music::Voice m;m.pcm=ramp(100);m.position=10;
        std::vector<int16_t> o3(2,0);
        music::mix(m,o3.data(),1,44100,true);
        check(o3[0]==0 && o3[1]==0,"mono averages the channels");
        auto loud=std::make_shared<music::Pcm>();loud->samples={30000,-30000,30000,-30000};
        music::Voice c;c.pcm=loud;
        std::vector<int16_t> o4={10000,-10000};
        music::mix(c,o4.data(),1,44100,false);
        check(o4[0]==32767 && o4[1]==-32768,"clamped, not wrapped");
    }
    // Still decoding: silence, the place kept.
    {
        music::Voice v;
        std::vector<int16_t> out(2,7);
        check(music::mix(v,out.data(),1,44100,false) && out[0]==7 && v.position==0,"silence while decoding");
    }
    // Battle voices: voice.json, which package's line wins for a quote record.
    {
        const auto v=music::voice_settings(json::parse(R"({"schema":"srw64.voice.v1","gain":-4.5,"delay":250})"));
        check(v.gain_db==-4.5 && v.delay_ms==250,"voice.json");
        const auto bad=music::voice_settings(json::parse(R"({"schema":"srw64.voice.v1","gain":40,"delay":-5})"));
        check(bad.gain_db==0 && bad.delay_ms==0,"out of range is ignored");
        check(music::voice_settings(json::parse(R"({"gain":-3})")).gain_db==0,"no schema reads nothing");
        namespace fs=std::filesystem;
        const fs::path root=(argc>1?fs::path(argv[1]):fs::temp_directory_path()/"srw64-music-test")/"voice";
        fs::remove_all(root);
        const auto battle=[&](const char* p,const char* f){touch(root/p/"audio"/"voice"/"battle"/f);};
        battle("low","5799.ogg");battle("low","17346.ogg");battle("low","5798.ogg");battle("low","17347.ogg");
        battle("low","05813.ogg");battle("low","6000.mp3");battle("low","9000.ogg");
        battle("high","9000.OGG");
        touch(root/"high"/"audio"/"voice.json",R"({"schema":"srw64.voice.v1","gain":-6,"delay":100})");
        touch(root/"high"/"audio"/"voice"/"story"/"100.ogg");
        battle("off","5799.ogg");
        // A package's lines in its package file (read in place: its Files, here in memory), under
        // the same rules as a folder's.
        {
            struct Memory:mods::Files {
                std::vector<std::string> names;
                const std::vector<std::string>& all() const override {return names;}
                std::optional<std::vector<unsigned char>> read(const std::string& path) const override {
                    if(!exists(path))return std::nullopt;
                    return std::vector<unsigned char>(path.begin(),path.end());
                }
                fs::path where() const override {return "/mods/packed.srw64mod";}
            };
            auto memory=std::make_shared<Memory>();
            memory->names={"audio/voice/battle/05813.ogg","audio/voice/battle/9000.ogg","audio/voice/battle/9001.ogg","audio/voice/story/9003.ogg","mod.json"};
            auto in_file=package(root/"packed");in_file.files=memory;
            const auto mixed=music::collect_voices({package(root/"low"),in_file});
            check(mixed.at(9000).package=="packed" && mixed.at(9000).path=="audio/voice/battle/9000.ogg" && mixed.at(9000).file=="/mods/packed.srw64mod/audio/voice/battle/9000.ogg",
                  "a package file on top wins over a folder below");
            check(mixed.at(9001).files==memory && mixed.at(9001).files->read(mixed.at(9001).path),"its line read from its files");
            check(!mixed.contains(5813) && !mixed.contains(9003),"the same names as a folder, battle lines only");
            const auto flipped=music::collect_voices({in_file,package(root/"low")});
            check(flipped.at(9000).package=="low" && flipped.at(9000).file==root/"low"/"audio/voice/battle/9000.ogg","a folder on top wins over a package file below");
            auto off=in_file;off.active=false;
            const auto fallen=music::collect_voices({package(root/"low"),off});
            check(fallen.at(9000).package=="low" && !fallen.contains(9001),"a package turned off falls back");
        }
        const auto lines=music::collect_voices({package(root/"low"),package(root/"high"),package(root/"off",false)});
        check(lines.size()==3 && lines.contains(5799) && lines.contains(17346) && lines.contains(9000),"quote records 5799-17346 only, Ogg, no leading zero");
        check(lines.at(9000).package=="high" && lines.at(9000).gain_db==-6 && lines.at(9000).delay_ms==100,"the higher package wins, with its voice.json");
        check(lines.at(5799).package=="low" && lines.at(5799).delay_ms==0,"the turned-off package is left out");
        fs::remove_all(root);
    }
    // A line's delay: silence while it decodes, then the delay, then the line from its start.
    {
        music::Voice v;v.once=true;v.delay=3;
        std::vector<int16_t> out(4,0);
        check(music::mix(v,out.data(),2,44100,false) && v.delay==3 && out[0]==0,"the delay waits for the decode");
        v.pcm=ramp(10);
        std::vector<int16_t> o2(8,0);
        music::mix(v,o2.data(),4,44100,false);
        check(v.delay==0 && o2[0]==0 && o2[2]==0 && o2[4]==0 && o2[6]==0,"then the delay");
        std::vector<int16_t> o3(8,0);
        music::mix(v,o3.data(),4,44100,false);
        check(o3[0]==1 && o3[2]==2 && o3[4]==3 && o3[6]==4,"then the line from its first frame (frame 0 came in the block before)");
        music::Voice w;w.once=true;w.pcm=ramp(2);
        std::vector<int16_t> o4(8,0);
        check(!music::mix(w,o4.data(),4,44100,false) && w.finished,"a line ends once");
    }
    // Faster speech at the same pitch (stretch): the length follows the factor, a tone keeps
    // its frequency and loudness, and below 1.01 the input comes back unchanged.
    {
        const auto tone=[](unsigned rate,double seconds,double hz){
            auto p=std::make_shared<music::Pcm>();p->rate=rate;
            const size_t n=size_t(rate*seconds);p->samples.resize(2*n);
            for(size_t i=0;i<n;++i){const auto v=int16_t(12000*std::sin(2*M_PI*hz*i/rate));p->samples[2*i]=p->samples[2*i+1]=v;}
            return p;
        };
        const auto crossings=[](const music::Pcm& p){size_t c=0;for(size_t i=1;i<p.frames();++i)if((p.samples[2*i]>=0)!=(p.samples[2*(i-1)]>=0))++c;return c;};
        const auto rms=[](const music::Pcm& p){double a=0;for(size_t i=0;i<p.frames();++i)a+=double(p.samples[2*i])*p.samples[2*i];return std::sqrt(a/p.frames());};
        const auto in=tone(22050,2.0,220);
        for(double f:{1.75,2.0}) {
            const auto out=music::stretch(*in,f);
            const double length=double(out->frames())/in->frames();
            check(std::abs(length*f-1)<0.02,"stretched length follows the factor");
            // The tone's zero crossings a second (2 x 220) stay, so the pitch does.
            const double hz_in=double(crossings(*in))/2/2.0,hz_out=double(crossings(*out))/2/(2.0/f);
            check(std::abs(hz_out-hz_in)<hz_in*0.03,"stretched speech keeps its pitch");
            check(std::abs(rms(*out)/rms(*in)-1)<0.15,"stretched speech keeps its loudness");
            check(out->rate==in->rate,"stretched rate");
        }
        check(music::stretch(*in,1.0)->samples==in->samples,"1x comes back as is");
        const auto tiny=tone(22050,0.05,220);
        check(music::stretch(*tiny,2.0)->samples==tiny->samples,"too short to stretch comes back as is");
    }
    {   // A quote's box waits for its voice (voice_wait.hpp).
        namespace vw=srw64::voice_wait;
        const vw::Box last{1,2,0,0,0,7018};
        check(vw::timed_last(last),"a timed box at its end closes this frame");
        check(vw::timed_last({1,3,0,2,2,7018}),"a chained one at its last segment loads the next record this frame");
        check(!vw::timed_last({1,2,0,2,1,7018}),"a segment before the last turns the page: not held");
        check(vw::timed_last({1,2,5,0,0,7018}),"a timed box can start its voice before the motion");
        check(!vw::timed_last({1,0,0,0,0,7018}) && !vw::timed_last({2,2,0,0,0,7018}),"a story box and a box not shown are left alone");
        const vw::Box window{1,2,30,0,0,7018};
        vw::Wait lead;
        check(vw::hold(lead,window,3.0,false,false),"play the two excess seconds before a one-second window");
        check(!vw::hold(lead,window,1.0,false,false),"resume when speech fits the original window");
        check(!vw::hold(lead,window,0.5,false,false),"a short line adds no wait");
        check(vw::hold(lead,window,std::nullopt,false,false),"await the decoder before spending the window");
        music::Voice line;
        auto pcm=std::make_shared<music::Pcm>();
        pcm->rate=22050;pcm->samples.resize(2*pcm->rate*2);
        line.pcm=pcm;line.position=22050;line.delay=24000;
        check(std::abs(*music::remaining(line,48000)-1.5)<0.001,"remaining speech uses both sample rates");
        vw::Wait w;
        check(vw::hold(w,last,1.0,false,false),"held while its line is spoken");
        check(!vw::hold(w,last,0.0,false,false),"let go once the line has ended");
        check(!vw::hold(w,last,1.0,true,false),"not while hurried");
        vw::Wait capped;unsigned held=0;
        while(vw::hold(capped,last,1.0,false,false) && held<1000)++held;
        check(held==vw::limit,"at most the limit for one line");
        check(vw::hold(capped,{1,2,0,0,0,7028},1.0,false,false),"the next line has its own limit");
        vw::Wait pressed;
        check(vw::hold(pressed,last,1.0,false,false) && !vw::hold(pressed,last,1.0,false,true) && !vw::hold(pressed,last,1.0,false,false),"A lets the line go, for good");
        check(vw::hold(pressed,{1,2,0,0,0,7028},1.0,false,false),"the next line waits again");
    }
    {   // Each segment ends at its share of the line (voice_wait.hpp, §12.4).
        namespace vw=srw64::voice_wait;
        check(vw::spoken("\u3042") && vw::spoken("\u30FC") && vw::spoken("\u5263") && vw::spoken("A"),"kana, the long vowel, kanji and letters are spoken");
        check(!vw::spoken("\u3001") && !vw::spoken("\uFF01") && !vw::spoken("\u2026") && !vw::spoken("\u3000") && !vw::spoken("\u300C") && !vw::spoken("\u30FB"),"punctuation and spaces are not");
        check(!vw::spoken("\u30140041\u3015") && vw::spoken(""),"an icon without a glyph is not; with no glyph table every code is");
        const std::map<uint16_t,std::string> names{{1,"\u3042"},{2,"\u3044"},{3,"\u3001"},{4,"\uFF01"}};
        const auto glyph=[&](uint16_t c){auto i=names.find(c);return i==names.end()?std::string():i->second;};
        const auto w=vw::weights({1,2,3,1,0xFFFE,1,0xFFFD,2,4,0xFFFD,4,0xFFFD,1,0xFFFF,1,1},glyph);
        check((w==std::vector<unsigned>{4,1,0,1}),"spoken characters per segment, up to the end of the text");
        const vw::Box second{1,2,32,3,1,3946};
        check(std::abs(vw::after(second,6.0,w)-1.0)<1e-9,"the later segments' share of the line");
        check(std::abs(vw::after({1,2,32,3,0,3946},6.0,w)-2.0)<1e-9,"from the first segment");
        check(vw::after({1,2,32,3,3,3946},6.0,w)==0 && vw::after({1,2,32,0,0,3946},6.0,{})==0,"the last segment and a single one end with the line");
        check(std::abs(vw::after(second,8.0,{0,0,0,0})-4.0)<1e-9 && std::abs(vw::after(second,8.0,{1,2})-4.0)<1e-9,"nothing spoken or segments that do not match: equal shares");
        // A box of `n` segments of 32 frames (8008D748: count down, turn below zero) and a
        // line of `length` seconds with `w` spoken characters: each segment's page turn, in
        // logic frames, and the frames held. The original's frames run in full either way.
        struct Run {std::vector<unsigned> turns;unsigned frames{},held{},original{};};
        const auto run=[](double length,std::vector<unsigned> w,bool per_segment,bool hurried=false,int press_at=-1) {
            Run r;vw::Wait wait;
            vw::Box b{1,2,32,uint8_t(w.size()-1),0,3946};
            for(unsigned f=0;f<5000;++f) {
                const double seconds=std::max(0.0,length-f/30.0);
                const double later=per_segment?vw::after(b,length,w):0;
                const bool counted=per_segment || vw::timed_last(b);
                if(counted && vw::hold(wait,b,seconds,hurried,int(f)==press_at,later)){++r.held;continue;}
                ++r.original;
                if(--b.timer>=0)continue;
                r.turns.push_back(f+1);
                if(b.segment==b.segments){r.frames=f+1;return r;}
                ++b.segment;b.timer=32;
            }
            return r;
        };
        // Issue #36: five segments, 10.5 s. Before, all of it waited in the last segment.
        const std::vector<unsigned> five{6,4,8,5,7};
        const auto before=run(10.5,five,false),now=run(10.5,five,true);
        check(now.frames==before.frames && now.held==before.held && now.original==before.original && now.original==5*33,"the same total and the same original frames");
        check(before.turns[3]==4*33,"before: the first four segments turned on the original clock");
        bool matched=true;double shared=0;
        for(unsigned k=0;k<5;++k){shared+=five[k];matched&=std::abs(now.turns[k]/30.0-10.5*shared/30)<=3.0/30;}
        check(matched,"now each segment turns where the line reaches its share");
        // A segment whose share is shorter than its window adds nothing; the next ones wait for
        // their absolute end, so the time it took over its share is not waited twice.
        const auto short_first=run(4.0,{1,10,10},true);
        check(short_first.turns[0]==33,"a short share leaves the first segment on its own clock");
        check(short_first.turns[1]==66,"the second segment's end passed within its window: no wait");
        check(std::abs(short_first.frames/30.0-4.0)<=3.0/30 && short_first.held==122-99,"the last waits only for what is left");
        // A line shorter than the original box changes nothing.
        const auto quiet=run(2.0,{3,3,3},true);
        check(quiet.held==0 && quiet.frames==3*33,"a short line keeps the original timing");
        // One segment: the rule as before.
        const auto one_before=run(3.0,{9},false),one_now=run(3.0,{9},true);
        check(one_now.frames==one_before.frames && one_now.turns==one_before.turns,"a single segment as before");
        // The limit counts the whole line, over all its segments.
        const auto long_line=run(60.0,five,true);
        check(long_line.held==vw::limit,"at most the limit for the whole line");
        check(run(10.5,five,true,true).held==0,"not while hurried");
        const auto pressed_run=run(10.5,five,true,false,40);
        check(pressed_run.held<=40 && pressed_run.original==5*33 && pressed_run.frames==pressed_run.held+pressed_run.original,"A, pressed while the original frames run, lets the rest of the line go");
        check(run(10.5,five,true,false,20).held==20,"A while held lets it go at once");
        // Until the decoder has the line, the window is kept, in any segment.
        vw::Wait decoding;
        check(vw::hold(decoding,second,std::nullopt,false,false,0),"a segment keeps its window while decoding");
        music::Voice v;
        check(!music::length(v),"no length while decoding");
        auto pcm=std::make_shared<music::Pcm>();pcm->rate=22050;pcm->samples.resize(2*22050*3);v.pcm=pcm;v.delay=48000;
        check(std::abs(*music::length(v)-3.0)<1e-9,"the length leaves out the delay");
    }
    {   // A frame added for the voice steps loops, not animations played once (§12.4).
        namespace vw=srw64::voice_wait;
        std::vector<uint8_t> ram(0x800000);
        auto* r=ram.data();
        const auto loop=vw::sub_record(200,0),one=vw::sub_record(200,1),stopped=vw::sub_record(200,2);
        check(loop==0x800FFA70+200*0xC4+0x34 && one==loop+0x30,"the sub-records (800FFAA4)");
        for(auto p : {loop,one,stopped}){guest::write8(r,p,1);guest::write8(r,p+8,1);}
        guest::write16(r,one+0x1A,1);guest::write16(r,stopped+0x1A,2);
        check(vw::looping(r,loop) && !vw::looping(r,one) && !vw::looping(r,stopped),"a loop has neither bit");
        check(vw::once(r,one) && !vw::once(r,loop) && !vw::once(r,stopped),"one played once until it stops");
        guest::write8(r,loop,0);
        check(!vw::looping(r,loop),"an empty sub-record does not step");
        guest::write8(r,vw::fades+4,1);guest::write8(r,vw::fades+16+4,2);
        check(!vw::flash(r,0) && vw::flash(r,1),"a flash goes out, a fade waits");
    }
    {   // In both attack directions the presentation selects the impact frame.
        namespace bs=battle_spread;
        std::vector<uint8_t> ram(0x800000);
        auto* r=ram.data();
        for(unsigned defender : {0u,1u}) {
            guest::write8(r,voice_wait::state,defender?9:20);
            guest::write16(r,0x80178B50,defender);
            const auto side=bs::kSides+defender*bs::kSideSize;
            const auto reaction=side+bs::kBlocks[1];
            const auto attack=bs::kSides+(1-defender)*bs::kSideSize+bs::kBlocks[0];
            guest::write16(r,bs::kHitBlock+0x88,0);
            guest::write16(r,battle_impact::round_damage,0);
            check(!battle_impact::waiting(r,reaction),"a zero-damage response follows the original");
            guest::write16(r,battle_impact::round_damage,3000);
            check(battle_impact::waiting(r,reaction) && !battle_impact::waiting(r,attack),"only the defender waits for contact");
            guest::write16(r,bs::kHitBlock+0x88,2);
            check(!battle_impact::waiting(r,reaction),"ordinary contact starts the line");
            guest::write16(r,0x80250270+0x26,100);
            check(battle_impact::waiting(r,reaction),"a scripted killing blow is still reserved");
            guest::write16(r,0x80250270+0x26,0);
            const auto target=reaction+0x4C;
            guest::write32(r,target+0x4C,0x801DCBA4);
            guest::write8(r,target+0x36,0x42);
            guest::write16(r,target+0x3C,5);
            guest::write16(r,target+0x3E,1);
            check(battle_impact::waiting(r,reaction),"follow-up throw still has one strike");
            guest::write16(r,target+0x3E,0);
            check(!battle_impact::waiting(r,reaction),"final throw releases the line");
            guest::write16(r,target+0x3C,1);
            guest::write8(r,target+0x36,0);
            check(!battle_impact::waiting(r,reaction),"retired actor cannot strand a line");
            guest::write8(r,attack+0x26,1);
            const auto actor=attack+bs::kActors;
            guest::write32(r,actor+0x4C,0x80217F94);
            guest::write8(r,actor+0x36,1);
            check(battle_impact::waiting(r,reaction),"active finisher keeps the line queued after contact");
            guest::write8(r,actor+0x36,0);
            check(!battle_impact::waiting(r,reaction),"finishing flash releases the line");
            guest::write32(r,actor+0x4C,0x80208268);
            guest::write8(r,actor+0x36,1);
            guest::write16(r,actor+0x3C,2);
            check(!battle_impact::waiting(r,reaction),"a single sword uses first contact");
            guest::write8(r,attack+0x26,2);
            const auto second=actor+bs::kActorSize;
            guest::write32(r,second+0x4C,0x80208268);
            guest::write8(r,second+0x36,1);
            guest::write16(r,second+0x3C,3);
            check(battle_impact::waiting(r,reaction),"paired swords wait until both make contact");
            guest::write16(r,actor+0x3C,3);
            check(!battle_impact::waiting(r,reaction),"second sword's contact releases the quote");
            guest::write8(r,voice_wait::state,21);
            check(!battle_impact::defender_slot(r,defender),"ending the round releases the defender slot");
        }
    }
    {   // The next quote waits for the previous line (voice_wait.hpp Pending).
        namespace vw=srw64::voice_wait;
        check(vw::defer(9250,12305,true,false),"a quote opening while another line is spoken waits");
        check(!vw::defer(-1,12305,true,false),"nothing spoken: it starts at once");
        check(!vw::defer(12305,12305,true,false),"its own line: not a wait");
        check(!vw::defer(9250,12305,false,false) && !vw::defer(9250,12305,true,true),"not when switched off or hurried");
        check(!vw::defer(16992,16993,true,false,16992),"not for a line A let go");
        check(vw::defer(16992,16993,true,false,9250),"another line let go earlier does not count");
        vw::Pending p{12305,0};
        check(vw::keep(p,9250,true,false,false),"waits while the previous line goes on");
        check(!vw::keep(p,-1,true,false,false),"goes once it has ended");
        check(!vw::keep(p,9250,true,false,true),"A lets it go");
        check(!vw::keep(p,9250,true,true,false),"so does hurrying");
        check(!vw::keep(p,12305,true,false,false),"its own line already spoken: nothing to wait for");
        vw::Pending capped{12305,0};unsigned waited=0;
        while(vw::keep(capped,9250,true,false,false) && waited<1000)++waited;
        check(waited==vw::limit,"at most the limit");
        vw::Pending none;
        check(!vw::keep(none,9250,true,false,false),"nothing waiting: the animation goes on");
    }
    if(failures)std::fprintf(stderr,"%d failed\n",failures);
    else std::puts("music: ok");
    return failures?1:0;
}
