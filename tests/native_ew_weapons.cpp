// The rule ew-keep-weapons (src/host/ew_weapons.hpp): the longer weapon lists the table
// window serves, the levels a swap carries, the forms a load writes, and the intermission's
// rebuild of an EW machine made without its TV weapons.
#include "ew_weapons.hpp"
#include "ew_weapons_sprite.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>
uint64_t srw64_current_vi(){return 0;}
using namespace srw64::ew_weapons;
namespace rules=srw64::rules;
namespace tw=srw64::table_window;

static std::vector<uint8_t> ram(0x800000);
// The ROM as the window reader sees it: zero but for what a test puts there.
static std::map<uint32_t,uint8_t> rom_bytes;
static uint8_t rom(uint32_t at){const auto f=rom_bytes.find(at);return f==rom_bytes.end()?0:f->second;}
static void rom_put(uint32_t at,uint32_t v,unsigned n){for(unsigned i=0;i<n;++i)rom_bytes[at+i]=uint8_t(v>>((n-i-1)*8));}
static void put(uint32_t p,uint32_t v,unsigned n){for(unsigned i=0;i<n;++i)ram[((p&0x1FFFFFFF)+i)^3]=uint8_t(v>>((n-i-1)*8));}
static uint32_t get(uint32_t p,unsigned n){return read(ram.data(),p,n);}

// The list the window serves for `unit`, read the way 800A67C8 walks it.
static std::vector<std::pair<uint16_t,uint16_t>> served(unsigned unit) {
    const uint32_t lists=tw::base(tw::weapon_lists);
    const auto b=[&](uint32_t at){const auto v=byte(at,rom);assert(v);return uint32_t(*v);};
    const uint32_t offset=b(lists+unit*4)<<24|b(lists+unit*4+1)<<16|b(lists+unit*4+2)<<8|b(lists+unit*4+3);
    std::vector<std::pair<uint16_t,uint16_t>> rows;
    for(uint32_t row=lists+offset;;row+=row_size) {
        const uint16_t weapon=uint16_t(b(row)<<8|b(row+1));
        if(weapon==0xFFFF) {
            for(uint32_t k=0;k<row_size;++k)assert(b(row+k)==0xFF);
            return rows;
        }
        rows.emplace_back(weapon,uint16_t(b(row+2)<<8|b(row+3)));
        for(uint32_t k=4;k<row_size;++k)assert(b(row+k)==0xFF);
    }
}

// A weapon pool standing in for 800A68BC / 800A674C: slots of 0x24 from 0x80178F80.
constexpr uint32_t weapon_pool=0x80178F80;
static unsigned recomputed=0;
static void allocate(uint8_t*,recomp_context* c) {
    const unsigned unit=unsigned(c->r5);
    const auto* m=machine(unit);
    assert(m && c->r4==0);
    // First run of free slots, as 800A68BC scans.
    uint32_t first=0;
    for(uint32_t s=0,run=0;s<700;++s) {
        run=get(weapon_pool+s*weapon_size,1)?0:run+1;
        if(run==m->count){first=s+1-run;break;}
    }
    for(uint32_t i=0;i<m->count;++i) {
        const uint32_t w=weapon_pool+(first+i)*weapon_size;
        for(uint32_t k=0;k<weapon_size;++k)put(w+k,0,1);
        put(w,1,1);put(w+weapon_number,m->list[i],2);put(w+weapon_forms,unit,2);
        for(uint32_t k=1;k<form_count;++k)put(w+weapon_forms+k*2,0xFFFF,2);
    }
    put(uint32_t(c->r6),m->count,1);
    c->r2=int32_t(weapon_pool+first*weapon_size);
}
static void release(uint8_t*,recomp_context* c){put(uint32_t(c->r4),0,1);}
static void recompute(uint8_t*,recomp_context* c){assert(c->r5==1);++recomputed;}

// An EW machine as an old save has it: its ROM weapons in a block at `first`.
static uint32_t machine_at(unsigned slot,uint16_t number,std::vector<std::pair<uint16_t,uint8_t>> weapons,uint32_t first) {
    const uint32_t unit=instance(slot);
    put(unit,1,1);put(unit+unit_number,number,2);
    put(unit+unit_weapons,uint32_t(weapons.size()),1);put(unit+unit_list,weapon_pool+first*weapon_size,4);
    for(size_t i=0;i<weapons.size();++i) {
        const uint32_t w=weapon_pool+(first+uint32_t(i))*weapon_size;
        put(w,1,1);put(w+weapon_number,weapons[i].first,2);put(w+rules::weapon_level,weapons[i].second,1);
        put(w+0x22,0x04,1);put(w+weapon_forms,number,2);
        for(uint32_t k=1;k<form_count;++k)put(w+weapon_forms+k*2,0xFFFF,2);
    }
    return unit;
}

int main() {
    // Rule off: the window reads the ROM's lists (no answer from here).
    {
        rules::Override off(0);
        assert(!byte(tw::base(tw::weapon_lists)+116*4,rom));
        assert(!byte(tw::base(tw::weapon_lists)+tw::host_lists,rom));
    }
    rules::Override on(rules::ew_keep_weapons);
    // Rule on: the four machines' lists, each TV weapon after the one it followed.
    using Rows=std::vector<std::pair<uint16_t,uint16_t>>;
    assert(served(116)==(Rows{{471,116},{467,116},{472,116},{473,116},{1291,116}}));
    assert(served(125)==(Rows{{502,125},{506,125},{503,125},{508,125},{509,125},{504,125}}));
    assert(served(129)==(Rows{{517,129},{518,129},{516,129}}));
    assert(served(131)==(Rows{{526,131},{527,131},{537,131},{528,131},{529,131},{530,131},{531,131},{532,131}}));
    // Other units and the rest of the block are the ROM's.
    assert(!byte(tw::base(tw::weapon_lists)+121*4,rom) && !byte(tw::base(tw::weapon_lists)+115*4,rom));
    assert(!byte(tw::base(tw::weapon_lists)+tw::host_lists-1,rom));
    assert(!byte(tw::base(tw::weapon_lists)+tw::host_lists+rows_bytes(),rom));
    assert(!byte(tw::base(tw::weapons),rom));
    assert(added_weapon(467) && added_weapon(537) && !added_weapon(471) && !added_weapon(470));

    // A swap: the EW machine built from the list has 467 at 0; the TV machine had it at 6.
    {
        const uint32_t unit=machine_at(0,116,{{471,7},{467,0},{472,7},{473,7},{1291,7}},10);
        const uint32_t saved=0x80300000;
        const std::pair<uint16_t,uint8_t> tv[]={{466,7},{467,6},{468,7},{469,7},{470,5}};
        for(int i=0;i<5;++i){put(saved+i*4,tv[i].first,2);put(saved+i*4+2,tv[i].second,1);}
        inherit(ram.data(),unit,saved,5);
        assert(get(weapon_pool+11*weapon_size+rules::weapon_level,1)==6);
        assert(get(weapon_pool+10*weapon_size+rules::weapon_level,1)==7);   // the others as they were
        {
            rules::Override off(0);
            put(weapon_pool+11*weapon_size+rules::weapon_level,0,1);
            inherit(ram.data(),unit,saved,5);
            assert(get(weapon_pool+11*weapon_size+rules::weapon_level,1)==0);
        }
        assert(!lacks(ram.data(),unit,*machine(116)));
        put(unit,0,1);
        for(uint32_t s=10;s<15;++s)put(weapon_pool+s*weapon_size,0,1);
    }

    // A load: an added weapon whose forms the list did not write gets its machine.
    {
        const uint32_t unit=machine_at(1,125,{{502,3},{506,2},{503,3}},20);
        const uint32_t missile=weapon_pool+21*weapon_size;
        for(uint32_t k=0;k<form_count;++k)put(missile+weapon_forms+k*2,0,2);
        assert(restored(ram.data())==1);
        assert(get(missile+weapon_forms,2)==125 && get(missile+weapon_forms+2,2)==0xFFFF);
        assert(restored(ram.data())==0);
        put(unit,0,1);
        for(uint32_t s=20;s<23;++s)put(weapon_pool+s*weapon_size,0,1);
    }

    // The intermission: an old save's サンドロックカスタム, three weapons at 5, 6 and 4.
    {
        put(weapon_pool,1,1);   // a slot in use before the old block
        const uint32_t unit=machine_at(2,125,{{502,5},{503,6},{504,4}},1);
        put(weapon_pool+1*weapon_size+0x0C,3,1);   // ammo left on the vulcan
        recomp_context ctx{};ctx.r29=int32_t(0x80400000);
        const Calls calls{allocate,release,recompute};
        assert(rebuild(ram.data(),&ctx,calls));
        const uint32_t list=get(unit+unit_list,4);
        assert(get(unit+unit_weapons,1)==6 && list==weapon_pool+4*weapon_size);
        const std::pair<uint16_t,uint8_t> want[]={{502,5},{506,0},{503,6},{508,0},{509,0},{504,4}};
        for(uint32_t i=0;i<6;++i) {
            const uint32_t w=list+i*weapon_size;
            assert(get(w,1)==1 && get(w+weapon_number,2)==want[i].first && get(w+rules::weapon_level,1)==want[i].second);
            assert(get(w+weapon_forms,2)==125);
        }
        assert(get(list+0x0C,1)==3 && get(list+0x22,1)==0x04);   // moved whole
        for(uint32_t s=1;s<4;++s)assert(!get(weapon_pool+s*weapon_size,1));   // the old block freed
        assert(get(weapon_pool,1)==1 && recomputed==1);
        // Once it has them, nothing more.
        assert(!rebuild(ram.data(),&ctx,calls) && recomputed==1);
        // Rule off: an EW machine without them is left alone.
        rules::Override off(0);
        machine_at(3,129,{{517,2},{518,2}},40);
        assert(!rebuild(ram.data(),&ctx,calls));
    }

    // Animations: サンドロックカスタム's ビームマシンガン plays a moved copy of 509's record.
    {
        const uint32_t offset=0x4004, record=tw::animation_bank+offset;
        rom_put(tw::base(tw::anim_offsets)+509*4,offset,4);
        const uint16_t words[]={1,1,83,175, 30,31,0xFFFF,
            331,0,0,1,0,255,0,359, 7,uint16_t(-56),32,0,20,255,0,119, 955,uint16_t(-74),31,0,20,255,0,120, 0xFFFF};
        for(size_t i=0;i<std::size(words);++i)rom_put(record+uint32_t(i)*2,words[i],2);
        for(uint32_t k=0;k<14;++k)rom_bytes[tw::base(tw::battle_weapons)+509*14+k]=uint8_t(0x40+k);
        // The side records: an EW machine's 509 turns into the host number, a TV one's stays.
        const uint32_t side0=battle_records, side1=battle_records+battle_record_size;
        put(side0+record_unit,125,2);put(side0+record_animation,509,2);
        put(side1+record_unit,126,2);put(side1+record_animation,509,2);
        // Only while the picture shows (HD image mode with the drawing): else the TV record plays.
        assert(retarget(ram.data())==0 && get(side0+record_animation,2)==509);
        picture_shown()=[]{return false;};
        assert(retarget(ram.data())==0 && get(side0+record_animation,2)==509);
        picture_shown()=[]{return true;};
        assert(retarget(ram.data())==1);
        assert(get(side0+record_animation,2)==first_animation && get(side1+record_animation,2)==509);
        assert(retarget(ram.data())==0);
        // Its offset row leads to the host record; the record is 509's with the actors moved.
        uint32_t got=0;
        for(uint32_t k=0;k<4;++k)got=got<<8|*byte(tw::base(tw::anim_offsets)+first_animation*4+k,rom);
        const uint32_t host=tw::animation_bank+got;
        assert(host==tw::base(tw::anim_records)+tw::host_animations);
        const auto word=[&](uint32_t i){return uint16_t(*byte(host+i*2,rom)<<8|*byte(host+i*2+1,rom));};
        assert(word(0)==1 && word(2)==83 && word(4)==30 && word(6)==0xFFFF);
        const auto* a=animation_for(125,509);
        assert(a && a->shifts.empty() && a->added.size()==1);
        // The TV actors as they were, then the firing pose (routine 359, h4 1, the host's scene row).
        assert(word(7)==331 && word(8)==0 && word(9)==0 && word(10)==1);
        assert(word(15)==7 && int16_t(word(16))==-56 && word(17)==32);
        assert(word(31)==tw::host_scenes && word(32)==0 && word(33)==0 && word(35)==1 && word(36)==255 && word(38)==359);
        assert(word(39)==0xFFFF);
        // That row names the host's three resources.
        const uint32_t row=tw::base(tw::scenes)+tw::host_scenes*6;
        for(uint32_t k=0;k<3;++k)assert(uint16_t(*byte(row+k*2,rom)<<8|*byte(row+k*2+1,rom))==tw::host_resources+k);
        assert(!byte(row-1,rom) && !byte(row+6,rom));
        // ホーミングミサイル keeps its shifts and adds nothing.
        assert(animation_for(125,506)->shifts.size()==10 && animation_for(125,506)->added.empty());
        // The battle record row is 509's (its [0] keeps the quotes); other numbers are not ours.
        for(uint32_t k=0;k<14;++k)assert(*byte(tw::base(tw::battle_weapons)+first_animation*14+k,rom)==0x40+k);
        assert(!byte(tw::base(tw::anim_offsets)+509*4,rom) && !byte(tw::base(tw::battle_weapons)+509*14,rom));
        assert(!animation_for(126,509) && !animation_for(125,508) && animation_for(125,506));
        put(side0,0,4);put(side1,0,4);put(side0+record_animation,0,2);put(side1+record_animation,0,2);
    }
    // The firing pose's resources: the ROM stance's scene, atlas and palette under the host's
    // numbers, kept in every publish. A ROM that is not the game gives none.
    {
        const std::vector<uint8_t> junk(0x1000000,0);
        assert(!sprite::configure(junk) && srw64::mod_tables::host_resources().empty());
        std::ifstream stream("rom.z64",std::ios::binary);
        const std::vector<uint8_t> game((std::istreambuf_iterator<char>(stream)),{});
        if(game.empty()){std::puts("ew-weapons ok (no rom.z64: resources not copied)");return 0;}
        assert(sprite::configure(game));
        auto& r=srw64::mod_tables::host_resources();
        namespace ri=srw64::app::rom_import;
        assert(r.size()==3 && r[sprite::scene]==ri::resource(game,sprite::rom_resources,sprite::stance_scene).bytes);
        assert(r[sprite::atlas]==ri::resource(game,sprite::rom_resources,sprite::stance_atlas).bytes);
        assert(r[sprite::palette]==ri::resource(game,sprite::rom_resources,sprite::stance_palette).bytes);
        srw64::mod_tables::publish_resources({});
        uint32_t size=0,offset=0;
        assert(srw64::mod_tables::resource(uint16_t(sprite::atlas),size,offset) && size==r[sprite::atlas].size());
        assert(srw64::mod_tables::resource_limit_now()==tw::resource_limit);
    }
    std::puts("ew-weapons ok");
}
