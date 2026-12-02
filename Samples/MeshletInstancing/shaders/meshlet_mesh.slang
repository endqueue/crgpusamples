// The mesh shader of Microsoft's MeshletInstancing (MeshletMS.hlsl): one
// threadgroup a meshlet of one instance, except the last meshlet of the
// subset, of which as many instances as fit share one threadgroup
// ("packed"), so its small meshlet doesn't waste a whole group an instance.
// 128/64/126 are the meshlet generator's limits across the
// D3D12MeshShaders family, not a Carrottus GPU constraint.
static const uint MAX_VERTICES = 64;
static const uint MAX_PRIMITIVES = 126;

struct Meshlet {
	uint vert_count;
	uint vert_offset;
	uint prim_count;
	uint prim_offset;
};

// Byte-address buffers (a storage buffer's raw UAV on D3D12), read at byte
// offsets computed by hand, as MeshletRender's: the vertices are packed at
// 24 bytes (two float3), which a float3 struct would pad to 32 in std430.
[[vk::binding(0, 0)]] RWByteAddressBuffer vertices : register(u0, space0);
[[vk::binding(1, 0)]] RWByteAddressBuffer meshlets : register(u1, space0);
[[vk::binding(2, 0)]] RWByteAddressBuffer unique_vertex_indices : register(u2, space0);
[[vk::binding(3, 0)]] RWByteAddressBuffer primitive_indices : register(u3, space0);
// The instances: two column-major float4x4 each, 128 bytes, as main.c's
// Instance.
[[vk::binding(4, 0)]] RWByteAddressBuffer instances : register(u4, space0);

struct Globals {
	float4x4 view;
	float4x4 view_proj;
	uint draw_meshlets;
};

[[vk::binding(0, 1)]] ConstantBuffer<Globals> globals : register(b0, space1);

// The original's two root constant blocks (DrawParams, MeshInfo) in one push
// constant block.
struct PushConstants {
	uint index_bytes;
	uint meshlet_count;  // the subset's meshlets
	uint meshlet_offset; // the subset's first meshlet in the meshlet buffer
	uint instance_count; // this dispatch's instances
	uint instance_offset; // this dispatch's first instance
};

[[vk::push_constant]] ConstantBuffer<PushConstants> pc : register(b0, space4);

struct VertexOutput {
	[[vk::location(0)]] float3 position_vs : TEXCOORD0;
	[[vk::location(1)]] float3 normal : TEXCOORD1;
	[[vk::location(2)]] nointerpolation uint meshlet_index : TEXCOORD2;
	float4 position : SV_Position;
};

Meshlet get_meshlet(uint index) {
	uint4 words = meshlets.Load4(index * 16u);
	Meshlet m;
	m.vert_count  = words.x;
	m.vert_offset = words.y;
	m.prim_count  = words.z;
	m.prim_offset = words.w;
	return m;
}

uint3 unpack_primitive(uint primitive) {
	return uint3(primitive & 0x3FFu, (primitive >> 10) & 0x3FFu, (primitive >> 20) & 0x3FFu);
}

uint3 get_primitive(Meshlet m, uint index) {
	return unpack_primitive(primitive_indices.Load((m.prim_offset + index) * 4u));
}

uint get_vertex_index(Meshlet m, uint local_index) {
	local_index = m.vert_offset + local_index;
	if (pc.index_bytes == 4u) {
		return unique_vertex_indices.Load(local_index * 4u);
	} else {
		uint word_offset = local_index & 1u;
		uint index_pair  = unique_vertex_indices.Load((local_index / 2u) * 4u);
		return (index_pair >> (word_offset * 16u)) & 0xFFFFu;
	}
}

float4x4 load_matrix(uint offset) {
	// Stored column major: four columns, each a row of the transposed matrix.
	float4 c0 = asfloat(instances.Load4(offset));
	float4 c1 = asfloat(instances.Load4(offset + 16u));
	float4 c2 = asfloat(instances.Load4(offset + 32u));
	float4 c3 = asfloat(instances.Load4(offset + 48u));
	return transpose(float4x4(c0, c1, c2, c3));
}

VertexOutput get_vertex_attributes(uint meshlet_index, uint vertex_index, uint instance_index) {
	uint instance_base       = (pc.instance_offset + instance_index) * 128u;
	float4x4 world           = load_matrix(instance_base);
	float4x4 world_inv_trans = load_matrix(instance_base + 64u);
	float3 position          = asfloat(vertices.Load3(vertex_index * 24u));
	float3 normal            = asfloat(vertices.Load3(vertex_index * 24u + 12u));

	float4 position_ws = mul(world, float4(position, 1.0));

	VertexOutput v;
	v.position_vs   = mul(globals.view, position_ws).xyz;
	v.position      = mul(globals.view_proj, position_ws);
	v.normal        = mul(world_inv_trans, float4(normal, 0.0)).xyz;
	v.meshlet_index = meshlet_index;
	return v;
}

[shader("mesh")]
[numthreads(128, 1, 1)]
[outputtopology("triangle")]
void meshlet_mesh(
	uint3 group_id : SV_GroupID,
	uint gtid : SV_GroupIndex,
	OutputVertices<VertexOutput, MAX_VERTICES> out_vertices,
	OutputIndices<uint3, MAX_PRIMITIVES> out_triangles) {
	uint gid = group_id.x;

	uint meshlet_index = gid / pc.instance_count;
	// The original reads Meshlets[meshletIndex], leaving the subset's offset
	// unread (its one-subset file starts at 0); here it is added.
	Meshlet m = get_meshlet(pc.meshlet_offset + meshlet_index);

	// One instance a threadgroup, but for the subset's last meshlet.
	uint start_instance = gid % pc.instance_count;
	uint instance_count = 1u;

	if (meshlet_index == pc.meshlet_count - 1u) {
		uint instances_per_group  = min(MAX_VERTICES / m.vert_count, MAX_PRIMITIVES / m.prim_count);
		uint unpacked_group_count = (pc.meshlet_count - 1u) * pc.instance_count;
		uint packed_index         = gid - unpacked_group_count;
		start_instance            = packed_index * instances_per_group;
		instance_count            = min(pc.instance_count - start_instance, instances_per_group);
	}

	uint vert_count = m.vert_count * instance_count;
	uint prim_count = m.prim_count * instance_count;

	SetMeshOutputCounts(vert_count, prim_count);

	if (gtid < vert_count) {
		uint read_index  = gtid % m.vert_count; // wrapped for packed instances
		uint instance_id = gtid / m.vert_count; // within this group's instances
		uint vertex      = get_vertex_index(m, read_index);
		out_vertices[gtid] = get_vertex_attributes(meshlet_index, vertex, start_instance + instance_id);
	}

	if (gtid < prim_count) {
		uint read_index  = gtid % m.prim_count;
		uint instance_id = gtid / m.prim_count;
		// Offset to this instance's copy of the meshlet's vertices.
		out_triangles[gtid] = get_primitive(m, read_index) + m.vert_count * instance_id;
	}
}
