// Water in place of the original's textured planes: two crossing swells and shorter wavelets
// (gSwells, gWavelets: RG the slope, B the height, A the crest line), toned by how far each
// wave leans to the eye - deep, open, the low sky, the draw's three colours - with thin crest lights,
// and the shore mirrored in it, broken by the waves (gMirror: the shore seen level from the
// water, the near row in the upper half, the far one in the lower). The pictures lie in the
// model's own x and z and repeat a whole number of times in its 1000 units, so the battle's
// three copies meet. Draw data from float4 12: the eye in the model's space and the mirror's
// height; time, the layer's alpha and the z of the near and the far row; the
// scene's tone; the deep water, the open, the low sky on it, and in their w what a full-screen
// fade or flash behind this layer adds (native_marker.cpp water_fade). The plane under the
// surface (alpha 1) is plain deep blue; the surface blends over what stands in it (a unit's legs),
// more opaque at grazing angles. The GL renderer's kGlWaterPS is the same.
#include "NativeMarker.hlsli"

Texture2D<float4> gSwells : register(t2, space1);
Texture2D<float4> gMirror : register(t3, space1);
Texture2D<float4> gWavelets : register(t4, space1);
SamplerState gRepeat : register(s5, space1);
SamplerState gAround : register(s6, space1);

float4 Shore(float3 model, float ahead, float2 tilt, float top, float2 fade, float blur) {
    const float4 eye = NativeData(12);
    float run = max(eye.z - model.z, 1.0f);
    float y = max(eye.y - 5.0f, 1.0f) * ahead / run * 0.86f + tilt.y * (3.0f + 0.075f * ahead);
    float x = model.x + (model.x - eye.x) * ahead / run + tilt.x * (1.5f + 0.075f * ahead);
    float height = clamp(y / eye.w, 0.004f, 0.996f);
    float4 c = gMirror.SampleBias(gAround, float2(x / 1000.0f + 0.5f, top + 0.5f - 0.5f * height), blur);
    return c * (1.0f - smoothstep(fade.x, fade.y, y / eye.w));
}

float4 PSMain(float4 position : SV_Position, float3 model : TEXCOORD0) : SV_Target {
    const float4 eye = NativeData(12), water = NativeData(13);
    float time = water.x;
    float2 p = float2(model.x + 500.0f, model.z + 341.0f) * 0.001f;
    float3 look = eye.xyz - model;
    float range = length(look);
    look /= max(range, 0.001f);
    // Two swells crossing at a chop angle. The x factors are whole numbers, so 1000 units repeat.
    float4 a = gSwells.Sample(gRepeat, float2(3.0f * p.x + 0.5f * p.y, 3.1f * p.y) + frac(float2(0.0031f, -0.0190f) * time));
    float4 b = gSwells.Sample(gRepeat, float2(2.0f * p.x - 1.0f * p.y, 1.0f * p.x + 2.3f * p.y) + frac(float2(-0.0060f, -0.0125f) * time));
    const float3 deep = NativeData(15).rgb, open = NativeData(16).rgb, low = NativeData(17).rgb;
    if (water.y >= 1.0f) {
        return float4(deep * (0.80f + 0.30f * b.b) * NativeData(14).rgb, 1.0f);
    }
    // Short wavelets ride on the swells and fade with distance.
    float4 f = gWavelets.Sample(gRepeat, float2(7.0f * p.x - 1.0f * p.y, 7.6f * p.y) + 0.03f * (a.rg - 0.5f) + frac(float2(-0.009f, -0.026f) * time));
    float4 g = gWavelets.Sample(gRepeat, float2(5.0f * p.x + 2.0f * p.y, -2.0f * p.x + 5.6f * p.y) + frac(float2(0.013f, 0.006f) * time));
    float close = 1.0f - smoothstep(130.0f, 520.0f, range);
    float2 swell = (a.rg - 0.5f) + 0.85f * (b.rg - 0.5f);
    float2 chop = (f.rg - 0.5f) + 0.8f * (g.rg - 0.5f);
    float2 slope = lerp(0.27f, 0.40f, smoothstep(70.0f, 190.0f, range)) * swell + (0.13f + 0.11f * close) * chop;
    // How far the water leans to the eye: low = leans away and mirrors the bright low sky.
    // Looking down, the view direction is held at a slant so the waves keep their tones.
    float lean = min(look.y, 0.235f + 0.06f * look.y) - dot(slope, look.xz / max(length(look.xz), 0.001f));
    float height = 0.55f * a.b + 0.45f * b.b;
    float sky = 1.0f - smoothstep(0.055f, 0.165f, lean);
    sky *= lerp(0.45f, 1.0f, smoothstep(60.0f, 170.0f, range));
    float mid = 1.0f - smoothstep(0.17f, 0.27f, lean);
    float shade = smoothstep(0.33f, 0.43f, lean);
    float glance = smoothstep(180.0f, 620.0f, range);
    float3 c = lerp(deep, open, mid);
    c = lerp(c, deep * float3(0.70f, 0.72f, 0.83f), shade);
    c += open * 0.2f * smoothstep(0.42f, 0.72f, height);
    c = lerp(c, lerp(open, low, 0.7f + 0.3f * glance), sky * 0.86f);
    c = lerp(c, lerp(open, low, 0.76f), 0.30f * glance);
    // The shore, broken by the waves; strongest on the parts that mirror the sky.
    float2 tilt = swell * float2(1.0f, 1.6f) + chop * 0.8f;
    // The near row starts at the quay and moves out to the ships' sides; far off it all softens.
    float ahead = max(model.z - water.z, 0.0f), away = smoothstep(480.0f, 1000.0f, range);
    float4 behind = Shore(model, max(model.z - water.w, 0.0f), tilt, 0.5f, float2(0.40f, 0.92f), 3.0f * away);
    float4 front = Shore(model, ahead - 40.0f * smoothstep(0.0f, 75.0f, ahead), tilt, 0.0f, float2(0.10f, 0.31f), 3.0f * away);
    float mirror = (0.42f + 0.34f * sky) * (0.72f + 0.38f * glance) * (1.0f - 0.45f * away);
    c = lerp(c, (behind.rgb * float3(0.52f, 0.80f, 0.98f) + deep * 0.16f), behind.a * mirror * (1.0f - front.a));
    c = lerp(c, (front.rgb * float3(0.72f, 0.86f, 0.98f) + deep * 0.245f), front.a * min(mirror * 1.25f, 1.0f) * (1.0f - 0.35f * smoothstep(30.0f, 170.0f, model.z - water.z)));
    // Thin crest lights, only where the crest also leans to the sky.
    float gleam = smoothstep(0.16f, 0.42f, a.a * 0.65f + b.a * 0.45f + (0.5f * f.a + 0.4f * g.a) * close);
    gleam *= 1.0f - smoothstep(0.06f, 0.24f, lean);
    c = lerp(c, lerp(low, float3(1, 1, 1), 0.55f), gleam * (0.16f + 0.46f * smoothstep(60.0f, 190.0f, range)) * (1.0f - 0.6f * front.a));
    c *= 1.0f - 0.07f * (1.0f - smoothstep(0.0f, 22.0f, model.z - water.z));
    return float4(clamp(c, 0.0f, 1.0f) * NativeData(14).rgb + float3(NativeData(15).w, NativeData(16).w, NativeData(17).w), lerp(water.y, 0.93f, clamp((range - 260.0f) / 500.0f, 0.0f, 1.0f)));
}
