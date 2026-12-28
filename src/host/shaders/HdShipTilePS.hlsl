// The mean of a scene pixel's samples: the tile is clear where the ship is not, so the sum is
// premultiplied and its alpha the cover. The depth is the nearest of the ship's.
// Drawn twice: the colour, tested against the scene's depth but not writing it, then the depth
// alone, where the ship covers at least half the pixel. Fainter outline pixels leave the depth
// to what is behind, so a trail or ship drawn later is not cut short of this one.
#include "NativeGpu.hlsli"

Texture2D<float4> gColour : register(t0, space1);
Texture2D<float> gDepth : register(t1, space1);

struct Output {
    float4 colour : SV_Target;
    float depth : SV_Depth;
};

Output PSMain(float4 position : SV_Position) {
    const int3 place = int3(NativeData(1).xyz);
    const int samples = place.z;
    const bool depth_only = NativeData(1).w > 0;
    const int2 first = (int2(position.xy) - place.xy) * samples;
    float4 sum = 0;
    float nearest = 1;
    [loop] for (int y = 0; y < samples; ++y)
        [loop] for (int x = 0; x < samples; ++x) {
            const int3 at = int3(first + int2(x, y), 0);
            sum += gColour.Load(at);
            nearest = min(nearest, gDepth.Load(at));   // cleared to 1
        }
    const float4 mean = sum / float(samples * samples);
    if (mean.a <= 0 || (depth_only && mean.a < .499f)) discard;
    Output result;
    result.colour = depth_only ? 0 : mean;   // premultiplied: 0 leaves the scene's colour
    result.depth = nearest;
    return result;
}
