// Multithreading: the shadow pass's vertex shader, the scene's from the
// first light: the original's VSMain with the shadow pass's constants. Its
// set holds the constants alone (the shadow pass binds no textures).

import scene_types;

[[vk::binding(0, 0)]] ConstantBuffer<SceneConstants> shadow : register(b0, space0);

struct ShadowOutput {
	float4 position : SV_Position;
};

[shader("vertex")]
ShadowOutput shadow_vert(VertexInput vin) {
	ShadowOutput vout;
	vout.position = mul(shadow.projection, mul(shadow.view, mul(shadow.model, float4(vin.position, 1.0))));
	return vout;
}
