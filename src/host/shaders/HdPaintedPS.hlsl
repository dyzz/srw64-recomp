// A sheet of plain materials under the vertices' light (1 = the sheet as it is), with a soft
// shoulder in place of clipping and a thin haze over what stands far off. 1 - the sheet's
// alpha is how much glass mirrors of a clear sky with a few soft clouds, by the way the wall faces.
#include "NativeMarker.hlsli"
#include "HdBlastLight.hlsli"

Texture2D<float4> gSheet : register(t2, space1);
SamplerState gSampler : register(s3, space1);

float4 PSMain(float4 position : SV_Position, float2 uv : TEXCOORD0, float4 light : TEXCOORD1,
              float3 from_eye : TEXCOORD2) : SV_Target {
    const float4 s = gSheet.SampleBias(gSampler, uv, -.6f);
    float3 c = s.rgb * light.rgb;
    const float away = length(from_eye);
    const float3 d = from_eye / away;
    const float turn = light.a * 2.0f * kPi - kPi;
    const float2 n = float2(sin(turn), cos(turn));
    const float facing = min(dot(d.xz, n), 0.0f);
    const float2 r = d.xz - 2.0f * facing * n;
    const float up = d.y + .035f;
    float3 sky = lerp(float3(.80f, .91f, .98f), float3(.36f, .62f, .92f), smoothstep(0.0f, .10f, up));
    sky = lerp(sky, float3(.20f, .46f, .83f), smoothstep(.09f, .19f, up));
    const float sweep = r.x * 24.0f + d.y * 34.0f;
    const float cloud = smoothstep(.30f, .52f, .62f * sin(sweep) + .38f * sin(sweep * 2.7f + 1.3f));
    sky = lerp(sky, float3(.93f, .97f, 1.0f), .62f * cloud);
    const float graze = 1.0f + facing;
    c = lerp(c, sky, (1.0f - s.a) * (.55f + .35f * graze * graze));
    c *= BlastLight(from_eye, false);
    c = lerp(c, 1.0f - .2f * exp(5.0f * (.8f - c)), step(.8f, c));
    const float haze = clamp((away - 460.0f) / 2300.0f, 0.0f, .40f);
    return float4(lerp(c, float3(.72f, .85f, .96f), haze) * NativeData(14).rgb, 1);
}
