// SoftParticles: a round puff, faded where it nears the scene behind it.
// The depth the pass tests against is read here at the pixel, from the
// same image (card A11: a read-only depth attachment, sampled in its pass).

struct Push {
	float4 params;
};

[[vk::push_constant]] ConstantBuffer<Push> pc : register(b0, space4);

[[vk::binding(0, 0)]] Texture2D<float> scene_depth : register(t0, space0);

struct FragmentInput {
	[[vk::location(0)]] float2 uv : TEXCOORD0;
	float4 position : SV_Position;
};

[shader("fragment")]
float4 particle_frag(FragmentInput fin) : SV_Target0 {
	const float radial = saturate(1.0 - length(fin.uv));
	float alpha        = sqrt(radial) * 0.75;
	if (pc.params.z > 0.0) {
		// The depth test kept only fragments in front of the scene, so the
		// gap is positive: the nearer the scene, the fainter the puff.
		const float scene = scene_depth.Load(int3(int2(fin.position.xy), 0));
		alpha *= saturate((scene - fin.position.z) * pc.params.z);
	}
	return float4(0.92, 0.86, 0.78, alpha);
}
