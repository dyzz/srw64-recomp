// The footprint's cover as a dark, see-through colour.
#include "NativeGpu.hlsli"

Texture2D<float4> gFootprint : register(t0, space1);
SamplerState gSampler : register(s1, space1);

float4 PSMain(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    const float4 colour = NativeData(14);
    return float4(colour.rgb, colour.a * gFootprint.Sample(gSampler, uv).r);
}
