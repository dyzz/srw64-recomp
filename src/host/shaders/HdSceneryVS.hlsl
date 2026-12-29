// Battle backgrounds as built by tools/models/scenery.py: 16 bytes a vertex. Word 0: x, y;
// 1: z, material, parameter; 2: u, v (all int16, scaled by the draw's data); 3: the light or
// colour, 127.5 = 1. Materials (HdSceneryPS): 0-3 a channel of the ground patterns, 4 the
// sheet with its alpha cut out, 5 the sheet with glass (1 - alpha), the parameter the way the
// wall faces.
#include "NativeMarker.hlsli"

struct Varyings {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 light : TEXCOORD1;
    float3 from_eye : TEXCOORD2;
    float2 material : TEXCOORD3;
};

float Half(uint bits) { return float(int(bits << 16) >> 16); }

Varyings VSMain(uint vertex : SV_VertexID) {
    const uint word = gIndices[vertex] * 4;
    const uint a = gVertices[word], b = gVertices[word + 1], t = gVertices[word + 2], colour = gVertices[word + 3];
    const float4 eye = NativeData(12), scale = NativeData(13);
    const float3 p = float3(Half(a), Half(a >> 16), Half(b)) * eye.w;
    Varyings result;
    result.position = MarkerClip(p);
    result.uv = float2(Half(t), Half(t >> 16)) * scale.xy;
    result.light = float4(float3(colour & 255, (colour >> 8) & 255, (colour >> 16) & 255) / 127.5f, float(colour >> 24) / 255.0f);
    result.from_eye = p - eye.xyz;
    result.material = float2((b >> 16) & 255, float(b >> 24) / 255.0f);
    return result;
}
