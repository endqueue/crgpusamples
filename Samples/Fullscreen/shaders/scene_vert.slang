// The original's sceneShaders.hlsl, vertex half: a white vertex moved by
// the scene's transform (an orthographic projection of the scene's
// resolution, then the bar's offset across clip space).
struct VertexInput {
    [[vk::location(0)]] float3 in_position : TEXCOORD0;
    [[vk::location(1)]] float4 in_color : TEXCOORD1;
};

struct VertexOutput {
    [[vk::location(0)]] float4 frag_color : TEXCOORD0;
    float4 position : SV_Position;
};

struct SceneConstantBuffer {
    float4x4 transform;
    float4 offset;
};

[[vk::binding(0, 0)]] ConstantBuffer<SceneConstantBuffer> scene : register(b0, space0);

[shader("vertex")]
VertexOutput scene_vert(VertexInput vin) {
    VertexOutput vout;
    vout.position = mul(scene.transform, float4(vin.in_position, 1.0));
    vout.frag_color = vin.in_color;
    return vout;
}
