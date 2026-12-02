// nBodyGravity: one step of the n-body simulation, as the original's
// nBodyGravityCS.hlsl: each thread moves one particle by the pull of every
// other, read a tile of 128 at a time into group-shared memory.
//
// The particles are byte-address buffers, which is what a storage buffer's
// raw view on D3D12 is: 32 bytes a particle, its position (float4) then its
// velocity (float4), read and written at byte offsets. Both buffers hold
// the particles padded with zeroed ones up to a whole number of tiles
// (main.c), so the last tile reads zeros on every backend; the original
// relies on D3D12 returning 0 for a read past a structured buffer's end,
// which Vulkan and Metal don't promise.

static const float SOFTENING_SQUARED = 0.0012500000 * 0.0012500000;
static const float G = 6.67300e-11 * 10000.0;
static const float PARTICLE_MASS = G * 10000.0 * 10000.0;

// Must match BLOCK_SIZE in ../main.c.
static const uint BLOCK_SIZE = 128;

groupshared float4 shared_pos[BLOCK_SIZE];

struct Constants {
	// x: the particles; y: the tiles (dispatched groups).
	uint4 param;
	// x: the step's time; y: the damping.
	float4 paramf;
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> cb : register(b0, space0);
[[vk::binding(1, 0)]] RWByteAddressBuffer old_pos_velo : register(u1, space0);
[[vk::binding(2, 0)]] RWByteAddressBuffer new_pos_velo : register(u2, space0);

// The acceleration of the particle at `bi` gains the pull of `bj`.
void body_body_interaction(inout float3 ai, float4 bj, float4 bi, float mass, int particles) {
	float3 r = bj.xyz - bi.xyz;
	float dist_sqr = dot(r, r);
	dist_sqr += SOFTENING_SQUARED;
	float inv_dist = 1.0 / sqrt(dist_sqr);
	float inv_dist_cube = inv_dist * inv_dist * inv_dist;
	float s = mass * inv_dist_cube * particles;
	ai += r * s;
}

[shader("compute")]
[numthreads(128, 1, 1)]
void nbody_comp(uint3 dispatch_id : SV_DispatchThreadID, uint group_index : SV_GroupIndex) {
	float4 pos = asfloat(old_pos_velo.Load4(dispatch_id.x * 32));
	float4 vel = asfloat(old_pos_velo.Load4(dispatch_id.x * 32 + 16));
	float3 accel = 0;
	const float mass = PARTICLE_MASS;

	for (uint tile = 0; tile < cb.param.y; tile++) {
		shared_pos[group_index] = asfloat(old_pos_velo.Load4((tile * BLOCK_SIZE + group_index) * 32));
		GroupMemoryBarrierWithGroupSync();
		[unroll]
		for (uint counter = 0; counter < BLOCK_SIZE; counter += 8) {
			body_body_interaction(accel, shared_pos[counter], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 1], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 2], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 3], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 4], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 5], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 6], pos, mass, 1);
			body_body_interaction(accel, shared_pos[counter + 7], pos, mass, 1);
		}
		GroupMemoryBarrierWithGroupSync();
	}

	// The padding's zeroed particles pulled towards the origin as though
	// they had mass: taken back out, as the original does for its reads past
	// the end.
	const int too_many_particles = int(cb.param.y * BLOCK_SIZE - cb.param.x);
	body_body_interaction(accel, float4(0, 0, 0, 0), pos, mass, -too_many_particles);

	vel.xyz += accel.xyz * cb.paramf.x;
	vel.xyz *= cb.paramf.y;
	pos.xyz += vel.xyz * cb.paramf.x;

	if (dispatch_id.x < cb.param.x) {
		new_pos_velo.Store4(dispatch_id.x * 32, asuint(pos));
		new_pos_velo.Store4(dispatch_id.x * 32 + 16, asuint(float4(vel.xyz, length(accel))));
	}
}
