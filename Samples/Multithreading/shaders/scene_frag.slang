// Multithreading: the scene pass's fragment shader, the original's PSMain:
// a normal-mapped diffuse texture lit by three spot lights and an ambient
// colour, the first light's shadow tested with 2x2 percentage-closer
// filtering.

import scene_types;
import scene_common;

// Must match SHADOW_MAP_WIDTH and _HEIGHT in ../main.c (the original's
// window size).
static const float2 SHADOW_MAP_SIZE = float2(1280.0, 720.0);
static const float SHADOW_DEPTH_BIAS = 0.00005;

// The normal map's normal, in the world: the original's CalcPerPixelNormal.
float3 per_pixel_normal(float2 uv, float3 vertex_normal, float3 vertex_tangent) {
	vertex_normal = normalize(vertex_normal);
	vertex_tangent = normalize(vertex_tangent);
	const float3 binormal = normalize(cross(vertex_tangent, vertex_normal));
	float3 bump = normal_map.Sample(sample_wrap, uv).xyz;
	bump = 2.0 * bump - 1.0;
	return bump.x * vertex_tangent + bump.y * binormal + bump.z * vertex_normal;
}

// Diffuse light with distance and angle falloff: the original's
// CalcLightingColor.
float4 lighting(float3 light_position, float3 light_direction, float4 light_color, float4 falloffs, float3 world_position, float3 normal) {
	const float3 to_pixel = world_position - light_position;
	const float dist = length(to_pixel);
	const float dist_falloff = saturate((falloffs.x - dist) / falloffs.y);
	const float3 to_pixel_normalized = to_pixel / dist;
	const float cos_angle = dot(to_pixel_normalized, light_direction / length(light_direction));
	const float angle_falloff = saturate((cos_angle - falloffs.z) / falloffs.w);
	const float n_dot_l = saturate(-dot(to_pixel_normalized, normal));
	return light_color * n_dot_l * dist_falloff * angle_falloff;
}

// How much of the pixel the light reaches, 2x2 percentage-closer filtered:
// the original's CalcUnshadowedAmountPCF2x2.
float unshadowed_amount(int light, float4 world_position) {
	float4 light_space = mul(scene.lights[light].projection, mul(scene.lights[light].view, world_position));
	light_space.xyz /= light_space.w;

	float2 shadow_uv = 0.5 * light_space.xy + 0.5;
	shadow_uv.y = 1.0 - shadow_uv.y;
	const float light_space_depth = light_space.z - SHADOW_DEPTH_BIAS;

	float4 sub_pixel = float4(1.0, 1.0, 1.0, 1.0);
	sub_pixel.xy = frac(SHADOW_MAP_SIZE * shadow_uv);
	sub_pixel.zw = 1.0 - sub_pixel.xy;
	const float4 bilinear_weights = sub_pixel.zxzx * sub_pixel.wwyy;

	const float2 texel = 1.0 / SHADOW_MAP_SIZE;
	float4 depths;
	depths.x = shadow_map.Sample(sample_clamp, shadow_uv).x;
	depths.y = shadow_map.Sample(sample_clamp, shadow_uv + float2(texel.x, 0.0)).x;
	depths.z = shadow_map.Sample(sample_clamp, shadow_uv + float2(0.0, texel.y)).x;
	depths.w = shadow_map.Sample(sample_clamp, shadow_uv + texel).x;

	float4 tests;
	tests.x = depths.x >= light_space_depth ? 1.0 : 0.0;
	tests.y = depths.y >= light_space_depth ? 1.0 : 0.0;
	tests.z = depths.z >= light_space_depth ? 1.0 : 0.0;
	tests.w = depths.w >= light_space_depth ? 1.0 : 0.0;
	return dot(bilinear_weights, tests);
}

[shader("fragment")]
float4 scene_frag(VertexOutput fin) : SV_Target {
	const float4 diffuse = diffuse_map.Sample(sample_wrap, fin.uv);
	const float3 normal = per_pixel_normal(fin.uv, fin.normal, fin.tangent);
	float4 total_light = scene.ambient_color;
	for (int i = 0; i < NUM_LIGHTS; i++) {
		float4 light_pass = lighting(scene.lights[i].position.xyz, scene.lights[i].direction.xyz, scene.lights[i].color, scene.lights[i].falloff,
		                             fin.world_position.xyz, normal);
		if (scene.flags.x != 0 && i == 0)
			light_pass *= unshadowed_amount(i, fin.world_position);
		total_light += light_pass;
	}
	return diffuse * saturate(total_light);
}
