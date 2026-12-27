// A sailing ship's shadow: its blurred footprint (build_native_models.py) as one quad on the map.
// Data 12: the footprint's x0, z0, x1, z1 in the model's units; 13: the shift away from the light
// (x, z), the map's height, the depth pull; 14: the colour and how much of it.
#include "NativeMarker.hlsli"

struct Varyings {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

Varyings VSMain(uint vertex : SV_VertexID) {
    const float2 corner = float2(vertex & 1, vertex >> 1);
    const float4 rect = NativeData(12), place = NativeData(13);
    const float2 xz = lerp(rect.xy, rect.zw, corner) + place.xy;
    float4 p = MarkerClip(float3(xz.x, place.z, xz.y));
    p.z -= place.w * p.w;  // stay in front of the map it lies on
    Varyings result;
    result.position = p;
    result.uv = corner;
    return result;
}
