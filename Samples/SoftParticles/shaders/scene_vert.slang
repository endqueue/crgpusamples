// SoftParticles: the opaque scene, already in clip space (w 1, so its z is
// its depth), with a colour a vertex.

struct VertexInput {
	[[vk::location(0)]] float3 position : TEXCOORD0;
	[[vk::location(1)]] float4 color : TEXCOORD1;
};

struct VertexOutput {
	[[vk::location(0)]] float4 color : TEXCOORD0;
	float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput scene_vert(VertexInput vin) {
	VertexOutput vout;
	vout.position = float4(vin.position, 1.0);
	vout.color    = vin.color;
	return vout;
}
