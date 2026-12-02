// Multithreading: the constants both passes read, as the original's
// SceneConstantBuffer in shaders.hlsl. Matrices are column major and
// multiply a column vector (mul(matrix, vector)); main.c writes them so.

module scene_types;

// Must match NUM_LIGHTS in ../main.c.
public static const int NUM_LIGHTS = 3;

public struct LightState {
	public float4 position;
	public float4 direction;
	public float4 color;
	// x: the distance at which it reaches 0; y: over how far it fades in;
	// z: the angle's cosine at which it reaches 0; w: over how much it fades.
	public float4 falloff;
	public float4x4 view;
	public float4x4 projection;
};

public struct SceneConstants {
	public float4x4 model;
	public float4x4 view;
	public float4x4 projection;
	public float4 ambient_color;
	// x: whether the scene pass samples the shadow map (1) or not (0).
	public uint4 flags;
	public LightState lights[NUM_LIGHTS];
};

// The original's VSMain: the vertex in the world (scaled by the model) and
// in clip space, its normal's z flipped as the original flips it.
public struct VertexInput {
	[[vk::location(0)]] public float3 position : POSITION;
	[[vk::location(1)]] public float3 normal : NORMAL;
	[[vk::location(2)]] public float2 uv : TEXCOORD0;
	[[vk::location(3)]] public float3 tangent : TANGENT;
};
