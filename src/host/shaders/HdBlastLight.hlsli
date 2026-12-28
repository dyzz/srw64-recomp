// The light of a unit blowing up (native_marker.cpp blast_lamp) on the ground around it, a
// multiplier of its colour. Draw data: 18 the lamp in the model's space and its radius, 19 its
// colour and strength (0: no blast, and exactly 1). `card`: a flat picture standing in for a
// tree or a tuft, lit alike all over.
float3 BlastLight(float3 from_eye, bool card) {
    const float4 lamp = NativeData(18), light = NativeData(19);
    if (light.w <= 0) return float3(1, 1, 1);
    const float3 d = lamp.xyz - NativeData(12).xyz - from_eye;
    const float a = saturate(1.0f - dot(d, d) / (lamp.w * lamp.w));
    float3 n = cross(ddx(from_eye), ddy(from_eye));
    n *= rsqrt(max(dot(n, n), 1e-20f));
    if (dot(n, from_eye) > 0) n = -n;
    const float facing = card ? .5f : saturate(dot(n, d * rsqrt(max(dot(d, d), 1e-6f))));
    return 1.0f + light.rgb * (light.w * a * a * (.35f + .65f * facing));
}
