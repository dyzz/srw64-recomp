// Painted models (battle backgrounds): position, normal, uv and an RGBA8 word per vertex
// (9 words). The colour is the light at the vertex: sun, shadow, sky and occlusion; its
// alpha the way the wall faces, (azimuth from +z towards +x + pi) / 2 pi.
#include "NativeMarker.hlsli"

struct Varyings {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 light : TEXCOORD1;
    float3 from_eye : TEXCOORD2;
};

Varyings VSMain(uint vertex : SV_VertexID) {
    const uint word = gIndices[vertex] * 9;
    const uint colour = gVertices[word + 8];
    const float3 p = MeshFloat3(word);
    Varyings result;
    result.position = MarkerClip(p);
    result.uv = asfloat(uint2(gVertices[word + 6], gVertices[word + 7]));
    result.light = float4(float3(colour & 255, (colour >> 8) & 255, (colour >> 16) & 255) / 127.5f, float(colour >> 24) / 255.0f);
    result.from_eye = p - NativeData(12).xyz;
    return result;
}
