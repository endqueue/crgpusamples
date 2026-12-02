// StencilOutline: a shape's outline points (a fan about its centre, in its
// own unit space) turned, scaled and placed, at the draw's depth.

struct Push {
	// x, y: the turn's cosine and sine; z: the scale; w: the depth.
	float4 transform;
	// x, y: the centre in clip space; z: the back buffer's width over its
	// height.
	float4 place;
	float4 color;
};

[[vk::push_constant]] ConstantBuffer<Push> pc : register(b0, space4);

[shader("vertex")]
float4 shape_vert([[vk::location(0)]] float2 position : TEXCOORD0) : SV_Position {
	const float2 p = position * pc.transform.z;
	float2 turned  = float2(p.x * pc.transform.x - p.y * pc.transform.y, p.x * pc.transform.y + p.y * pc.transform.x);
	turned.x /= pc.place.z;
	return float4(turned + pc.place.xy, pc.transform.w, 1.0);
}
