// nBodyGravity: a particle as a quad facing the viewer, two triangles of
// six vertices an instance, one instance a particle. The original draws a
// point a particle and makes the quad in a geometry shader, which Metal has
// none of (CRGPU_EXT_GEOMETRY_SHADER is 0 there), and reads the particle
// from a structured buffer; here the simulation's buffer is bound as a
// per-instance vertex buffer (32 bytes a particle), so the vertex stage
// reads no storage buffer, which Vulkan allows only with a feature
// (vertexPipelineStoresAndAtomics) unless the buffer is read-only.

struct Constants {
	float4x4 view_projection;
	// The camera's right and up directions (the original's inverse view's
	// first two rows), in xyz.
	float4 camera_right;
	float4 camera_up;
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> cb : register(b0, space0);

static const float PARTICLE_RADIUS = 10.0;

// The original's vertex colour, one for every particle.
static const float4 PARTICLE_COLOR = float4(1.0, 1.0, 0.2, 1.0);

struct VertexInput {
	// The particle's position (per instance).
	[[vk::location(0)]] float4 position : TEXCOORD0;
	// Its velocity, and the length of its acceleration in w (per instance).
	[[vk::location(1)]] float4 velocity : TEXCOORD1;
};

struct VertexOutput {
	[[vk::location(0)]] float2 tex : TEXCOORD0;
	[[vk::location(1)]] float4 color : COLOR0;
	float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput particle_vert(VertexInput vin, uint vertex_id : SV_VertexID) {
	// The original's triangle strip (-1, 1), (1, 1), (-1, -1), (1, -1)
	// drawn as a list of two triangles.
	const float2 corners[6] = { float2(-1, 1), float2(1, 1), float2(-1, -1), float2(-1, -1), float2(1, 1), float2(1, -1) };
	const float2 corner = corners[vertex_id];

	const float3 position = vin.position.xyz + (corner.x * cb.camera_right.xyz + corner.y * cb.camera_up.xyz) * PARTICLE_RADIUS;
	VertexOutput vout;
	vout.position = mul(cb.view_projection, float4(position, 1.0));
	vout.tex = float2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
	vout.color = lerp(float4(1.0, 0.1, 0.1, 1.0), PARTICLE_COLOR, vin.velocity.w / 9.0);
	return vout;
}
