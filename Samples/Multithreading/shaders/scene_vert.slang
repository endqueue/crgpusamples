// Multithreading: the scene pass's vertex shader, the original's VSMain.

import scene_types;
import scene_common;

[shader("vertex")]
VertexOutput scene_vert(VertexInput vin) {
	float3 normal = vin.normal;
	normal.z *= -1.0;
	const float4 world = mul(scene.model, float4(vin.position, 1.0));
	VertexOutput vout;
	vout.world_position = world;
	vout.position = mul(scene.projection, mul(scene.view, world));
	vout.uv = vin.uv;
	vout.normal = normal;
	vout.tangent = vin.tangent;
	return vout;
}
