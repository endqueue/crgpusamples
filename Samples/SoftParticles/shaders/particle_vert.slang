// SoftParticles: one particle a instance, a quad facing the viewer at its
// own depth, rising and starting again from its base as time passes.

struct Push {
	// x: time in seconds; y: the back buffer's width over its height;
	// z: how quickly a particle fades as it nears the scene behind it (0:
	// it doesn't, the hard particles); w: unused.
	float4 params;
};

[[vk::push_constant]] ConstantBuffer<Push> pc : register(b0, space4);

struct VertexInput {
	// The quad's corner, -1 to 1 (per vertex).
	[[vk::location(0)]] float2 corner : TEXCOORD0;
	// x, y: the base; z: the depth; w: the size (per instance).
	[[vk::location(1)]] float4 place : TEXCOORD1;
	// x: where in its rise it starts; y: rises a second; z: how far it rises.
	[[vk::location(2)]] float4 motion : TEXCOORD2;
};

struct VertexOutput {
	[[vk::location(0)]] float2 uv : TEXCOORD0;
	float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput particle_vert(VertexInput vin) {
	const float rise = frac(vin.motion.x + vin.motion.y * pc.params.x) * vin.motion.z;
	const float size = vin.place.w * (0.6 + 0.4 * rise / vin.motion.z);
	VertexOutput vout;
	vout.position = float4(vin.place.x + vin.corner.x * size / pc.params.y, vin.place.y + rise + vin.corner.y * size, vin.place.z, 1.0);
	vout.uv       = vin.corner;
	return vout;
}
