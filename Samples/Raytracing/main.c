//
// Carrottus GPU port of D3D12Raytracing's three tutorials from Microsoft's
// DirectX-Graphics-Samples, as one sample with three modes (--mode), over
// the samples' framework (Framework/: the window, the device, the swap
// chain, frames in flight):
// - hello:      D3D12RaytracingHelloWorld, a triangle ray traced in screen
//               space inside a stencil window.
// - lighting:   D3D12RaytracingSimpleLighting, a cube under a point light,
//               the camera and the light going round it.
// - procedural: D3D12RaytracingProceduralGeometry, analytic, volumetric and
//               signed distance primitives as procedural candidates, over a
//               reflective ground plane, with shadow and reflection rays.
//
// The originals use DXR 1.0 ray tracing pipelines. Carrottus GPU has no pipeline
// EXT (card S12), so each mode traces with inline ray queries
// (CRGPU_EXT_RAY_QUERY) in one compute shader, the original's ray
// generation, miss, closest-hit and intersection shaders becoming functions
// of it. The trace writes an image the window's size, which a small pass
// then draws onto the back buffer. See ../../README.md.
//
// The acceleration structures are built once, at start: bottom levels over
// the originals' vertex and index data (and AABBs), a top level over their
// instances. The instances are written in the device's own layout
// (crgpu_device_get_acceleration_structure_instance_layout()): by
// crgpu_device_write_acceleration_structure_instances() on the CPU, and in the
// procedural mode one of the two by a compute shader too, the sample's own
// writer for the layout's kind, so that both writers run. Each frame then
// pushes its camera and light, traces and presents, and creates nothing.
//
// Frames in flight share the one output image, as the originals' frames
// share their one output UAV: each frame's trace is ordered after the last
// frame's present pass by the barrier that hands the image back, on the one
// queue. A resize makes the output again at the new size, with nothing in
// flight. The animation (C, G and L in the procedural mode) steps by the
// framework's time, the fixed 1/60 s under --frames.
//

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "rt_hello_comp.shader.h"
#include "rt_lighting_comp.shader.h"
#include "rt_procedural_comp.shader.h"
#include "rt_instances_row64_comp.shader.h"
#include "rt_instances_col72_comp.shader.h"
#include "rt_present_vert.shader.h"
#include "rt_present_frag.shader.h"

#if !CRGPU_EXT_RAY_QUERY
#error "Raytracing needs CRGPU_EXT_RAY_QUERY, which every backend has"
#endif

// The trace shaders' [numthreads(8, 8, 1)].
#define TRACE_GROUP_SIZE 8u
// What the sample's descriptor sets hold together, with room to spare.
#define MAX_DESCRIPTORS 32u

#define RT_PI 3.14159265358979323846f

typedef enum RtMode {
	RT_MODE_HELLO,
	RT_MODE_LIGHTING,
	RT_MODE_PROCEDURAL
} RtMode;

// ---------------------------------------------------------------------------
// What the shaders read, laid out as they declare it: every member a 16-byte
// row, so the layout is the same in a constant buffer on every target.
// ---------------------------------------------------------------------------

// rt_hello_comp.slang's Frame: pushed.
typedef struct RtHelloFrame {
	float viewport[4]; // left, top, right, bottom
	float stencil[4];
} RtHelloFrame;

// rt_lighting_comp.slang's Scene: written once.
typedef struct RtLightingScene {
	float light_ambient[4];
	float light_diffuse[4];
	float albedo[4];
	uint32_t offsets[4]; // the vertices' and indices' byte offsets in the geometry buffer
} RtLightingScene;

// rt_lighting_comp.slang's Frame: pushed every frame.
typedef struct RtLightingFrame {
	float projection_to_world[16]; // rows
	float camera_position[4];
	float light_position[4];
} RtLightingFrame;

// rt_procedural_comp.slang's Material (the original's PrimitiveConstantBuffer).
typedef struct RtMaterial {
	float albedo[4];
	float coefficients[4]; // reflectance, diffuse, specular, specular power
	float step_scale[4];   // x: the signed distance step scale
} RtMaterial;

// rt_procedural_comp.slang's Primitive: the transform from the primitive's
// local space to the bottom level's, and its intersection test.
typedef struct RtPrimitive {
	float center[4]; // its AABB's centre
	float scale[4];  // w: 1 if it turns with the animation
	uint32_t kind[4]; // the intersection kind, the primitive type
} RtPrimitive;

// The AABB bottom level's geometries, one AABB each: PRIMITIVE_COUNT in
// rt_procedural_comp.slang.
#define RT_PROCEDURAL_PRIMITIVE_COUNT 10u

// rt_procedural_comp.slang's Scene: written once.
typedef struct RtProceduralScene {
	float light_ambient[4];
	float light_diffuse[4];
	uint32_t offsets[4]; // the plane's vertices' and indices' byte offsets in the geometry buffer
	RtMaterial plane;
	RtMaterial materials[RT_PROCEDURAL_PRIMITIVE_COUNT];
	RtPrimitive primitives[RT_PROCEDURAL_PRIMITIVE_COUNT];
} RtProceduralScene;

// rt_procedural_comp.slang's Frame: pushed every frame.
typedef struct RtProceduralFrame {
	float projection_to_world[16]; // rows
	float camera_position[4];
	float light_position[4];
	float time[4]; // x: the geometry's animation time
} RtProceduralFrame;

// rt_instances_*_comp.slang's Instance: one portable instance, pushed to
// the GPU writer.
typedef struct RtWriterInstance {
	float rows[12];
	uint32_t user_index;
	uint32_t mask;
	uint32_t table_offset;
	uint32_t flags;
	uint32_t reference_low;
	uint32_t reference_high;
	uint32_t out_offset;
	uint32_t padding;
} RtWriterInstance;

// What the shaders declare, checked at compile time: an array of -1
// elements doesn't compile. (MSVC's C has no _Static_assert before C11.)
#define RT_CHECK(name, condition) typedef char rt_check_##name[(condition) ? 1 : -1]
RT_CHECK(hello_frame, sizeof(RtHelloFrame) == 32);
RT_CHECK(lighting_scene, sizeof(RtLightingScene) == 64);
RT_CHECK(lighting_frame, sizeof(RtLightingFrame) == 96);
RT_CHECK(material, sizeof(RtMaterial) == 48);
RT_CHECK(primitive, sizeof(RtPrimitive) == 48);
RT_CHECK(procedural_scene, sizeof(RtProceduralScene) == 48 + 48 + 96 * RT_PROCEDURAL_PRIMITIVE_COUNT);
RT_CHECK(procedural_frame, sizeof(RtProceduralFrame) == 112);
RT_CHECK(writer_instance, sizeof(RtWriterInstance) == 80);

// The originals' Vertex: a position and, for the lighting and procedural
// modes, a normal. Positions are what the bottom levels are built from.
typedef struct RtVertex {
	float position[3];
	float normal[3];
} RtVertex;

// ---------------------------------------------------------------------------
// Math: DirectXMath's conventions, as the originals use them. A matrix is
// 16 floats, row-major, and multiplies a row vector on its left (v * M);
// the views and projections are left-handed.
// ---------------------------------------------------------------------------

typedef struct Vec3 {
	float x, y, z;
} Vec3;

static Vec3 vec3(float x, float y, float z) {
	Vec3 v = {x, y, z};
	return v;
}

static Vec3 vec3_sub(Vec3 a, Vec3 b) {
	return vec3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static float vec3_dot(Vec3 a, Vec3 b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Vec3 vec3_cross(Vec3 a, Vec3 b) {
	return vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static Vec3 vec3_normalize(Vec3 v) {
	const float length = sqrtf(vec3_dot(v, v));
	return length > 0.0f ? vec3(v.x / length, v.y / length, v.z / length) : v;
}

// v * XMMatrixRotationY(angle).
static Vec3 vec3_rotate_y(Vec3 v, float angle) {
	const float c = cosf(angle);
	const float s = sinf(angle);
	return vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

static void mat4_multiply(const float a[16], const float b[16], float out[16]) {
	float result[16];
	for (int row = 0; row < 4; ++row)
		for (int col = 0; col < 4; ++col) {
			float sum = 0.0f;
			for (int k = 0; k < 4; ++k)
				sum += a[row * 4 + k] * b[k * 4 + col];
			result[row * 4 + col] = sum;
		}
	memcpy(out, result, sizeof(result));
}

// XMMatrixLookAtLH.
static void mat4_look_at_lh(Vec3 eye, Vec3 at, Vec3 up, float out[16]) {
	const Vec3 z = vec3_normalize(vec3_sub(at, eye));
	const Vec3 x = vec3_normalize(vec3_cross(up, z));
	const Vec3 y = vec3_cross(z, x);
	const float m[16] = {
	    x.x, y.x, z.x, 0.0f,
	    x.y, y.y, z.y, 0.0f,
	    x.z, y.z, z.z, 0.0f,
	    -vec3_dot(x, eye), -vec3_dot(y, eye), -vec3_dot(z, eye), 1.0f,
	};
	memcpy(out, m, sizeof(m));
}

// XMMatrixPerspectiveFovLH.
static void mat4_perspective_fov_lh(float fov_y, float aspect, float z_near, float z_far, float out[16]) {
	const float h     = 1.0f / tanf(0.5f * fov_y);
	const float w     = h / aspect;
	const float range = z_far / (z_far - z_near);
	const float m[16] = {
	    w, 0.0f, 0.0f, 0.0f,
	    0.0f, h, 0.0f, 0.0f,
	    0.0f, 0.0f, range, 1.0f,
	    0.0f, 0.0f, -range * z_near, 0.0f,
	};
	memcpy(out, m, sizeof(m));
}

// The inverse of [m], by cofactors; false, [out] untouched, if it has none.
static bool mat4_inverse(const float m[16], float out[16]) {
	float inv[16];
	inv[0]  = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
	inv[4]  = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
	inv[8]  = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
	inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
	inv[1]  = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
	inv[5]  = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
	inv[9]  = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
	inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
	inv[2]  = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
	inv[6]  = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
	inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
	inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
	inv[3]  = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
	inv[7]  = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
	inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
	inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
	const float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
	if (det == 0.0f)
		return false;
	for (int i = 0; i < 16; ++i)
		out[i] = inv[i] / det;
	return true;
}

// The originals' camera: an eye, the point it looks at and its up.
typedef struct Camera {
	Vec3 eye;
	Vec3 at;
	Vec3 up;
} Camera;

// The originals' InitializeScene: the eye at [eye] looking at the origin,
// up square to the view and the x axis, then all of it turned 45 degrees
// about y.
static Camera camera_init(Vec3 eye) {
	Camera camera;
	camera.eye           = eye;
	camera.at            = vec3(0.0f, 0.0f, 0.0f);
	const Vec3 direction = vec3_normalize(vec3_sub(camera.at, camera.eye));
	camera.up            = vec3_normalize(vec3_cross(direction, vec3(1.0f, 0.0f, 0.0f)));
	camera.eye           = vec3_rotate_y(camera.eye, 45.0f * RT_PI / 180.0f);
	camera.up            = vec3_rotate_y(camera.up, 45.0f * RT_PI / 180.0f);
	return camera;
}

static void camera_rotate_y(Camera *camera, float angle) {
	camera->eye = vec3_rotate_y(camera->eye, angle);
	camera->up  = vec3_rotate_y(camera->up, angle);
	camera->at  = vec3_rotate_y(camera->at, angle);
}

// The originals' UpdateCameraMatrices: the inverse of the view-projection,
// its rows, for the shader's unprojection. A 45 degree field of view.
static void camera_projection_to_world(const Camera *camera, float aspect, float z_near, float z_far, float out_rows[16]) {
	float view[16];
	float projection[16];
	float view_projection[16];
	mat4_look_at_lh(camera->eye, camera->at, camera->up, view);
	mat4_perspective_fov_lh(45.0f * RT_PI / 180.0f, aspect, z_near, z_far, projection);
	mat4_multiply(view, projection, view_projection);
	if (!mat4_inverse(view_projection, out_rows))
		memset(out_rows, 0, sizeof(float) * 16);
}

static void vec4_set(float out[4], float x, float y, float z, float w) {
	out[0] = x;
	out[1] = y;
	out[2] = z;
	out[3] = w;
}

// ---------------------------------------------------------------------------
// Everything the sample makes, NULL until made. rt_destroy() destroys
// whatever exists: every destroy call takes NULL.
// ---------------------------------------------------------------------------

typedef struct RtSample {
	RtMode mode;
	sample_app *app;
	crgpu_device device;
	CRGPU_SHADER_FORMAT shader_format;
	CRGPU_RAY_QUERY_LIMITS limits;
	crgpu_acceleration_structure_instance_layout instance_layout;

	// The trace's output, and the pass that draws it onto the back buffer.
	crgpu_image output;
	crgpu_image_view output_view;
	crgpu_shader_module present_vert;
	crgpu_shader_module present_frag;
	crgpu_descriptor_set_layout present_layout;
	crgpu_descriptor_pool present_pool;
	crgpu_descriptor_set present_set;
	crgpu_graphics_pipeline present_pipeline;

	// The trace: its compute pipeline and set, the scene's constants, the
	// geometry the bottom levels were built from, and the levels.
	crgpu_shader_module trace_module;
	crgpu_descriptor_set_layout trace_layout;
	crgpu_descriptor_pool trace_pool;
	crgpu_descriptor_set trace_set;
	crgpu_compute_pipeline trace_pipeline;
	crgpu_buffer scene;
	crgpu_buffer geometry;
	uint64_t geometry_size;
	crgpu_acceleration_structure bottoms[2];
	uint32_t bottom_count;
	crgpu_acceleration_structure top;

	// Used only by the setup submission, destroyed once it completes (a
	// build's inputs and scratch live until then).
	crgpu_buffer staging_geometry;
	crgpu_buffer staging_instances;
	crgpu_buffer instances;
	crgpu_buffer scratch;
	crgpu_shader_module writer_module;
	crgpu_descriptor_set_layout writer_layout;
	crgpu_descriptor_pool writer_pool;
	crgpu_descriptor_set writer_set;
	crgpu_compute_pipeline writer_pipeline;

	// The animation: the originals' cameras and lights, and the procedural
	// original's switches (C, G, L) and their defaults; the lighting
	// original turns its camera and light always.
	Camera camera;
	Vec3 light;
	bool animate_camera;
	bool animate_geometry;
	bool animate_light;
	float geometry_time;
} RtSample;

// What the setup submission alone used. The queue is idle.
static void rt_destroy_setup_objects(RtSample *s) {
	crgpu_compute_pipeline_destroy(s->writer_pipeline);
	crgpu_descriptor_pool_destroy(s->writer_pool);
	crgpu_descriptor_set_layout_destroy(s->writer_layout);
	crgpu_shader_module_destroy(s->writer_module);
	crgpu_buffer_destroy(s->scratch);
	crgpu_buffer_destroy(s->instances);
	crgpu_buffer_destroy(s->staging_instances);
	crgpu_buffer_destroy(s->staging_geometry);
	s->writer_pipeline   = NULL;
	s->writer_pool       = NULL;
	s->writer_set        = NULL;
	s->writer_layout     = NULL;
	s->writer_module     = NULL;
	s->scratch           = NULL;
	s->instances         = NULL;
	s->staging_instances = NULL;
	s->staging_geometry  = NULL;
}

static void rt_destroy(RtSample *s) {
	rt_destroy_setup_objects(s);
	// The top level before the bottom levels it was built over.
	crgpu_acceleration_structure_destroy(s->top);
	for (uint32_t i = 0; i < 2; ++i)
		crgpu_acceleration_structure_destroy(s->bottoms[i]);
	crgpu_buffer_destroy(s->geometry);
	crgpu_buffer_destroy(s->scene);
	crgpu_compute_pipeline_destroy(s->trace_pipeline);
	crgpu_descriptor_pool_destroy(s->trace_pool);
	crgpu_descriptor_set_layout_destroy(s->trace_layout);
	crgpu_shader_module_destroy(s->trace_module);
	crgpu_graphics_pipeline_destroy(s->present_pipeline);
	crgpu_descriptor_pool_destroy(s->present_pool);
	crgpu_descriptor_set_layout_destroy(s->present_layout);
	crgpu_shader_module_destroy(s->present_frag);
	crgpu_shader_module_destroy(s->present_vert);
	crgpu_image_view_destroy(s->output_view);
	crgpu_image_destroy(s->output);
}

// ---------------------------------------------------------------------------
// Helpers. Each prints what failed and returns NULL or false.
// ---------------------------------------------------------------------------

static crgpu_buffer create_buffer(crgpu_device device, CRGPU_MEMORY_KIND kind, CRGPU_BUFFER_USAGE usage, uint64_t size, const char *name) {
	const crgpu_buffer_desc desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = usage,
	    .memory_kind = kind,
	    .size        = size,
	    .debug_name  = name,
	};
	crgpu_buffer buffer   = NULL;
	const CR_RESULT result = crgpu_buffer_create(device, &desc, &buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_create failed for %s: %s\n", name, cr_result_str(result));
		return NULL;
	}
	return buffer;
}

// [size] bytes of [data] copied into [buffer], which is mapped memory.
static bool fill_buffer(crgpu_buffer buffer, const void *data, uint64_t size) {
	void *mapped = NULL;
	if (CR_FAILED(crgpu_buffer_map(buffer, 0, size, &mapped)) || !mapped) {
		fprintf(stderr, "crgpu_buffer_map failed\n");
		return false;
	}
	memcpy(mapped, data, (size_t)size);
	crgpu_buffer_flush(buffer, 0, size);
	crgpu_buffer_unmap(buffer);
	return true;
}

static crgpu_buffer_barrier buffer_barrier(crgpu_buffer buffer, CRGPU_RESOURCE_STATE before, CRGPU_RESOURCE_STATE after) {
	const crgpu_buffer_barrier barrier = {
	    .base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
	    .buffer       = buffer,
	    .state_before = before,
	    .state_after  = after,
	};
	return barrier;
}

static crgpu_acceleration_structure_barrier structure_barrier(crgpu_acceleration_structure structure, CRGPU_ACCELERATION_STRUCTURE_ACCESS before,
                                                                CRGPU_ACCELERATION_STRUCTURE_ACCESS after) {
	const crgpu_acceleration_structure_barrier barrier = {
	    .base          = {CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_BARRIER, NULL},
	    .structure     = structure,
	    .access_before = before,
	    .access_after  = after,
	};
	return barrier;
}

// [value] rounded up to [alignment], a power of two; false if that doesn't
// fit in 64 bits.
static bool align_up(uint64_t value, uint64_t alignment, uint64_t *out) {
	if (value > UINT64_MAX - (alignment - 1))
		return false;
	*out = (value + alignment - 1) & ~(alignment - 1);
	return true;
}

// A descriptor set layout of [count] bindings 0 to count - 1, of [types],
// read by [stages], with its pool of one set and the set. False, printed,
// on failure; what was made is in the out parameters for rt_destroy().
static bool create_set(crgpu_device device, const CRGPU_DESCRIPTOR_TYPE *types, uint32_t count, CRGPU_SHADER_STAGE stages,
                       crgpu_descriptor_set_layout *out_layout, crgpu_descriptor_pool *out_pool, crgpu_descriptor_set *out_set) {
	crgpu_descriptor_set_layout_desc layout_desc = {.base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL}, .binding_count = count};
	crgpu_descriptor_pool_desc pool_desc         = {.base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL}, .max_sets = 1};
	for (uint32_t i = 0; i < count; ++i) {
		layout_desc.bindings[i].binding         = i;
		layout_desc.bindings[i].descriptor_type = types[i];
		layout_desc.bindings[i].count           = 1;
		layout_desc.bindings[i].stage_flags     = stages;
		// One pool size per type, every binding of it counted.
		uint32_t p = 0;
		while (p < pool_desc.pool_size_count && pool_desc.pool_sizes[p].descriptor_type != types[i])
			++p;
		if (p == pool_desc.pool_size_count) {
			pool_desc.pool_sizes[p].descriptor_type = types[i];
			++pool_desc.pool_size_count;
		}
		++pool_desc.pool_sizes[p].count;
	}
	CR_RESULT result = crgpu_descriptor_set_layout_create(device, &layout_desc, out_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create failed: %s\n", cr_result_str(result));
		return false;
	}
	result = crgpu_descriptor_pool_create(device, &pool_desc, out_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create failed: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_set_desc set_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
	    .pool        = *out_pool,
	    .set_layouts = {*out_layout},
	    .set_count   = 1,
	};
	result = crgpu_descriptor_set_create(device, &set_desc, out_set);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_create failed: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static crgpu_compute_pipeline create_compute_pipeline(crgpu_device device, crgpu_shader_module module, crgpu_descriptor_set_layout layout,
                                                        uint32_t push_bytes) {
	const crgpu_compute_pipeline_desc desc = {
	    .base                        = {CR_STRUCT_TYPE_GPU_COMPUTE_PIPELINE_DESC, NULL},
	    .compute_module              = module,
	    .descriptor_set_layouts      = {layout},
	    .descriptor_set_layout_count = 1,
	    .push_constant_ranges        = {{.stage_flags = CRGPU_SHADER_STAGE_COMPUTE, .offset = 0, .size = push_bytes}},
	    .push_constant_range_count   = 1,
	};
	crgpu_compute_pipeline pipeline = NULL;
	const CR_RESULT result           = crgpu_compute_pipeline_create(device, &desc, &pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_compute_pipeline_create failed: %s\n", cr_result_str(result));
		return NULL;
	}
	return pipeline;
}

// ---------------------------------------------------------------------------
// The window, the device and what every mode has: the output image and the
// pass that presents it.
// ---------------------------------------------------------------------------

static const char *mode_title(RtMode mode) {
	switch (mode) {
	case RT_MODE_HELLO:
		return "Hello World";
	case RT_MODE_LIGHTING:
		return "Simple Lighting";
	case RT_MODE_PROCEDURAL:
		return "Procedural Geometry";
	}
	return "";
}

// What the sample reads of the device the framework made: the adapter's
// ray query limits (the scratch alignment the builds keep), and the
// instance layout.
static bool rt_read_device(RtSample *s) {
	s->device        = sample_device(s->app);
	s->shader_format = sample_shader_format(s->app);
	memset(&s->limits, 0, sizeof(s->limits));
	s->limits.base.type                         = CR_STRUCT_TYPE_GPU_RAY_QUERY_LIMITS;
	CRGPU_ADAPTER_PROPERTIES adapter_properties = {.base = {CR_STRUCT_TYPE_GPU_ADAPTER_PROPERTIES, &s->limits.base}};
	CR_RESULT result                            = crgpu_adapter_get_properties(sample_adapter(s->app), &adapter_properties);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_adapter_get_properties failed: %s\n", cr_result_str(result));
		return false;
	}
	result = crgpu_device_get_acceleration_structure_instance_layout(s->device, &s->instance_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_device_get_acceleration_structure_instance_layout failed: %s\n", cr_result_str(result));
		return false;
	}
	printf("Instances: %u bytes each (%s), at %u-byte alignment\n", s->instance_layout.size,
	       s->instance_layout.kind == CRGPU_ACCELERATION_STRUCTURE_INSTANCE_LAYOUT_COLUMN_MAJOR_72 ? "column major, Metal's" : "row major",
	       s->instance_layout.alignment);
	return true;
}

// The trace's output at the back buffers' size, and its view. Made again
// on a resize.
static bool rt_create_output_image(RtSample *s, uint32_t width, uint32_t height) {
	crgpu_image_view_destroy(s->output_view);
	crgpu_image_destroy(s->output);
	s->output_view                    = NULL;
	s->output                         = NULL;
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_STORAGE | CRGPU_IMAGE_USAGE_SAMPLED,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = CRGPU_FORMAT_R8G8B8A8_UNORM,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .debug_name   = "trace output",
	};
	if (CR_FAILED(crgpu_image_create(s->device, &image_desc, &s->output))) {
		fprintf(stderr, "crgpu_image_create (trace output) failed\n");
		return false;
	}
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = s->output,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = 0x1 /* COLOR, Vulkan-aligned - see crgpu.h */, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	if (CR_FAILED(crgpu_image_view_create(s->output, &view_desc, &s->output_view))) {
		fprintf(stderr, "crgpu_image_view_create (trace output) failed\n");
		return false;
	}
	return true;
}

// The present set's image, and the trace set's once it exists.
static void rt_write_output_descriptors(RtSample *s) {
	const crgpu_descriptor_image_info present_info = {.image_view = s->output_view, .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY};
	const crgpu_descriptor_image_info trace_info   = {.image_view = s->output_view, .image_layout = CRGPU_IMAGE_LAYOUT_GENERAL};
	const crgpu_write_descriptor_set writes[2]     = {
        {
            .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
            .dst_set          = s->present_set,
            .dst_binding      = 0,
            .descriptor_count = 1,
            .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .image_info       = &present_info,
        },
        {
            .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
            .dst_set          = s->trace_set,
            .dst_binding      = 1,
            .descriptor_count = 1,
            .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .image_info       = &trace_info,
        },
    };
	crgpu_device_update_descriptor_sets(s->device, writes, s->trace_set ? 2u : 1u);
}

// The image the trace writes, the window's size, as the originals' output
// texture (R8G8B8A8_UNORM, written as a storage image), and the pass that
// draws it onto the back buffer: one triangle over the whole target, each
// pixel loading its texel.
static bool rt_create_output(RtSample *s) {
	if (!rt_create_output_image(s, sample_width(s->app), sample_height(s->app)))
		return false;
	s->present_vert = sample_shader_create_module(s->device, s->shader_format, &rt_present_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->present_frag = sample_shader_create_module(s->device, s->shader_format, &rt_present_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->present_vert || !s->present_frag)
		return false;
	const CRGPU_DESCRIPTOR_TYPE types[1] = {CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
	if (!create_set(s->device, types, 1, CRGPU_SHADER_STAGE_FRAGMENT, &s->present_layout, &s->present_pool, &s->present_set))
		return false;
	rt_write_output_descriptors(s);

	const crgpu_graphics_pipeline_desc pipeline_desc = {
	    .base                        = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .debug_name                  = "present",
	    .vertex_module               = s->present_vert,
	    .fragment_module             = s->present_frag,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                   = CRGPU_CULL_MODE_NONE,
	    .color_attachment_formats    = {sample_back_buffer_format(s->app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->present_layout},
	    .descriptor_set_layout_count = 1,
	};
	if (CR_FAILED(crgpu_graphics_pipeline_create(s->device, &pipeline_desc, &s->present_pipeline))) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (present) failed\n");
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// The scene of each mode: the originals' geometry, staged into a buffer of
// the device's memory, and the inputs of its bottom levels.
// ---------------------------------------------------------------------------

// The hello mode: D3D12RaytracingHelloWorld's triangle, in its screen
// space (y down), at depth 1, wound as the original winds it.
typedef struct RtHelloGeometry {
	float vertices[9];
	uint16_t indices[3];
} RtHelloGeometry;

static const RtHelloGeometry hello_geometry = {
    {0.0f, -0.7f, 1.0f, -0.7f, 0.7f, 1.0f, 0.7f, 0.7f, 1.0f},
    {0, 1, 2},
};

// The lighting mode: D3D12RaytracingSimpleLighting's cube, 24 vertices
// (four a face, each with the face's normal) and 36 indices.
typedef struct RtCubeGeometry {
	RtVertex vertices[24];
	uint16_t indices[36];
} RtCubeGeometry;

static const RtCubeGeometry cube_geometry = {
    {
        {{-1.0f, 1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
        {{1.0f, 1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
        {{1.0f, 1.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
        {{-1.0f, 1.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},

        {{-1.0f, -1.0f, -1.0f}, {0.0f, -1.0f, 0.0f}},
        {{1.0f, -1.0f, -1.0f}, {0.0f, -1.0f, 0.0f}},
        {{1.0f, -1.0f, 1.0f}, {0.0f, -1.0f, 0.0f}},
        {{-1.0f, -1.0f, 1.0f}, {0.0f, -1.0f, 0.0f}},

        {{-1.0f, -1.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}},
        {{-1.0f, -1.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
        {{-1.0f, 1.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
        {{-1.0f, 1.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}},

        {{1.0f, -1.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
        {{1.0f, -1.0f, -1.0f}, {1.0f, 0.0f, 0.0f}},
        {{1.0f, 1.0f, -1.0f}, {1.0f, 0.0f, 0.0f}},
        {{1.0f, 1.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},

        {{-1.0f, -1.0f, -1.0f}, {0.0f, 0.0f, -1.0f}},
        {{1.0f, -1.0f, -1.0f}, {0.0f, 0.0f, -1.0f}},
        {{1.0f, 1.0f, -1.0f}, {0.0f, 0.0f, -1.0f}},
        {{-1.0f, 1.0f, -1.0f}, {0.0f, 0.0f, -1.0f}},

        {{-1.0f, -1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}},
        {{1.0f, -1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}},
        {{1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}},
        {{-1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}},
    },
    {
        3, 1, 0, 2, 1, 3,
        6, 4, 5, 7, 4, 6,
        11, 9, 8, 10, 9, 11,
        14, 12, 13, 15, 12, 14,
        19, 17, 16, 18, 17, 19,
        22, 20, 21, 23, 20, 22,
    },
};

// The procedural mode: D3D12RaytracingProceduralGeometry's ground plane (a
// unit quad, scaled out by its instance) and its AABBs, one a primitive,
// each six floats (min x, y, z, max x, y, z), at a multiple of 8 bytes.
typedef struct RtProceduralGeometry {
	RtVertex plane_vertices[4];
	uint16_t plane_indices[6];
	uint16_t padding[2];
	float aabbs[RT_PROCEDURAL_PRIMITIVE_COUNT][6];
} RtProceduralGeometry;

// AABB data is at a multiple of 8 bytes.
RT_CHECK(aabb_offset, offsetof(RtProceduralGeometry, aabbs) % 8 == 0);

// The original's AABB grid: AABBs 2 wide, 2 apart, on a 4 x 1 x 4 grid
// centred on the origin.
#define RT_AABB_WIDTH 2.0f
#define RT_AABB_DISTANCE 2.0f

// One procedural primitive, as the original's BuildProceduralGeometryAABBs,
// UpdateAABBPrimitiveAttributes and InitializeScene set it up, in the
// order of the AABB bottom level's geometries.
typedef struct RtPrimitiveDesc {
	float grid[3];  // its AABB's place on the grid
	float size[3];  // its AABB's size
	float scale[3]; // from local space to the AABB
	bool rotates;   // turns with the animation
	uint32_t kind;  // rt_primitives.slang's KIND_*
	uint32_t type;  // the primitive within the kind
	float albedo[4];
	float reflectance;
	float diffuse;
	float specular;
	float specular_power;
	float step_scale;
} RtPrimitiveDesc;

#define RT_GREEN {0.1f, 1.0f, 0.5f, 1.0f}
#define RT_RED {1.0f, 0.5f, 0.5f, 1.0f}
#define RT_YELLOW {1.0f, 1.0f, 0.5f, 1.0f}
// The original's ChromiumReflectance, from Hoffman's "Physics and Math of
// Shading" (SIGGRAPH 2015).
#define RT_CHROMIUM {0.549f, 0.556f, 0.554f, 1.0f}

static const RtPrimitiveDesc procedural_primitives[RT_PROCEDURAL_PRIMITIVE_COUNT] = {
    // Analytic: a box, and three spheres.
    {{3.0f, 0.0f, 0.0f}, {2.0f, 3.0f, 2.0f}, {1.0f, 1.5f, 1.0f}, false, 0, 0, RT_RED, 0.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    {{2.25f, 0.0f, 0.75f}, {3.0f, 3.0f, 3.0f}, {1.5f, 1.5f, 1.5f}, true, 0, 1, RT_CHROMIUM, 1.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    // Volumetric: metaballs.
    {{0.0f, 0.0f, 0.0f}, {3.0f, 3.0f, 3.0f}, {1.5f, 1.5f, 1.5f}, true, 1, 0, RT_CHROMIUM, 1.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    // Signed distance: mini spheres, an intersected round cube, a square
    // torus, a twisted torus, a cog, cylinders and a fractal pyramid.
    {{2.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}, {1.0f, 1.0f, 1.0f}, false, 2, 0, RT_GREEN, 0.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    {{0.0f, 0.0f, 2.0f}, {2.0f, 2.0f, 2.0f}, {1.0f, 1.0f, 1.0f}, false, 2, 1, RT_GREEN, 0.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    {{0.75f, -0.1f, 2.25f}, {3.0f, 3.0f, 3.0f}, {1.5f, 1.5f, 1.5f}, false, 2, 2, RT_CHROMIUM, 1.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    {{0.0f, 0.0f, 1.0f}, {2.0f, 2.0f, 2.0f}, {1.0f, 1.0f, 1.0f}, true, 2, 3, RT_YELLOW, 0.0f, 1.0f, 0.7f, 50.0f, 0.5f},
    {{1.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}, {1.0f, 1.0f, 1.0f}, true, 2, 4, RT_YELLOW, 0.0f, 1.0f, 0.1f, 2.0f, 1.0f},
    {{0.0f, 0.0f, 3.0f}, {2.0f, 3.0f, 2.0f}, {1.0f, 1.5f, 1.0f}, false, 2, 5, RT_RED, 0.0f, 0.9f, 0.7f, 50.0f, 1.0f},
    {{2.0f, 0.0f, 2.0f}, {6.0f, 6.0f, 6.0f}, {3.0f, 3.0f, 3.0f}, false, 2, 6, RT_GREEN, 0.0f, 1.0f, 0.1f, 4.0f, 0.8f},
};

// What rt_create_levels() builds: one or two bottom levels and a top level.
typedef struct RtBuildPlan {
	crgpu_acceleration_structure_geometry triangles;
	crgpu_acceleration_structure_geometry boxes[RT_PROCEDURAL_PRIMITIVE_COUNT];
	crgpu_acceleration_structure_inputs bottom_inputs[2];
	crgpu_acceleration_structure_inputs top_inputs;
	uint64_t bottom_scratch_offsets[2];
	uint64_t top_scratch_offset;
} RtBuildPlan;

// A geometry of indexed triangles: positions [stride] apart from
// [vertex_offset] of [buffer], 16-bit indices from [index_offset].
static crgpu_acceleration_structure_geometry indexed_triangles(crgpu_buffer buffer, uint64_t vertex_offset, uint64_t stride, uint32_t vertex_count,
                                                                 uint64_t index_offset, uint32_t index_count) {
	const crgpu_acceleration_structure_geometry geometry = {
	    .kind         = CRGPU_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES,
	    // The originals': opaque, no any-hit decision to make.
	    .flags        = CRGPU_ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE,
	    .data         = buffer,
	    .data_offset  = vertex_offset,
	    .data_stride  = stride,
	    .data_count   = vertex_count,
	    .index_format = CRGPU_FORMAT_R16_UINT,
	    .indices      = buffer,
	    .index_offset = index_offset,
	    .index_count  = index_count,
	};
	return geometry;
}

static crgpu_acceleration_structure_inputs bottom_inputs(const crgpu_acceleration_structure_geometry *geometries, uint32_t count) {
	const crgpu_acceleration_structure_inputs inputs = {
	    .base           = {CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_INPUTS, NULL},
	    .level          = CRGPU_ACCELERATION_STRUCTURE_LEVEL_BOTTOM,
	    // The originals' build flag.
	    .flags          = CRGPU_ACCELERATION_STRUCTURE_BUILD_PREFER_FAST_TRACE,
	    .geometries     = geometries,
	    .geometry_count = count,
	};
	return inputs;
}

// [size] bytes of [data] in a new buffer of the device's memory with
// [usage], by way of an upload buffer the setup submission copies from.
static bool stage_geometry(RtSample *s, CRGPU_BUFFER_USAGE usage, const void *data, uint64_t size) {
	s->geometry_size    = size;
	s->staging_geometry = create_buffer(s->device, CRGPU_MEMORY_KIND_UPLOAD, CRGPU_BUFFER_USAGE_TRANSFER_SRC, size, "geometry staging");
	s->geometry         = create_buffer(s->device, CRGPU_MEMORY_KIND_DEVICE,
	                                    usage | CRGPU_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT | CRGPU_BUFFER_USAGE_TRANSFER_DST, size, "geometry");
	return s->staging_geometry && s->geometry && fill_buffer(s->staging_geometry, data, size);
}

static bool rt_hello_geometry(RtSample *s, RtBuildPlan *plan) {
	if (!stage_geometry(s, 0, &hello_geometry, sizeof(hello_geometry)))
		return false;
	plan->triangles        = indexed_triangles(s->geometry, 0, sizeof(float) * 3, 3, offsetof(RtHelloGeometry, indices), 3);
	plan->bottom_inputs[0] = bottom_inputs(&plan->triangles, 1);
	s->bottom_count        = 1;
	return true;
}

static bool rt_lighting_geometry(RtSample *s, RtBuildPlan *plan) {
	// The shader reads the normals and indices too: a storage buffer.
	if (!stage_geometry(s, CRGPU_BUFFER_USAGE_STORAGE, &cube_geometry, sizeof(cube_geometry)))
		return false;
	plan->triangles        = indexed_triangles(s->geometry, 0, sizeof(RtVertex), 24, offsetof(RtCubeGeometry, indices), 36);
	plan->bottom_inputs[0] = bottom_inputs(&plan->triangles, 1);
	s->bottom_count        = 1;
	return true;
}

// The AABB of primitive [i] on the original's grid.
static void procedural_aabb(uint32_t i, float out[6]) {
	const float grid[3]      = {4.0f, 1.0f, 4.0f};
	const float stride       = RT_AABB_WIDTH + RT_AABB_DISTANCE;
	const RtPrimitiveDesc *p = &procedural_primitives[i];
	for (int axis = 0; axis < 3; ++axis) {
		const float base = -(grid[axis] * RT_AABB_WIDTH + (grid[axis] - 1.0f) * RT_AABB_DISTANCE) / 2.0f;
		out[axis]        = base + p->grid[axis] * stride;
		out[axis + 3]    = out[axis] + p->size[axis];
	}
}

static bool rt_procedural_geometry(RtSample *s, RtBuildPlan *plan) {
	RtProceduralGeometry geometry = {
	    {
	        {{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
	        {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
	        {{1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
	        {{0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
	    },
	    {3, 1, 0, 2, 1, 3},
	    {0, 0},
	    {{0.0f}},
	};
	for (uint32_t i = 0; i < RT_PROCEDURAL_PRIMITIVE_COUNT; ++i)
		procedural_aabb(i, geometry.aabbs[i]);
	if (!stage_geometry(s, CRGPU_BUFFER_USAGE_STORAGE, &geometry, sizeof(geometry)))
		return false;

	// The plane; and the AABBs one geometry each, as the original has
	// them, so that a candidate's geometry index says which primitive it is.
	plan->triangles = indexed_triangles(s->geometry, 0, sizeof(RtVertex), 4, offsetof(RtProceduralGeometry, plane_indices), 6);
	for (uint32_t i = 0; i < RT_PROCEDURAL_PRIMITIVE_COUNT; ++i) {
		const crgpu_acceleration_structure_geometry box = {
		    .kind         = CRGPU_ACCELERATION_STRUCTURE_GEOMETRY_AABBS,
		    .flags        = CRGPU_ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE,
		    .data         = s->geometry,
		    .data_offset  = offsetof(RtProceduralGeometry, aabbs) + (uint64_t)i * sizeof(geometry.aabbs[0]),
		    .data_stride  = sizeof(geometry.aabbs[0]),
		    .data_count   = 1,
		    .index_format = CRGPU_FORMAT_UNKNOWN,
		};
		plan->boxes[i] = box;
	}
	plan->bottom_inputs[0] = bottom_inputs(&plan->triangles, 1);
	plan->bottom_inputs[1] = bottom_inputs(plan->boxes, RT_PROCEDURAL_PRIMITIVE_COUNT);
	s->bottom_count        = 2;
	return true;
}

// ---------------------------------------------------------------------------
// The instances, once the bottom levels they name exist.
// ---------------------------------------------------------------------------

static const float identity_transform[12] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};

// An instance of [bottom_level] with [transform] (row-major 3x4) and
// [user_index], seen by every ray (the originals' InstanceMask 1, tested
// against the rays' ~0).
static bool instance_of(crgpu_acceleration_structure bottom_level, const float transform[12], uint32_t user_index,
                        crgpu_acceleration_structure_instance *out_instance) {
	memset(out_instance, 0, sizeof(*out_instance));
	memcpy(out_instance->transform, transform, sizeof(out_instance->transform));
	out_instance->user_index = user_index;
	out_instance->mask       = 0x01;
	const CR_RESULT result  = crgpu_acceleration_structure_get_reference(bottom_level, &out_instance->bottom_level_reference);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_acceleration_structure_get_reference failed: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// [count] instances written in the device's layout by the CPU call into
// [buffer], mapped: all of them in one call.
static bool write_instances(RtSample *s, crgpu_buffer buffer, const crgpu_acceleration_structure_instance *instances, uint32_t count) {
	const uint64_t size = (uint64_t)s->instance_layout.size * count;
	void *mapped        = NULL;
	if (CR_FAILED(crgpu_buffer_map(buffer, 0, size, &mapped)) || !mapped) {
		fprintf(stderr, "crgpu_buffer_map (instances) failed\n");
		return false;
	}
	const CR_RESULT result = crgpu_device_write_acceleration_structure_instances(s->device, instances, count, mapped);
	crgpu_buffer_flush(buffer, 0, size);
	crgpu_buffer_unmap(buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_device_write_acceleration_structure_instances failed: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// The hello and lighting modes: one instance of the one bottom level where
// the originals place it (identity), written on the CPU straight into an
// upload buffer the top level's build reads.
static bool rt_single_instance(RtSample *s) {
	crgpu_acceleration_structure_instance instance;
	if (!instance_of(s->bottoms[0], identity_transform, 0, &instance))
		return false;
	s->instances = create_buffer(s->device, CRGPU_MEMORY_KIND_UPLOAD, CRGPU_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT, s->instance_layout.size,
	                             "instances");
	return s->instances && write_instances(s, s->instances, &instance, 1);
}

// The procedural mode's two instances, in one buffer of the device's
// memory: the plane's written by the CPU call into an upload buffer the
// setup submission copies from; the AABBs' written in the same submission
// by the sample's GPU writer for the device's layout kind
// (rt_record_setup()), from what [out_gpu_instance] receives.
static bool rt_procedural_instances(RtSample *s, RtWriterInstance *out_gpu_instance) {
	// The original's plane: the unit quad scaled out to 700 AABB widths and
	// their gaps, and moved so that the AABBs stand near one corner of it.
	const float n                   = 700.0f;
	const float width               = n * RT_AABB_WIDTH + (n - 1.0f) * RT_AABB_DISTANCE;
	const float plane_transform[12] = {
	    width, 0.0f, 0.0f, -0.35f * width,
	    0.0f, RT_AABB_WIDTH, 0.0f, 0.0f,
	    0.0f, 0.0f, width, -0.35f * width,
	};
	// The AABBs, moved up half a width onto the plane.
	const float aabb_transform[12] = {
	    1.0f, 0.0f, 0.0f, 0.0f,
	    0.0f, 1.0f, 0.0f, RT_AABB_WIDTH / 2.0f,
	    0.0f, 0.0f, 1.0f, 0.0f,
	};
	crgpu_acceleration_structure_instance plane;
	crgpu_acceleration_structure_instance aabbs;
	if (!instance_of(s->bottoms[0], plane_transform, 0, &plane) || !instance_of(s->bottoms[1], aabb_transform, 1, &aabbs))
		return false;

	s->staging_instances = create_buffer(s->device, CRGPU_MEMORY_KIND_UPLOAD, CRGPU_BUFFER_USAGE_TRANSFER_SRC, s->instance_layout.size,
	                                     "instance staging");
	s->instances = create_buffer(s->device, CRGPU_MEMORY_KIND_DEVICE,
	                             CRGPU_BUFFER_USAGE_STORAGE | CRGPU_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT | CRGPU_BUFFER_USAGE_TRANSFER_DST,
	                             (uint64_t)s->instance_layout.size * 2, "instances");
	if (!s->staging_instances || !s->instances || !write_instances(s, s->staging_instances, &plane, 1))
		return false;

	// The GPU writer for the device's layout kind, its set naming the
	// instance buffer.
	const sample_shader *writer = s->instance_layout.kind == CRGPU_ACCELERATION_STRUCTURE_INSTANCE_LAYOUT_COLUMN_MAJOR_72
	                                          ? &rt_instances_col72_comp_shader
	                                          : &rt_instances_row64_comp_shader;
	s->writer_module = sample_shader_create_module(s->device, s->shader_format, writer, CRGPU_SHADER_STAGE_COMPUTE, 1, 1, 1);
	if (!s->writer_module)
		return false;
	const CRGPU_DESCRIPTOR_TYPE types[1] = {CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER};
	if (!create_set(s->device, types, 1, CRGPU_SHADER_STAGE_COMPUTE, &s->writer_layout, &s->writer_pool, &s->writer_set))
		return false;
	s->writer_pipeline = create_compute_pipeline(s->device, s->writer_module, s->writer_layout, sizeof(RtWriterInstance));
	if (!s->writer_pipeline)
		return false;
	const crgpu_descriptor_buffer_info buffer_info = {.buffer = s->instances, .offset = 0, .range = (uint64_t)s->instance_layout.size * 2};
	const crgpu_write_descriptor_set write         = {
	    .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	    .dst_set          = s->writer_set,
	    .dst_binding      = 0,
	    .descriptor_count = 1,
	    .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER,
	    .buffer_info      = &buffer_info,
	};
	crgpu_device_update_descriptor_sets(s->device, &write, 1);

	// What the writer is pushed: the AABBs' instance, the second in the
	// buffer.
	memset(out_gpu_instance, 0, sizeof(*out_gpu_instance));
	memcpy(out_gpu_instance->rows, aabbs.transform, sizeof(out_gpu_instance->rows));
	out_gpu_instance->user_index     = aabbs.user_index;
	out_gpu_instance->mask           = aabbs.mask;
	out_gpu_instance->table_offset   = aabbs.table_offset;
	out_gpu_instance->flags          = aabbs.flags;
	out_gpu_instance->reference_low  = (uint32_t)aabbs.bottom_level_reference;
	out_gpu_instance->reference_high = (uint32_t)(aabbs.bottom_level_reference >> 32);
	out_gpu_instance->out_offset     = s->instance_layout.size;
	return true;
}

// ---------------------------------------------------------------------------
// The levels: sized and created, and one scratch buffer with a range for
// each build at the device's scratch alignment.
// ---------------------------------------------------------------------------

static bool create_structure(RtSample *s, CRGPU_ACCELERATION_STRUCTURE_LEVEL level, uint64_t size, uint32_t max_bottom_levels, const char *name,
                             crgpu_acceleration_structure *out_structure) {
	const crgpu_acceleration_structure_desc desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_DESC, NULL},
	    .level             = level,
	    .size              = size,
	    .max_bottom_levels = max_bottom_levels,
	    .allow_compaction  = false,
	    .debug_name        = name,
	};
	const CR_RESULT result = crgpu_acceleration_structure_create(s->device, &desc, out_structure);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_acceleration_structure_create failed for %s: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

static bool structure_sizes(RtSample *s, const crgpu_acceleration_structure_inputs *inputs, crgpu_acceleration_structure_sizes *out_sizes) {
	memset(out_sizes, 0, sizeof(*out_sizes));
	out_sizes->base.type    = CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_SIZES;
	const CR_RESULT result = crgpu_device_get_acceleration_structure_build_sizes(s->device, inputs, out_sizes);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_device_get_acceleration_structure_build_sizes failed: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// Each bottom level of [plan], sized and created.
static bool rt_create_bottom_levels(RtSample *s, RtBuildPlan *plan, uint64_t *out_scratch_end) {
	static const char *const names[2] = {"bottom level 0", "bottom level 1"};
	uint64_t scratch_end               = 0;
	for (uint32_t i = 0; i < s->bottom_count; ++i) {
		crgpu_acceleration_structure_sizes sizes;
		if (!structure_sizes(s, &plan->bottom_inputs[i], &sizes) ||
		    !create_structure(s, CRGPU_ACCELERATION_STRUCTURE_LEVEL_BOTTOM, sizes.storage_size, 0, names[i], &s->bottoms[i]))
			return false;
		printf("%s: %llu bytes, %llu of scratch\n", names[i], (unsigned long long)sizes.storage_size, (unsigned long long)sizes.build_scratch_size);
		plan->bottom_scratch_offsets[i] = scratch_end;
		if (sizes.build_scratch_size > UINT64_MAX - scratch_end ||
		    !align_up(scratch_end + sizes.build_scratch_size, s->limits.scratch_offset_alignment, &scratch_end)) {
			fprintf(stderr, "the builds' scratch doesn't fit in 64 bits\n");
			return false;
		}
	}
	*out_scratch_end = scratch_end;
	return true;
}

// The top level over [instance_count] instances in s->instances, sized and
// created, and the scratch buffer of every build, the top level's from
// [scratch_end].
static bool rt_create_top_level(RtSample *s, RtBuildPlan *plan, uint32_t instance_count, uint64_t scratch_end) {
	const crgpu_acceleration_structure_inputs top_inputs = {
	    .base               = {CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_INPUTS, NULL},
	    .level              = CRGPU_ACCELERATION_STRUCTURE_LEVEL_TOP,
	    .flags              = CRGPU_ACCELERATION_STRUCTURE_BUILD_PREFER_FAST_TRACE,
	    .instances          = s->instances,
	    .instance_offset    = 0,
	    .instance_count     = instance_count,
	    .bottom_levels      = s->bottoms,
	    .bottom_level_count = s->bottom_count,
	};
	plan->top_inputs = top_inputs;
	crgpu_acceleration_structure_sizes sizes;
	if (!structure_sizes(s, &plan->top_inputs, &sizes) ||
	    !create_structure(s, CRGPU_ACCELERATION_STRUCTURE_LEVEL_TOP, sizes.storage_size, s->bottom_count, "top level", &s->top))
		return false;
	printf("top level: %llu bytes, %llu of scratch\n", (unsigned long long)sizes.storage_size, (unsigned long long)sizes.build_scratch_size);
	plan->top_scratch_offset = scratch_end;
	if (sizes.build_scratch_size > UINT64_MAX - scratch_end) {
		fprintf(stderr, "the builds' scratch doesn't fit in 64 bits\n");
		return false;
	}
	scratch_end += sizes.build_scratch_size;
	s->scratch = create_buffer(s->device, CRGPU_MEMORY_KIND_DEVICE, CRGPU_BUFFER_USAGE_STORAGE, scratch_end > 0 ? scratch_end : 1, "scratch");
	return s->scratch != NULL;
}

// ---------------------------------------------------------------------------
// The trace of each mode: its compute pipeline, its set, and the scene's
// constants.
// ---------------------------------------------------------------------------

// The trace's set: the top level and the output image; in the lighting and
// procedural modes also the scene's constants, written once here (what
// changes is pushed every frame), and the geometry buffer.
static bool rt_create_trace(RtSample *s, const sample_shader *shader, uint32_t push_bytes, const void *scene, uint64_t scene_size) {
	s->trace_module = sample_shader_create_module(s->device, s->shader_format, shader, CRGPU_SHADER_STAGE_COMPUTE, TRACE_GROUP_SIZE,
	                                                      TRACE_GROUP_SIZE, 1);
	if (!s->trace_module)
		return false;
	const CRGPU_DESCRIPTOR_TYPE types[4] = {CRGPU_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE, CRGPU_DESCRIPTOR_TYPE_STORAGE_IMAGE,
	                                          CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER};
	const uint32_t binding_count           = scene ? 4u : 2u;
	if (!create_set(s->device, types, binding_count, CRGPU_SHADER_STAGE_COMPUTE, &s->trace_layout, &s->trace_pool, &s->trace_set))
		return false;
	s->trace_pipeline = create_compute_pipeline(s->device, s->trace_module, s->trace_layout, push_bytes);
	if (!s->trace_pipeline)
		return false;
	if (scene) {
		s->scene = create_buffer(s->device, CRGPU_MEMORY_KIND_UPLOAD, CRGPU_BUFFER_USAGE_UNIFORM, scene_size, "scene constants");
		if (!s->scene || !fill_buffer(s->scene, scene, scene_size))
			return false;
	}

	const crgpu_descriptor_image_info image_info   = {.image_view = s->output_view, .image_layout = CRGPU_IMAGE_LAYOUT_GENERAL};
	const crgpu_descriptor_buffer_info scene_info  = {.buffer = s->scene, .offset = 0, .range = scene_size};
	const crgpu_descriptor_buffer_info geometry_info = {.buffer = s->geometry, .offset = 0, .range = s->geometry_size};
	crgpu_write_descriptor_set writes[4];
	memset(writes, 0, sizeof(writes));
	for (uint32_t i = 0; i < binding_count; ++i) {
		writes[i].base.type        = CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET;
		writes[i].dst_set          = s->trace_set;
		writes[i].dst_binding      = i;
		writes[i].descriptor_count = 1;
		writes[i].descriptor_type  = types[i];
	}
	writes[0].acceleration_structures = &s->top;
	writes[1].image_info              = &image_info;
	writes[2].buffer_info             = &scene_info;
	writes[3].buffer_info             = &geometry_info;
	crgpu_device_update_descriptor_sets(s->device, writes, binding_count);
	return true;
}

static RtMaterial material(const float albedo[4], float reflectance, float diffuse, float specular, float specular_power, float step_scale) {
	RtMaterial m;
	memset(&m, 0, sizeof(m));
	memcpy(m.albedo, albedo, sizeof(m.albedo));
	vec4_set(m.coefficients, reflectance, diffuse, specular, specular_power);
	m.step_scale[0] = step_scale;
	return m;
}

// The procedural mode's scene constants: the original's light colours, the
// plane's material and each primitive's material and transform.
static void procedural_scene(RtProceduralScene *scene) {
	memset(scene, 0, sizeof(*scene));
	vec4_set(scene->light_ambient, 0.25f, 0.25f, 0.25f, 1.0f);
	vec4_set(scene->light_diffuse, 0.6f, 0.6f, 0.6f, 1.0f);
	scene->offsets[0]           = (uint32_t)offsetof(RtProceduralGeometry, plane_vertices);
	scene->offsets[1]           = (uint32_t)offsetof(RtProceduralGeometry, plane_indices);
	const float plane_albedo[4] = {0.9f, 0.9f, 0.9f, 1.0f};
	scene->plane                = material(plane_albedo, 0.25f, 1.0f, 0.4f, 50.0f, 1.0f);
	for (uint32_t i = 0; i < RT_PROCEDURAL_PRIMITIVE_COUNT; ++i) {
		const RtPrimitiveDesc *p = &procedural_primitives[i];
		scene->materials[i]      = material(p->albedo, p->reflectance, p->diffuse, p->specular, p->specular_power, p->step_scale);
		float aabb[6];
		procedural_aabb(i, aabb);
		RtPrimitive *primitive = &scene->primitives[i];
		vec4_set(primitive->center, 0.5f * (aabb[0] + aabb[3]), 0.5f * (aabb[1] + aabb[4]), 0.5f * (aabb[2] + aabb[5]), 1.0f);
		vec4_set(primitive->scale, p->scale[0], p->scale[1], p->scale[2], p->rotates ? 1.0f : 0.0f);
		primitive->kind[0] = p->kind;
		primitive->kind[1] = p->type;
	}
}

// ---------------------------------------------------------------------------
// The setup submission: the geometry and instances copied in place, the
// GPU writer's instance, every build, and the barriers between, as
// crgpu.h states them.
// ---------------------------------------------------------------------------

static bool rt_record_setup(RtSample *s, const RtBuildPlan *plan, const RtWriterInstance *gpu_instance) {
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(s->app, &cmd))
		return false;

	// The geometry (and the procedural mode's instances) copied from their
	// upload buffers.
	crgpu_buffer_barrier barriers[3];
	uint32_t barrier_count     = 0;
	barriers[barrier_count++]  = buffer_barrier(s->geometry, CRGPU_RESOURCE_STATE_COMMON, CRGPU_RESOURCE_STATE_COPY_DEST);
	if (s->staging_instances)
		barriers[barrier_count++] = buffer_barrier(s->instances, CRGPU_RESOURCE_STATE_COMMON, CRGPU_RESOURCE_STATE_COPY_DEST);
	crgpu_command_list_pipeline_barrier(cmd, barriers, barrier_count, NULL, 0);
	crgpu_command_list_copy_buffer(cmd, s->staging_geometry, s->geometry, 0, 0, s->geometry_size);
	barrier_count             = 0;
	barriers[barrier_count++] = buffer_barrier(s->geometry, CRGPU_RESOURCE_STATE_COPY_DEST, CRGPU_RESOURCE_STATE_ACCELERATION_STRUCTURE_BUILD_INPUT);
	if (s->staging_instances) {
		// The plane's instance, as the CPU call wrote it, first in the
		// buffer; then the AABBs', as the GPU writer writes it, second.
		crgpu_command_list_copy_buffer(cmd, s->staging_instances, s->instances, 0, 0, s->instance_layout.size);
		barriers[barrier_count++] = buffer_barrier(s->instances, CRGPU_RESOURCE_STATE_COPY_DEST, CRGPU_RESOURCE_STATE_UNORDERED_ACCESS);
	}
	barriers[barrier_count++] = buffer_barrier(s->scratch, CRGPU_RESOURCE_STATE_COMMON, CRGPU_RESOURCE_STATE_ACCELERATION_STRUCTURE_SCRATCH);
	crgpu_command_list_pipeline_barrier(cmd, barriers, barrier_count, NULL, 0);
	if (s->writer_pipeline) {
		crgpu_command_list_bind_compute_pipeline(cmd, s->writer_pipeline);
		crgpu_command_list_bind_compute_descriptor_sets(cmd, s->writer_pipeline, 0, &s->writer_set, 1);
		crgpu_command_list_push_compute_constants(cmd, s->writer_pipeline, 0, sizeof(*gpu_instance), gpu_instance);
		if (!sample_recorded(crgpu_command_list_dispatch(cmd, 1, 1, 1), "crgpu_command_list_dispatch"))
			return false;
		const crgpu_buffer_barrier written =
		    buffer_barrier(s->instances, CRGPU_RESOURCE_STATE_UNORDERED_ACCESS, CRGPU_RESOURCE_STATE_ACCELERATION_STRUCTURE_BUILD_INPUT);
		crgpu_command_list_pipeline_barrier(cmd, &written, 1, NULL, 0);
	}

	// The bottom levels, in one call, each with its own scratch range.
	crgpu_acceleration_structure_build builds[2];
	for (uint32_t i = 0; i < s->bottom_count; ++i) {
		const crgpu_acceleration_structure_build build = {
		    .base           = {CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_BUILD, NULL},
		    .mode           = CRGPU_ACCELERATION_STRUCTURE_BUILD_MODE_BUILD,
		    .inputs         = &plan->bottom_inputs[i],
		    .source         = NULL,
		    .destination    = s->bottoms[i],
		    .scratch        = s->scratch,
		    .scratch_offset = plan->bottom_scratch_offsets[i],
		};
		builds[i] = build;
	}
	CR_RESULT result = crgpu_command_list_build_acceleration_structures(cmd, builds, s->bottom_count);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_list_build_acceleration_structures (bottom levels) failed: %s\n", cr_result_str(result));
		// The open list is the framework's, destroyed at the end.
		return false;
	}

	// The top level reads what the bottom levels' builds wrote.
	crgpu_acceleration_structure_barrier structure_barriers[3];
	for (uint32_t i = 0; i < s->bottom_count; ++i)
		structure_barriers[i] =
		    structure_barrier(s->bottoms[i], CRGPU_ACCELERATION_STRUCTURE_ACCESS_BUILD_WRITE, CRGPU_ACCELERATION_STRUCTURE_ACCESS_BUILD_READ);
	structure_barriers[s->bottom_count] =
	    structure_barrier(s->top, CRGPU_ACCELERATION_STRUCTURE_ACCESS_NONE, CRGPU_ACCELERATION_STRUCTURE_ACCESS_BUILD_WRITE);
	crgpu_command_list_acceleration_structure_barrier(cmd, structure_barriers, s->bottom_count + 1);
	const crgpu_acceleration_structure_build top_build = {
	    .base           = {CR_STRUCT_TYPE_GPU_ACCELERATION_STRUCTURE_BUILD, NULL},
	    .mode           = CRGPU_ACCELERATION_STRUCTURE_BUILD_MODE_BUILD,
	    .inputs         = &plan->top_inputs,
	    .source         = NULL,
	    .destination    = s->top,
	    .scratch        = s->scratch,
	    .scratch_offset = plan->top_scratch_offset,
	};
	result = crgpu_command_list_build_acceleration_structures(cmd, &top_build, 1);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_list_build_acceleration_structures (top level) failed: %s\n", cr_result_str(result));
		// The open list is the framework's, destroyed at the end.
		return false;
	}

	// Every frame's trace reads the top level, and (lighting, procedural)
	// the geometry through a storage slot; the present pass reads the
	// output as a sampled image until a frame's trace writes it.
	const crgpu_acceleration_structure_barrier traced =
	    structure_barrier(s->top, CRGPU_ACCELERATION_STRUCTURE_ACCESS_BUILD_WRITE, CRGPU_ACCELERATION_STRUCTURE_ACCESS_TRACE);
	crgpu_command_list_acceleration_structure_barrier(cmd, &traced, 1);
	if (s->mode != RT_MODE_HELLO) {
		const crgpu_buffer_barrier read =
		    buffer_barrier(s->geometry, CRGPU_RESOURCE_STATE_ACCELERATION_STRUCTURE_BUILD_INPUT, CRGPU_RESOURCE_STATE_UNORDERED_ACCESS);
		crgpu_command_list_pipeline_barrier(cmd, &read, 1, NULL, 0);
	}
	crgpu_command_list_image_barrier(cmd, s->output, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);

	// Submitted and waited for: the setup's inputs and scratch may go.
	return sample_one_time_submit(s->app, cmd);
}

// ---------------------------------------------------------------------------
// The framework's callbacks
// ---------------------------------------------------------------------------

// --mode hello|lighting|procedural: which of the originals (hello by
// default).
static bool rt_parse_argument(void *user, int argc, char **argv, int *i) {
	RtSample *s = (RtSample *) user;
	if (strcmp(argv[*i], "--mode") != 0)
		return false;
	const char *value = *i + 1 < argc ? argv[*i + 1] : "";
	if (strcmp(value, "hello") == 0)
		s->mode = RT_MODE_HELLO;
	else if (strcmp(value, "lighting") == 0)
		s->mode = RT_MODE_LIGHTING;
	else if (strcmp(value, "procedural") == 0)
		s->mode = RT_MODE_PROCEDURAL;
	else {
		fprintf(stderr, "--mode %s: hello, lighting or procedural\n", value);
		return false;
	}
	*i += 1;
	return true;
}

static bool rt_init(sample_app *app, void *user) {
	RtSample *s = (RtSample *) user;
	s->app      = app;
	sample_set_title_detail(app, mode_title(s->mode));
	if (!rt_read_device(s) || !rt_create_output(s))
		return false;

	// The scene, its levels and its trace.
	RtBuildPlan plan;
	memset(&plan, 0, sizeof(plan));
	RtWriterInstance gpu_instance;
	memset(&gpu_instance, 0, sizeof(gpu_instance));
	uint64_t scratch_end = 0;
	bool made            = false;
	switch (s->mode) {
	case RT_MODE_HELLO:
		made = rt_hello_geometry(s, &plan) && rt_create_bottom_levels(s, &plan, &scratch_end) && rt_single_instance(s) &&
		       rt_create_top_level(s, &plan, 1, scratch_end) && rt_create_trace(s, &rt_hello_comp_shader, sizeof(RtHelloFrame), NULL, 0);
		break;
	case RT_MODE_LIGHTING: {
		RtLightingScene scene;
		memset(&scene, 0, sizeof(scene));
		vec4_set(scene.light_ambient, 0.5f, 0.5f, 0.5f, 1.0f);
		vec4_set(scene.light_diffuse, 0.5f, 0.0f, 0.0f, 1.0f);
		vec4_set(scene.albedo, 1.0f, 1.0f, 1.0f, 1.0f);
		scene.offsets[0] = (uint32_t) offsetof(RtCubeGeometry, vertices);
		scene.offsets[1] = (uint32_t) offsetof(RtCubeGeometry, indices);
		made = rt_lighting_geometry(s, &plan) && rt_create_bottom_levels(s, &plan, &scratch_end) && rt_single_instance(s) &&
		       rt_create_top_level(s, &plan, 1, scratch_end) && rt_create_trace(s, &rt_lighting_comp_shader, sizeof(RtLightingFrame), &scene, sizeof(scene));
		break;
	}
	case RT_MODE_PROCEDURAL: {
		RtProceduralScene scene;
		procedural_scene(&scene);
		made = rt_procedural_geometry(s, &plan) && rt_create_bottom_levels(s, &plan, &scratch_end) && rt_procedural_instances(s, &gpu_instance) &&
		       rt_create_top_level(s, &plan, 2, scratch_end) &&
		       rt_create_trace(s, &rt_procedural_comp_shader, sizeof(RtProceduralFrame), &scene, sizeof(scene));
		break;
	}
	}
	if (!made || !rt_record_setup(s, &plan, &gpu_instance))
		return false;
	// The setup submission has completed: its inputs, scratch, staging and
	// the GPU writer are done with.
	rt_destroy_setup_objects(s);

	s->camera           = camera_init(s->mode == RT_MODE_PROCEDURAL ? vec3(0.0f, 5.3f, -17.0f) : vec3(0.0f, 2.0f, -5.0f));
	s->light            = s->mode == RT_MODE_PROCEDURAL ? vec3(0.0f, 18.0f, -20.0f) : vec3(0.0f, 1.8f, -3.0f);
	s->animate_camera   = s->mode == RT_MODE_LIGHTING;
	s->animate_geometry = true;
	s->animate_light    = s->mode == RT_MODE_LIGHTING;
	s->geometry_time    = 0.0f;
	if (s->mode == RT_MODE_PROCEDURAL)
		printf("C: camera animation, G: geometry animation, L: light animation\n");
	return true;
}

// The output follows the back buffers; no frame is in flight here.
static bool rt_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	RtSample *s = (RtSample *) user;
	if (!rt_create_output_image(s, width, height))
		return false;
	rt_write_output_descriptors(s);
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	crgpu_command_list_image_barrier(cmd, s->output, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	return sample_one_time_submit(app, cmd);
}

static void rt_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	RtSample *s    = (RtSample *) user;
	const float dt = (float) delta;
	// The lighting original's camera goes round in 24 seconds, the
	// procedural one's in 48; both lights in 8, the other way.
	if (s->animate_camera)
		camera_rotate_y(&s->camera, 2.0f * RT_PI * dt / (s->mode == RT_MODE_PROCEDURAL ? 48.0f : 24.0f));
	if (s->animate_light)
		s->light = vec3_rotate_y(s->light, -2.0f * RT_PI * dt / 8.0f);
	if (s->animate_geometry)
		s->geometry_time += dt;
}

static void rt_key(sample_app *app, void *user, const sample_key_event *event) {
	(void) app;
	RtSample *s = (RtSample *) user;
	if (!event->down || event->repeat)
		return;
	switch (event->key) {
	case SAMPLE_KEY_C:
		s->animate_camera = s->mode == RT_MODE_PROCEDURAL ? !s->animate_camera : s->animate_camera;
		break;
	case SAMPLE_KEY_G:
		s->animate_geometry = !s->animate_geometry;
		break;
	case SAMPLE_KEY_L:
		s->animate_light = s->mode == RT_MODE_PROCEDURAL ? !s->animate_light : s->animate_light;
		break;
	default:
		break;
	}
}

static bool rt_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	RtSample *s            = (RtSample *) user;
	crgpu_command_list cmd = frame->cmd;
	const float aspect     = (float) frame->width / (float) frame->height;

	// The trace: the output image written as a storage image.
	crgpu_command_list_image_barrier(cmd, s->output, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY, CRGPU_IMAGE_LAYOUT_GENERAL);
	crgpu_command_list_bind_compute_pipeline(cmd, s->trace_pipeline);
	crgpu_command_list_bind_compute_descriptor_sets(cmd, s->trace_pipeline, 0, &s->trace_set, 1);
	switch (s->mode) {
	case RT_MODE_HELLO: {
		// The hello original's viewport and stencil window, a border of 0.1
		// kept square on screen.
		RtHelloFrame hello;
		memset(&hello, 0, sizeof(hello));
		const float border = 0.1f;
		vec4_set(hello.viewport, -1.0f, -1.0f, 1.0f, 1.0f);
		if (frame->width <= frame->height)
			vec4_set(hello.stencil, -1.0f + border, -1.0f + border * aspect, 1.0f - border, 1.0f - border * aspect);
		else
			vec4_set(hello.stencil, -1.0f + border / aspect, -1.0f + border, 1.0f - border / aspect, 1.0f - border);
		crgpu_command_list_push_compute_constants(cmd, s->trace_pipeline, 0, sizeof(hello), &hello);
		break;
	}
	case RT_MODE_LIGHTING: {
		RtLightingFrame lighting;
		camera_projection_to_world(&s->camera, aspect, 1.0f, 125.0f, lighting.projection_to_world);
		vec4_set(lighting.camera_position, s->camera.eye.x, s->camera.eye.y, s->camera.eye.z, 1.0f);
		vec4_set(lighting.light_position, s->light.x, s->light.y, s->light.z, 1.0f);
		crgpu_command_list_push_compute_constants(cmd, s->trace_pipeline, 0, sizeof(lighting), &lighting);
		break;
	}
	case RT_MODE_PROCEDURAL: {
		RtProceduralFrame procedural;
		camera_projection_to_world(&s->camera, aspect, 0.01f, 125.0f, procedural.projection_to_world);
		vec4_set(procedural.camera_position, s->camera.eye.x, s->camera.eye.y, s->camera.eye.z, 1.0f);
		vec4_set(procedural.light_position, s->light.x, s->light.y, s->light.z, 1.0f);
		vec4_set(procedural.time, s->geometry_time, 0.0f, 0.0f, 0.0f);
		crgpu_command_list_push_compute_constants(cmd, s->trace_pipeline, 0, sizeof(procedural), &procedural);
		break;
	}
	}
	if (!sample_recorded(crgpu_command_list_dispatch(cmd, (frame->width + TRACE_GROUP_SIZE - 1) / TRACE_GROUP_SIZE, (frame->height + TRACE_GROUP_SIZE - 1) / TRACE_GROUP_SIZE, 1), "crgpu_command_list_dispatch"))
		return false;
	crgpu_command_list_image_barrier(cmd, s->output, CRGPU_IMAGE_LAYOUT_GENERAL, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);

	// The present pass: the output drawn onto the back buffer.
	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {{.image_view = frame->back_buffer, .load_op = CRGPU_LOAD_OP_CLEAR, .store_op = CRGPU_STORE_OP_STORE, .clear_color = {0.0f, 0.0f, 0.0f, 1.0f}}},
	    .color_attachment_count = 1,
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->present_pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->present_pipeline, 0, &s->present_set, 1);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	if (!sample_recorded(crgpu_command_list_draw(cmd, 3, 0), "crgpu_command_list_draw"))
		return false;
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void rt_destroy_callback(sample_app *app, void *user) {
	(void) app;
	rt_destroy((RtSample *) user);
}

SAMPLE_ENTRY(Raytracing) {
	// Resizable, as Microsoft's windows are: the output and the projection
	// follow the back buffers.
	static const sample_key_binding keys[] = {
	    {SAMPLE_KEY_C, SAMPLE_MOD_NONE, "Camera moving or still"},
	    {SAMPLE_KEY_G, SAMPLE_MOD_NONE, "Geometry moving or still"},
	    {SAMPLE_KEY_L, SAMPLE_MOD_NONE, "Light moving or still"},
	};
	// The procedural original's keys alone: the others read none.
	static const char *const key_only_with[] = {"--mode procedural", "--mode procedural", "--mode procedural"};
	static const sample_desc desc = {
	    .name               = "Carrottus GPU Raytracing",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .required_features  = CRGPU_FEATURE_RAY_QUERY,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor sets hold together, with room to
	    // spare; no sampler: the present pass loads texels.
	    .max_descriptors = MAX_DESCRIPTORS,
	    .max_samplers    = 0,
	    .usage           = "  --mode hello|lighting|procedural  which of the originals (default hello)\n",
	    .keys            = keys,
	    .key_count       = (uint32_t) (sizeof(keys) / sizeof(keys[0])),
	    .key_only_with   = key_only_with,
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = rt_parse_argument,
	    .init           = rt_init,
	    .resize         = rt_resize,
	    .update         = rt_update,
	    .render         = rt_render,
	    .key            = rt_key,
	    .destroy        = rt_destroy_callback,
	};
	static RtSample state;
	memset(&state, 0, sizeof(state));
	state.mode = RT_MODE_HELLO;
	return sample_entry_set(sample_entry_out, &desc, &callbacks, &state);
}
