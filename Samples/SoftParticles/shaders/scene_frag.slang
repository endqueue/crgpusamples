// SoftParticles: the opaque scene's colour.

struct FragmentInput {
	[[vk::location(0)]] float4 color : TEXCOORD0;
};

[shader("fragment")]
float4 scene_frag(FragmentInput fin) : SV_Target0 {
	return fin.color;
}
