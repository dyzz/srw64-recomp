// The water plane (battle backgrounds): the grid's model position carries the picture.
#include "NativeMarker.hlsli"

struct Varyings {
    float4 position : SV_Position;
    float3 model : TEXCOORD0;
};

Varyings VSMain(uint vertex : SV_VertexID) {
    const float3 p = MeshFloat3(gIndices[vertex] * 9);
    Varyings result;
    result.position = MarkerClip(p);
    result.model = p;
    return result;
}
