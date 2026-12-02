// Multithreading: the scene pass's bindings, declared whole by both of its
// stages (a set's layout is declared the same by every shader reading it).
//
// Set 0, a frame slot's: the constants, the shadow map, the wrapping
// sampler for the textures and the clamping one for the shadow map.
// Set 1, a draw's: its diffuse and normal textures.

module scene_common;

import scene_types;

[[vk::binding(0, 0)]] public ConstantBuffer<SceneConstants> scene : register(b0, space0);
[[vk::binding(1, 0)]] public Texture2D<float4> shadow_map : register(t1, space0);
[[vk::binding(2, 0)]] public SamplerState sample_wrap : register(s2, space0);
[[vk::binding(3, 0)]] public SamplerState sample_clamp : register(s3, space0);
[[vk::binding(0, 1)]] public Texture2D<float4> diffuse_map : register(t0, space1);
[[vk::binding(1, 1)]] public Texture2D<float4> normal_map : register(t1, space1);

public struct VertexOutput {
	[[vk::location(0)]] public float4 world_position : POSITION;
	[[vk::location(1)]] public float2 uv : TEXCOORD0;
	[[vk::location(2)]] public float3 normal : NORMAL;
	[[vk::location(3)]] public float3 tangent : TANGENT;
	public float4 position : SV_Position;
};
