// nBodyGravity: a radial gradient across the particle's quad, as the
// original's PSParticleDraw.

struct FragmentInput {
	[[vk::location(0)]] float2 tex : TEXCOORD0;
	[[vk::location(1)]] float4 color : COLOR0;
};

[shader("fragment")]
float4 particle_frag(FragmentInput fin) : SV_Target {
	float intensity = 0.5 - length(float2(0.5, 0.5) - fin.tex);
	intensity = clamp(intensity, 0.0, 0.5) * 2.0;
	return float4(fin.color.xyz, intensity);
}
