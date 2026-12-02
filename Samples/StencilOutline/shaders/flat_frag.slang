// StencilOutline: the draw's colour.

struct Push {
	float4 transform;
	float4 place;
	float4 color;
};

[[vk::push_constant]] ConstantBuffer<Push> pc : register(b0, space4);

[shader("fragment")]
float4 flat_frag() : SV_Target0 {
	return pc.color;
}
