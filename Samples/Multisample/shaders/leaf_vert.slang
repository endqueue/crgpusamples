// Multisample: a leaf's quad (corners at -1 and 1 in its own space) turned,
// scaled and placed, at the draw's depth; its corner handed on as the leaf's
// coordinates.

struct Push {
	// x, y: the turn's cosine and sine; z: the scale; w: the depth.
	float4 transform;
	// x, y: the centre in clip space; z: the back buffer's width over its
	// height; w: 1 for a leaf, 0 for a blade of grass (solid).
	float4 place;
	float4 color;
};

[[vk::push_constant]] ConstantBuffer<Push> pc : register(b0, space4);

struct VertexOut {
	float4 position : SV_Position;
	[[vk::location(0)]] float2 leaf : TEXCOORD0;
};

[shader("vertex")]
VertexOut leaf_vert([[vk::location(0)]] float2 corner : TEXCOORD0) {
	float2 p = corner * pc.transform.z;
	// A blade of grass is a thin, tall quad: its edges are long and steep,
	// what multisampling smooths without alpha.
	if (pc.place.w == 0.0)
		p.x *= 0.04;
	float2 turned  = float2(p.x * pc.transform.x - p.y * pc.transform.y, p.x * pc.transform.y + p.y * pc.transform.x);
	turned.x /= pc.place.z;
	VertexOut o;
	o.position = float4(turned + pc.place.xy, pc.transform.w, 1.0);
	o.leaf     = corner;
	return o;
}
