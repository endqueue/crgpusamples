// Multisample: a leaf cut out of its quad by its alpha, which alpha to
// coverage turns into the share of the pixel's samples the fragment covers:
// a soft edge where a hard alpha test would leave stairs. A blade of grass
// (place.w 0) is the quad itself, solid: its edges are geometry, smoothed by
// the samples alone.

struct Push {
	float4 transform;
	float4 place;
	float4 color;
};

[[vk::push_constant]] ConstantBuffer<Push> pc : register(b0, space4);

[shader("fragment")]
float4 leaf_frag([[vk::location(0)]] float2 leaf : TEXCOORD0) : SV_Target0 {
	if (pc.place.w == 0.0)
		return pc.color;
	// The leaf: widest across its middle, pointed at both ends, along y.
	const float half_width = 0.55 * (1.0 - leaf.y * leaf.y);
	const float across     = abs(leaf.x) / max(half_width, 0.001);
	// Alpha falls from 1 to 0 over the outer fifth of the half width.
	float alpha = saturate((1.0 - across) * 5.0);
	// Slits between the veins, angled from the midrib, cut out softly.
	const float vein = frac((leaf.y + abs(leaf.x) * 0.9) * 4.0);
	if (abs(leaf.x) > 0.06)
		alpha *= saturate(abs(vein - 0.5) * 8.0 - 0.6);
	// Darker towards the midrib.
	const float shade = 0.75 + 0.25 * saturate(across);
	return float4(pc.color.rgb * shade, alpha);
}
