// The original's postShaders.hlsl, vertex half: the full-screen quad,
// passed through.
struct VertexInput {
    [[vk::location(0)]] float4 in_position : TEXCOORD0;
    [[vk::location(1)]] float2 in_uv : TEXCOORD1;
};

struct VertexOutput {
    [[vk::location(0)]] float2 frag_uv : TEXCOORD0;
    float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput post_vert(VertexInput vin) {
    VertexOutput vout;
    vout.position = vin.in_position;
    vout.frag_uv = vin.in_uv;
    return vout;
}
