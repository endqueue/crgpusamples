// The original's sceneShaders.hlsl, pixel half: the vertex colour.
struct FragmentInput {
    [[vk::location(0)]] float4 frag_color : TEXCOORD0;
};

[shader("fragment")]
float4 scene_frag(FragmentInput fin) : SV_Target0 {
    return fin.frag_color;
}
