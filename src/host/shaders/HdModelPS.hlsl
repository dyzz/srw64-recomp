// Colours are authored in display (sRGB) values, like the N64 frame buffer.
// assets/models/generators/ship_light.py and kGlModelPS (native_marker.cpp) hold the same formula.
#include "NativeMarker.hlsli"

float4 PSMain(float4 position : SV_Position, float3 normal : NORMAL, float4 colour : COLOR0) : SV_Target {
    const float3 base = colour.rgb;
    if (colour.a < .5f) return float4(saturate(base * 1.3f + .08f), 1);  // engine glow
    const float3 n = normalize(normal);
    const float3 view = float3(0, 0, 1);
    const float3 key = normalize(float3(-.5f, .8f, .7f));
    const float3 fill = normalize(float3(.7f, -.1f, .5f));
    const float sky = .5f + .5f * dot(n, normalize(NativeData(5).xyz));  // the model's up: 1 faces the sky, 0 the ground
    const float3 ambient = lerp(float3(.27f, .26f, .26f), float3(.35f, .39f, .45f), sky);
    const float3 diffuse = max(dot(n, key), 0.0f) * float3(.67f, .65f, .62f);
    const float bounce = .13f * max(dot(n, fill), 0.0f);
    const float spec = pow(max(dot(n, normalize(key + view)), 0.0f), 14.0f) * .09f;
    const float3 rim = pow(1.0f - min(abs(dot(n, view)), 1.0f), 3.0f) * sky * float3(.13f, .17f, .23f);
    float3 c = base * (ambient + diffuse + bounce) + spec + rim * (.35f + .65f * base);
    c = min(c, .75f) + .25f * (1.0f - exp(-max(c - .75f, 0.0f) / .25f));  // white edges roll off
    return float4(saturate(c), 1);
}
