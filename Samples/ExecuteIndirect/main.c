//
// Carrottus GPU port of D3D12ExecuteIndirect from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight) - see
// ../../README.md.
//
// What it shows: a compute pass decides, a triangle at a time, whether it is
// inside the culling rectangle; the graphics pass then draws every triangle
// with crgpu_command_list_draw_indirect, reading each one's draw arguments
// from the compute pass's output buffer. Space toggles the culling pass.
//
// Deviations (see ../../README.md):
// - A flat indirect draw, a culled triangle's vertex count written as 0,
//   instead of the original's GPU-compacted command list and its count
//   buffer: Carrottus GPU has no GPU-written draw count (a gap).
// - Each triangle's offset and colour reach the vertex shader as a
//   per-instance vertex attribute (the scene buffer bound at vertex binding
//   1), not through the original's per-draw root constant buffer view, which
//   only D3D12's command signatures can change between indirect draws. The
//   input assembler offsets per-instance fetches by first_instance on every
//   backend, where D3D12's SV_InstanceID does not include it.
// - The projection is one uniform buffer, not repeated in each triangle's
//   constants.
// - Random numbers from the framework's generator (sample_random.h, seed 1)
//   instead of rand(), so the picture is the same on every platform.
//
// Per frame in flight: the scene buffer (rewritten every frame), the output
// argument buffer (written by every frame's compute pass) and the compute
// descriptor set naming them, as the original keeps a processed command
// buffer and a constant buffer region a frame.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"
#include "sample_random.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "cull_comp.shader.h"
#include "scene_frag.shader.h"
#include "scene_vert.shader.h"

// Must match the constants of the same name in shaders/cull_comp.slang.
#define TRIANGLE_COUNT 256
#define COMPUTE_THREAD_BLOCK_SIZE 128
#define TRIANGLE_HALF_WIDTH 0.05f
#define TRIANGLE_DEPTH 1.0f
#define CULL_OFFSET 0.5f

#define SAMPLE_PI 3.14159265358979323846f

typedef struct Vertex {
	float position[3];
} Vertex;

// Matches shaders/cull_comp.slang's SceneConstantBuffer exactly (three
// float4s need no padding). Unlike the original, the projection isn't
// repeated a triangle (it is the same for every one there too), which keeps
// the buffer well under Vulkan's guaranteed uniform buffer size.
typedef struct SceneConstantBuffer {
	float velocity[4];
	float offset[4];
	float color[4];
} SceneConstantBuffer;

// Matches crgpu_draw_indirect_args exactly (see crgpu.h): the compute
// shader reads and writes this shape directly.
typedef struct IndirectCommand {
	uint32_t vertex_count;
	uint32_t instance_count;
	uint32_t first_vertex;
	uint32_t first_instance;
} IndirectCommand;

typedef struct ExecuteIndirect {
	sample_random random;
	bool enable_culling;
	uint32_t max_draw_indirect_count;
	SceneConstantBuffer scene[TRIANGLE_COUNT];

	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	sample_per_frame_buffer scene_buffers;
	crgpu_buffer_view scene_buffer_views[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_buffer projection_buffer;
	crgpu_buffer input_commands_buffer;
	crgpu_buffer output_commands_buffers[SAMPLE_MAX_FRAMES_IN_FLIGHT];

	crgpu_descriptor_set_layout compute_set_layout;
	crgpu_descriptor_pool compute_pool;
	crgpu_descriptor_set compute_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_shader_module compute_module;
	crgpu_compute_pipeline compute_pipeline;

	crgpu_descriptor_set_layout graphics_set_layout;
	crgpu_descriptor_pool graphics_pool;
	crgpu_descriptor_set graphics_set;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline graphics_pipeline;
} ExecuteIndirect;

static float random_float(ExecuteIndirect *s, float min, float max) { return min + sample_random_float(&s->random) * (max - min); }

// Column-major left-handed perspective (depth in [0, 1]), as the original's
// XMMatrixPerspectiveFovLH; the shaders are compiled column major, so it
// uploads as a float4x4 with no transpose.
static void build_perspective_lh(float fov_y_radians, float aspect, float z_near, float z_far, float out[16]) {
	const float f = 1.0f / tanf(fov_y_radians * 0.5f);
	memset(out, 0, sizeof(float) * 16);
	out[0] = f / aspect;
	// Not negated: Carrottus GPU's clip space is +Y up on every backend.
	out[5]  = f;
	out[10] = z_far / (z_far - z_near);
	out[11] = 1.0f;
	out[14] = -(z_far * z_near) / (z_far - z_near);
}

// Writes the projection for an aspect ratio. No frame is in flight: at init
// and on a resize.
static bool write_projection(ExecuteIndirect *s, float aspect) {
	float projection[16];
	build_perspective_lh(SAMPLE_PI / 4.0f, aspect, 0.01f, 20.0f, projection);
	void *mapped     = NULL;
	CR_RESULT result = crgpu_buffer_map(s->projection_buffer, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_map (projection): %s\n", cr_result_str(result));
		return false;
	}
	memcpy(mapped, projection, sizeof(projection));
	result = crgpu_buffer_flush(s->projection_buffer, 0, 0);
	crgpu_buffer_unmap(s->projection_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush (projection): %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// A buffer in UPLOAD memory holding `size` bytes of `data`, written once.
static bool create_filled_buffer(crgpu_device device, CRGPU_BUFFER_USAGE usage, const void *data, uint64_t size, const char *name,
                                 crgpu_buffer *out_buffer) {
	const crgpu_buffer_desc desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = usage,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = size,
	    .debug_name  = name,
	};
	CR_RESULT result = crgpu_buffer_create(device, &desc, out_buffer);
	void *mapped     = NULL;
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(*out_buffer, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: %s\n", name, cr_result_str(result));
		return false;
	}
	if (data)
		memcpy(mapped, data, (size_t) size);
	result = crgpu_buffer_flush(*out_buffer, 0, 0);
	crgpu_buffer_unmap(*out_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: crgpu_buffer_flush: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

static bool indirect_init(sample_app *app, void *user) {
	ExecuteIndirect *s                     = (ExecuteIndirect *) user;
	const crgpu_device device              = sample_device(app);
	const uint32_t frames                  = sample_frames_in_flight(app);
	const CRGPU_ADAPTER_PROPERTIES *adapter = sample_adapter_properties(app);

	s->random         = sample_random_make(1, 0);
	s->enable_culling = true;
	// One indirect call takes the adapter's most entries with
	// multi-draw-indirect, else one.
	s->max_draw_indirect_count = (sample_device_features(app) & CRGPU_FEATURE_MULTI_DRAW_INDIRECT) ? adapter->max_draw_indirect_count : 1;

	// One triangle, drawn TRIANGLE_COUNT times by indirect arguments; each
	// instance's offset and colour come from the scene buffer, the second,
	// per-instance vertex buffer.
	static const Vertex vertices[3] = {
	    {{0.0f, TRIANGLE_HALF_WIDTH, TRIANGLE_DEPTH}},
	    {{TRIANGLE_HALF_WIDTH, -TRIANGLE_HALF_WIDTH, TRIANGLE_DEPTH}},
	    {{-TRIANGLE_HALF_WIDTH, -TRIANGLE_HALF_WIDTH, TRIANGLE_DEPTH}},
	};
	if (!create_filled_buffer(device, CRGPU_BUFFER_USAGE_VERTEX, vertices, sizeof(vertices), "triangle vertices", &s->vertex_buffer))
		return false;
	const crgpu_buffer_view_desc vertex_buffer_view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = sizeof(Vertex),
	    .size                      = sizeof(vertices),
	};
	CR_RESULT result = crgpu_buffer_view_create(s->vertex_buffer, &vertex_buffer_view_desc, &s->vertex_buffer_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create (vertices): %s\n", cr_result_str(result));
		return false;
	}

	// Each triangle's animated state: read by the compute pass as a uniform
	// buffer (the culling test) and by the graphics pass as a per-instance
	// vertex buffer (offset and colour). Rewritten every frame, so one a
	// frame slot.
	for (uint32_t i = 0; i < TRIANGLE_COUNT; i++) {
		s->scene[i].velocity[0] = random_float(s, 0.01f, 0.02f);
		s->scene[i].velocity[1] = s->scene[i].velocity[2] = s->scene[i].velocity[3] = 0.0f;
		s->scene[i].offset[0]                                                    = random_float(s, -5.0f, -1.5f);
		s->scene[i].offset[1]                                                    = random_float(s, -1.0f, 1.0f);
		s->scene[i].offset[2]                                                    = random_float(s, 0.0f, 2.0f);
		s->scene[i].offset[3]                                                    = 0.0f;
		s->scene[i].color[0]                                                     = random_float(s, 0.5f, 1.0f);
		s->scene[i].color[1]                                                     = random_float(s, 0.5f, 1.0f);
		s->scene[i].color[2]                                                     = random_float(s, 0.5f, 1.0f);
		s->scene[i].color[3]                                                     = 1.0f;
	}
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM | CRGPU_BUFFER_USAGE_VERTEX, sizeof(s->scene), "scene", &s->scene_buffers))
		return false;
	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_buffer_view_desc view_desc = {
		    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
		    .parent_buffer             = s->scene_buffers.buffers[i],
		    .offset_from_parent_buffer = 0,
		    .stride                    = sizeof(SceneConstantBuffer),
		    .size                      = sizeof(s->scene),
		};
		result = crgpu_buffer_view_create(s->scene_buffers.buffers[i], &view_desc, &s->scene_buffer_views[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_buffer_view_create (scene): %s\n", cr_result_str(result));
			return false;
		}
	}

	// The projection: one uniform, the same for every triangle, written
	// again when the aspect changes.
	if (!create_filled_buffer(device, CRGPU_BUFFER_USAGE_UNIFORM, NULL, 16 * sizeof(float), "projection", &s->projection_buffer) ||
	    !write_projection(s, (float) sample_width(app) / (float) sample_height(app)))
		return false;

	// The input arguments: TRIANGLE_COUNT plain draws, written once,
	// first_instance naming each triangle's entry in the scene buffer.
	// UNIFORM rather than STORAGE so it can be UPLOAD memory written
	// directly (UPLOAD refuses STORAGE on every backend: the GPU only reads
	// it), and INDIRECT so the draw reads it directly when culling is off.
	IndirectCommand input_commands[TRIANGLE_COUNT];
	for (uint32_t i = 0; i < TRIANGLE_COUNT; i++) {
		input_commands[i].vertex_count   = 3;
		input_commands[i].instance_count = 1;
		input_commands[i].first_vertex   = 0;
		input_commands[i].first_instance = i;
	}
	if (!create_filled_buffer(device, CRGPU_BUFFER_USAGE_UNIFORM | CRGPU_BUFFER_USAGE_INDIRECT, input_commands, sizeof(input_commands),
	                          "input commands", &s->input_commands_buffer))
		return false;

	// The output arguments, one a frame slot: written by that frame's
	// compute pass (a visible triangle's arguments, or a vertex count of 0
	// for a culled one) and read as the indirect draw's source. DEVICE
	// memory: the CPU never touches it.
	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_buffer_desc output_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
		    .usage       = CRGPU_BUFFER_USAGE_STORAGE | CRGPU_BUFFER_USAGE_INDIRECT,
		    .memory_kind = CRGPU_MEMORY_KIND_DEVICE,
		    .size        = sizeof(input_commands),
		    .debug_name  = "output commands",
		};
		result = crgpu_buffer_create(device, &output_desc, &s->output_commands_buffers[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_buffer_create (output commands): %s\n", cr_result_str(result));
			return false;
		}
	}

	// The compute pass's set: the scene (0), the input commands (1), the
	// output commands (2, written), the projection (3). One a frame slot.
	const crgpu_descriptor_set_layout_desc compute_set_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	            {.binding = 2, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	            {.binding = 3, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	        },
	    .binding_count = 4,
	};
	result = crgpu_descriptor_set_layout_create(device, &compute_set_layout_desc, &s->compute_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create (compute): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc compute_pool_desc = {
	    .base     = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets = frames,
	    .pool_sizes =
	        {
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 3 * frames},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = frames},
	        },
	    .pool_size_count = 2,
	};
	result = crgpu_descriptor_pool_create(device, &compute_pool_desc, &s->compute_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create (compute): %s\n", cr_result_str(result));
		return false;
	}
	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->compute_pool,
		    .set_layouts = {s->compute_set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->compute_sets[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (compute): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info scene_info      = {.buffer = s->scene_buffers.buffers[i], .offset = 0, .range = sizeof(s->scene)};
		const crgpu_descriptor_buffer_info input_info      = {.buffer = s->input_commands_buffer, .offset = 0, .range = sizeof(input_commands)};
		const crgpu_descriptor_buffer_info output_info     = {.buffer = s->output_commands_buffers[i], .offset = 0, .range = sizeof(input_commands)};
		const crgpu_descriptor_buffer_info projection_info = {.buffer = s->projection_buffer, .offset = 0, .range = 16 * sizeof(float)};
		const crgpu_write_descriptor_set writes[4]         = {
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 0,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             .buffer_info      = &scene_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 1,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             .buffer_info      = &input_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 2,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER,
             .buffer_info      = &output_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 3,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             .buffer_info      = &projection_info},
        };
		crgpu_device_update_descriptor_sets(device, writes, 4);
	}
	s->compute_module = sample_create_shader_module(app, &cull_comp_shader, CRGPU_SHADER_STAGE_COMPUTE, COMPUTE_THREAD_BLOCK_SIZE, 1, 1);
	if (!s->compute_module)
		return false;
	const crgpu_compute_pipeline_desc compute_pipeline_desc = {
	    .base                        = {CR_STRUCT_TYPE_GPU_COMPUTE_PIPELINE_DESC, NULL},
	    .compute_module              = s->compute_module,
	    .descriptor_set_layouts      = {s->compute_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_compute_pipeline_create(device, &compute_pipeline_desc, &s->compute_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_compute_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}

	// The graphics pass's set: the projection (0) alone; a triangle's offset
	// and colour come as per-instance vertex attributes.
	const crgpu_descriptor_set_layout_desc graphics_set_layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX}},
	    .binding_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &graphics_set_layout_desc, &s->graphics_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create (graphics): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc graphics_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = 1,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_pool_create(device, &graphics_pool_desc, &s->graphics_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create (graphics): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_set_desc graphics_set_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
	    .pool        = s->graphics_pool,
	    .set_layouts = {s->graphics_set_layout},
	    .set_count   = 1,
	};
	result = crgpu_descriptor_set_create(device, &graphics_set_desc, &s->graphics_set);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_create (graphics): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_buffer_info graphics_projection_info = {.buffer = s->projection_buffer, .offset = 0, .range = 16 * sizeof(float)};
	const crgpu_write_descriptor_set graphics_write             = {
        .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
        .dst_set          = s->graphics_set,
        .dst_binding      = 0,
        .descriptor_count = 1,
        .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .buffer_info      = &graphics_projection_info,
    };
	crgpu_device_update_descriptor_sets(device, &graphics_write, 1);

	s->vertex_module   = sample_create_shader_module(app, &scene_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->vertex_module || !s->fragment_module)
		return false;
	const crgpu_graphics_pipeline_desc graphics_pipeline_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->vertex_module,
	    .fragment_module = s->fragment_module,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(Vertex, position)},
	            {.location = 1, .binding = 1, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(SceneConstantBuffer, offset)},
	            {.location = 2, .binding = 1, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(SceneConstantBuffer, color)},
	        },
	    .vertex_attribute_count = 3,
	    .vertex_bindings =
	        {
	            {.binding = 0, .stride = sizeof(Vertex), .per_instance = false},
	            {.binding = 1, .stride = sizeof(SceneConstantBuffer), .per_instance = true},
	        },
	    .vertex_binding_count        = 2,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                   = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw              = true,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->graphics_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &graphics_pipeline_desc, &s->graphics_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// The projection follows the window's aspect; no frame is in flight here.
static bool indirect_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	(void) app;
	return write_projection((ExecuteIndirect *) user, (float) width / (float) height);
}

static void indirect_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	(void) delta;
	ExecuteIndirect *s = (ExecuteIndirect *) user;
	// The original's step: a fixed distance a frame, each triangle given a
	// new speed as it wraps round.
	const float offset_bounds = 2.5f;
	for (uint32_t i = 0; i < TRIANGLE_COUNT; i++) {
		s->scene[i].offset[0] += s->scene[i].velocity[0];
		if (s->scene[i].offset[0] > offset_bounds) {
			s->scene[i].velocity[0] = random_float(s, 0.01f, 0.02f);
			s->scene[i].offset[0]   = -offset_bounds;
		}
	}
}

static void indirect_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	(void) app;
	ExecuteIndirect *s = (ExecuteIndirect *) user;
	if (event->down && !event->repeat && event->key == SDLK_SPACE)
		s->enable_culling = !s->enable_culling;
}

static bool indirect_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	ExecuteIndirect *s     = (ExecuteIndirect *) user;
	crgpu_command_list cmd = frame->cmd;
	crgpu_buffer output    = s->output_commands_buffers[frame->index];

	sample_per_frame_buffer_write(&s->scene_buffers, frame, 0, s->scene, sizeof(s->scene));

	if (s->enable_culling) {
		const uint32_t dispatch_group_count = (TRIANGLE_COUNT + COMPUTE_THREAD_BLOCK_SIZE - 1) / COMPUTE_THREAD_BLOCK_SIZE;
		crgpu_command_list_bind_compute_pipeline(cmd, s->compute_pipeline);
		crgpu_command_list_bind_compute_descriptor_sets(cmd, s->compute_pipeline, 0, &s->compute_sets[frame->index], 1);
		crgpu_command_list_dispatch(cmd, dispatch_group_count, 1, 1);
		const crgpu_buffer_barrier post_dispatch_barrier = {
		    .base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
		    .buffer       = output,
		    .state_before = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS,
		    .state_after  = CRGPU_RESOURCE_STATE_INDIRECT_ARGUMENT,
		};
		crgpu_command_list_pipeline_barrier(cmd, &post_dispatch_barrier, 1, NULL, 0);
	}

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {
	            {
	                .image_view  = frame->back_buffer,
	                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                .store_op    = CRGPU_STORE_OP_STORE,
	                .clear_color = {0.0f, 0.2f, 0.4f, 1.0f},
	            },
	        },
	    .color_attachment_count = 1,
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->graphics_pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->graphics_pipeline, 0, &s->graphics_set, 1);
	const float width             = (float) frame->width;
	const float height            = (float) frame->height;
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = width, .height = height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	// With culling on, the scissor is the culling rectangle, so a triangle
	// the compute pass keeps is one the picture shows.
	const CRGPU_SCISSOR_RECT full_scissor    = {.x = 0, .y = 0, .width = width, .height = height};
	const CRGPU_SCISSOR_RECT culling_scissor = {
	    .x      = (width / 2.0f) - (width / 2.0f) * CULL_OFFSET,
	    .y      = 0,
	    .width  = width * CULL_OFFSET,
	    .height = height,
	};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, s->enable_culling ? &culling_scissor : &full_scissor);
	crgpu_buffer_view vertex_buffer_views[2] = {s->vertex_buffer_view, s->scene_buffer_views[frame->index]};
	crgpu_command_list_set_vertex_buffers(cmd, 0, 2, vertex_buffer_views);
	// One call where the device takes TRIANGLE_COUNT draws in one (a device
	// with CRGPU_FEATURE_MULTI_DRAW_INDIRECT), else as many as its
	// max_draw_indirect_count needs, at advancing offsets.
	for (uint32_t first = 0; first < TRIANGLE_COUNT;) {
		const uint32_t left  = TRIANGLE_COUNT - first;
		const uint32_t count = left < s->max_draw_indirect_count ? left : s->max_draw_indirect_count;
		crgpu_command_list_draw_indirect(cmd, s->enable_culling ? output : s->input_commands_buffer, (uint64_t) first * sizeof(IndirectCommand),
		                                 count, sizeof(IndirectCommand));
		first += count;
	}
	crgpu_command_list_end_rendering(cmd);

	if (s->enable_culling) {
		// The output buffer made ready for its frame slot's next compute
		// write.
		const crgpu_buffer_barrier pre_dispatch_barrier = {
		    .base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
		    .buffer       = output,
		    .state_before = CRGPU_RESOURCE_STATE_INDIRECT_ARGUMENT,
		    .state_after  = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS,
		};
		crgpu_command_list_pipeline_barrier(cmd, &pre_dispatch_barrier, 1, NULL, 0);
	}
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void indirect_destroy(sample_app *app, void *user) {
	(void) app;
	ExecuteIndirect *s = (ExecuteIndirect *) user;
	crgpu_graphics_pipeline_destroy(s->graphics_pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_descriptor_pool_destroy(s->graphics_pool);
	crgpu_descriptor_set_layout_destroy(s->graphics_set_layout);
	crgpu_compute_pipeline_destroy(s->compute_pipeline);
	crgpu_shader_module_destroy(s->compute_module);
	crgpu_descriptor_pool_destroy(s->compute_pool);
	crgpu_descriptor_set_layout_destroy(s->compute_set_layout);
	for (uint32_t i = 0; i < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++i) {
		crgpu_buffer_destroy(s->output_commands_buffers[i]);
		crgpu_buffer_view_destroy(s->scene_buffer_views[i]);
	}
	sample_per_frame_buffer_destroy(&s->scene_buffers);
	crgpu_buffer_destroy(s->input_commands_buffer);
	crgpu_buffer_destroy(s->projection_buffer);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the projection follows the
	// aspect, and the culling rectangle the width.
	static const sample_desc desc = {
	    .name      = "Carrottus GPU ExecuteIndirect",
	    .width     = 1280,
	    .height    = 720,
	    .resizable = true,
	    // Each indirect draw's first_instance picks its triangle's
	    // per-instance data, which a device allows only with this feature.
	    .required_features  = CRGPU_FEATURE_DRAW_INDIRECT_FIRST_INSTANCE,
	    .optional_features  = CRGPU_FEATURE_MULTI_DRAW_INDIRECT,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	};
	static const sample_callbacks callbacks = {
	    .init    = indirect_init,
	    .resize  = indirect_resize,
	    .update  = indirect_update,
	    .render  = indirect_render,
	    .key     = indirect_key,
	    .destroy = indirect_destroy,
	};
	ExecuteIndirect state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
