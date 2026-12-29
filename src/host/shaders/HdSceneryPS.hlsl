// Ground: the vertices' colour under two scales of a shared pattern, cool in its hollows and
// warm on its crests. Sheet: plain materials, cards and glass under the vertices' light.
// Draw data from float4 12: the eye in the model's space, the positions' scale; the uvs'
// scale, the layer's alpha, seconds; the scene's tone; the haze and how strong it gets; where
// it starts, how far it takes, the pattern's strength; the clear sky the glass mirrors; the
// light of a blast (HdBlastLight.hlsli).
#include "NativeMarker.hlsli"
#include "HdBlastLight.hlsli"

Texture2D<float4> gGround : register(t2, space1);
Texture2D<float4> gSheet : register(t3, space1);
SamplerState gRepeat : register(s4, space1);
SamplerState gClamp : register(s5, space1);

float4 PSMain(float4 position : SV_Position, float2 uv : TEXCOORD0, float4 light : TEXCOORD1,
              float3 from_eye : TEXCOORD2, float2 material : TEXCOORD3) : SV_Target {
    const float4 scale = NativeData(13), haze = NativeData(15), reach = NativeData(16);
    const float away = length(from_eye);
    const float3 d = from_eye / away;
    float3 c = light.rgb;
    float alpha = light.a;
    if (material.x < 3.5f) {
        const float4 pick = float4(material.x < .5f, abs(material.x - 1.0f) < .5f, abs(material.x - 2.0f) < .5f, material.x > 2.5f);
        const float broad = dot(gGround.Sample(gRepeat, uv), pick);
        const float fine = dot(gGround.Sample(gRepeat, float2(3.0f * uv.x + uv.y, 3.0f * uv.y - uv.x)), pick);
        const float near = 1.0f - smoothstep(110.0f, 460.0f, away);
        const float p = clamp(.5f + (broad - .5f) * .75f + (fine - .5f) * (.25f + .45f * near), 0.0f, 1.0f);
        const float3 ramp = lerp(float3(.62f, .70f, .80f), float3(1.32f, 1.27f, 1.12f), p);
        c *= lerp(float3(1, 1, 1), ramp, material.y * reach.z);
    } else {
        const float4 s = gSheet.SampleBias(gClamp, uv, -.6f);
        c *= s.rgb;
        if (material.x < 4.5f) {
            if (s.a < .3f) discard;
            alpha *= smoothstep(.3f, .62f, s.a);
        } else {
            const float turn = material.y * 2.0f * kPi - kPi;
            const float2 n = float2(sin(turn), cos(turn));
            const float facing = min(dot(d.xz, n), 0.0f);
            const float2 r = d.xz - 2.0f * facing * n;
            const float up = d.y + .035f;
            const float3 clear = NativeData(17).rgb;
            float3 sky = lerp(haze.rgb, clear, smoothstep(0.0f, .17f, up));
            const float sweep = r.x * 24.0f + d.y * 34.0f;
            sky = lerp(sky, haze.rgb, .62f * smoothstep(.30f, .52f, .62f * sin(sweep) + .38f * sin(sweep * 2.7f + 1.3f)));
            const float graze = 1.0f + facing;
            c = lerp(c, sky, (1.0f - s.a) * (.55f + .35f * graze * graze));
        }
    }
    c *= BlastLight(from_eye, material.x > 3.5f && material.x < 4.5f);
    c = lerp(c, 1.0f - .2f * exp(5.0f * (.8f - c)), step(.8f, c));
    c = lerp(c, haze.rgb, clamp((away - reach.x) / reach.y, 0.0f, 1.0f) * haze.a);
    return float4(c * NativeData(14).rgb, alpha * scale.z);
}
