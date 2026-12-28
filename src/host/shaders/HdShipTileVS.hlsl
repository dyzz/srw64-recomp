// A ship's supersampled tile over its scene rectangle (native_marker.cpp, ship_tile.hpp).
// Data 0: the rectangle in clip space (left, top, right, bottom); 1: its left and top scene
// pixel, the samples per pixel along each axis, and 1 for the draw that writes the depth.
#include "NativeGpu.hlsli"

float4 VSMain(uint vertex : SV_VertexID) : SV_Position {
    const float4 rect = NativeData(0);
    return float4((vertex & 1) ? rect.z : rect.x, (vertex >> 1) ? rect.w : rect.y, 0, 1);
}
