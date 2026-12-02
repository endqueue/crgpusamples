// The original's postShaders.hlsl, pixel half: the scene's image sampled
// into the back buffer's letterboxed viewport, scaled by the sampler's
// linear filter.
struct FragmentInput {
    [[vk::location(0)]] float2 frag_uv : TEXCOORD0;
};

[[vk::binding(0, 0)]] Texture2D<float4> scene_image : register(t0, space0);
[[vk::binding(1, 0)]] SamplerState scene_sampler : register(s1, space0);

[shader("fragment")]
float4 post_frag(FragmentInput fin) : SV_Target0 {
    return scene_image.Sample(scene_sampler, fin.frag_uv);
}
