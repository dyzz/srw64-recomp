#include "critical_probability.hpp"
#include "defense_preview.hpp"
#include "kill_blast.hpp"
#include <cassert>
#include <vector>

// The blast of a unit shot down (docs/design/battle-animation-rendering.md §6.4): its age read
// back from the scales the game steps through, for every scale units have.
void kill_blast_ages() {
    using namespace srw64;
    const int growth[] = {29, 28, 27, 26, 26, 25, 24};   // ticks at full alpha, traced for 0.90 and 1.00
    for (int i = 0; i < 7; ++i) {
        const float unit = float(0.8 + 0.05 * i);
        for (const bool boss : {false, true}) {
            const int full = kill_blast::growth_end(boss, unit), starts = boss ? 5 : 0;
            assert(full == growth[i] - 1 + starts);
            float scale = unit;
            for (int k = starts; k <= full + kill_blast::kFadeTicks; ++k) {
                scale += 6.f / 100.f;
                assert(kill_blast::age(kill_blast::kLast, boss, scale, unit) == k);
                // The fade starts and ends with the art's, whatever the unit's scale.
                const int end = boss ? 30 : 26, t = kill_blast::art_tick(k, full, end);
                assert(k <= full ? t <= end : t == end + k - full);
            }
            scale = unit;
            for (int k = 0; k < 22; ++k) assert(kill_blast::age(kill_blast::kDisc, boss, scale += 8.f / 100.f, unit) == k);
        }
        assert(kill_blast::age(kill_blast::kLast, false, unit, unit) == -1);   // waiting for its tick
        assert(kill_blast::age(0, false, unit + 1, unit) == -1);               // a small fireball
    }
    // A picture's height follows its proportions; both grow with the ticks it is held.
    const auto wide = kill_blast::picture_size(512, 1, 0, 1024, 640), square = kill_blast::picture_size(384, 1.5f, 1, 704, 704);
    assert(wide.x == 256 && wide.y == 160);
    assert(square.x == 288 && square.y == 288);
    assert(kill_blast::picture_size(512, 1.5f, -2, 1024, 640).x == 256);   // before its tick: as it starts
    // Memory of anything else than the kill's script is no blast.
    std::vector<uint8_t> ram(0x800000);
    kill_blast::Blast blast;
    assert(!kill_blast::blast(ram.data(), blast));
    ram[(0x250000) ^ 3] = kill_blast::kKilled;
    assert(!kill_blast::blast(ram.data(), blast));
}

int main() {
    kill_blast_ages();
    using namespace srw64::combat_preview;
    assert(critical_outcomes(critical_threshold(0,121,100,-20,0))==1);
    assert(critical_outcomes(critical_threshold(0,121,100,20,0))==41);
    assert(critical_outcomes(critical_threshold(0,121,100,20,40))==81);
    // Fractional thresholds count integer outcomes by ceiling, not truncation.
    assert(critical_outcomes(critical_threshold(1,121,100,0,90))==6);
    assert(critical_outcomes(critical_threshold(2,121,100,20,90))==11);
    assert(critical_outcomes(critical_threshold(0,10,200,-20,0))==1);
    assert(critical_outcomes(critical_threshold(0,200,0,30,90))==100);
    assert(critical_outcomes(90,true)==0);
    assert(defense_percent(1,0)==7 && defense_percent(1,1)==4);
    assert(defense_percent(9,0)==57 && defense_percent(9,2)==29);
    assert(barrier(2000,0x20,0,5,0,true,false).damage==0);
    assert(barrier(2001,0x20,0,5,0,true,false).damage==10);
    assert(barrier(4001,0x20,0,5,0,true,true).damage==10);
    assert(barrier(3201,0x4000,200,5,0,true,false).damage==3201);
    assert(barrier(3200,0x4000,200,5,0,true,false).damage==0);
    assert(barrier(1000,0x20,0,4,0,true,false).damage==1000);
    assert(barrier(1000,0x20,0,5,1,true,false).damage==1000);
    assert(barrier(1000,0x20,0,5,0,false,false).damage==1000);
    assert(shield_damage(39)==10 && shield_damage(40)==20);
    // Exhaust the discrete random domain for every legal signed-byte modifier,
    // both faction rules, caps and quarter-point thresholds.
    for(unsigned side=0;side<3;++side)for(int skill=-200;skill<=200;++skill)
    for(int bonus=-128;bonus<128;++bonus){
        const float t=critical_threshold(side,200+skill,200,bonus,30);
        int successes=0;for(int r=0;r<100;++r)successes+=r<t;
        assert(critical_outcomes(t)==successes);
    }
}
