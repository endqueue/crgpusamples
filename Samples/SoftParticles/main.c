//
// SoftParticles: a sample of our own (Microsoft's set has none that reads
// the depth it tests against), over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight) - see
// ../../README.md and README.md.
//
// What it shows: a read-only depth attachment (card A11). An opaque scene
// (a floor rising to a wall, and a pillar) is drawn and its depth written.
// The depth image then moves to CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY,
// and a second pass, told so by a crgpu_rendering_depth_read_only_desc
// chained onto its begin desc, draws rising puffs of smoke that are depth
// tested against the scene (behind it, they're hidden) while their
// fragment shader samples the same depth image at each pixel and fades a
// puff as it nears the surface behind it: no hard line where a puff cuts
// the floor or the pillar. One image, tested and sampled in one pass; no
// copy of the depth.
//
// --hard-particles draws the puffs without the fade (the depth still
// tested, not sampled): the "feature off" picture, a hard edge wherever one
// meets the scene (run_all.sh never runs it; it must fail against the
// reference).
//
// The scene is in clip space with w 1, so a depth is its z: the fade reads
// the depth as it is, with no linearisation.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"
#include "sample_random.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "particle_frag.shader.h"
#include "particle_vert.shader.h"
#include "scene_frag.shader.h"
#include "scene_vert.shader.h"

#define PARTICLE_COUNT 40
// How quickly a puff fades as the scene behind it nears, in depth: gone
// at its surface, whole 1/FADE in front of it.
#define FADE 14.0f
#define SCENE_VERTEX_COUNT 18

typedef struct SceneVertex {
	float position[3];
	float color[4];
} SceneVertex;

typedef struct Particle {
	float place[4];  // base x, base y, depth, size
	float motion[4]; // start in its rise, rises a second, how far
} Particle;

typedef struct ParticlePush {
	float params[4]; // time, aspect, fade (0: hard), unused
} ParticlePush;

typedef struct SoftParticles {
	bool hard; // --hard-particles
	double time;
	crgpu_buffer scene_buffer;
	crgpu_buffer_view scene_view;
	crgpu_buffer corner_buffer;
	crgpu_buffer_view corner_view;
	crgpu_buffer particle_buffer;
	crgpu_buffer_view particle_view;
	crgpu_shader_module scene_vert;
	crgpu_shader_module scene_frag;
	crgpu_shader_module particle_vert;
	crgpu_shader_module particle_frag;
	crgpu_graphics_pipeline scene_pipeline;
	crgpu_graphics_pipeline particle_pipeline;
	crgpu_descriptor_set_layout set_layout;
	crgpu_descriptor_pool pool;
	crgpu_descriptor_set set;
	crgpu_image depth_image;
	crgpu_image_view depth_view;         // the attachment
	crgpu_image_view depth_sampled_view; // the depth the puffs read
} SoftParticles;

// An upload buffer holding `size` bytes of `data`, and a view of it.
static bool create_vertex_buffer(sample_app *app, const void *data, uint64_t size, uint64_t stride, const char *name, crgpu_buffer *out_buffer,
                                 crgpu_buffer_view *out_view) {
	const crgpu_buffer_desc desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = size,
	    .debug_name  = name,
	};
	CR_RESULT result = crgpu_buffer_create(sample_device(app), &desc, out_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_create (%s): %s\n", name, cr_result_str(result));
		return false;
	}
	void *mapped = NULL;
	result       = crgpu_buffer_map(*out_buffer, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_map (%s): %s\n", name, cr_result_str(result));
		return false;
	}
	memcpy(mapped, data, (size_t) size);
	result = crgpu_buffer_flush(*out_buffer, 0, 0);
	crgpu_buffer_unmap(*out_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush (%s): %s\n", name, cr_result_str(result));
		return false;
	}
	const crgpu_buffer_view_desc view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = *out_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = stride,
	    .size                      = size,
	};
	result = crgpu_buffer_view_create(*out_buffer, &view_desc, out_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create (%s): %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

static void quad(SceneVertex *out, float x0, float y0, float z0, float x1, float y1, float z1, const float bottom[4], const float top[4]) {
	// Bottom edge at y0 (depth z0), top edge at y1 (depth z1).
	const SceneVertex v[4] = {
	    {{x0, y0, z0}, {bottom[0], bottom[1], bottom[2], 1.0f}},
	    {{x1, y0, z0}, {bottom[0], bottom[1], bottom[2], 1.0f}},
	    {{x1, y1, z1}, {top[0], top[1], top[2], 1.0f}},
	    {{x0, y1, z1}, {top[0], top[1], top[2], 1.0f}},
	};
	const int order[6] = {0, 1, 2, 0, 2, 3};
	for (int i = 0; i < 6; ++i)
		out[i] = v[order[i]];
}

static bool create_geometry(sample_app *app, SoftParticles *s) {
	// The floor nears the viewer toward the bottom (depth 0.15) and meets
	// the wall at y 0.25 (depth 0.8); the pillar stands on it at depth 0.5.
	SceneVertex scene[SCENE_VERTEX_COUNT];
	const float floor_near[4] = {0.30f, 0.34f, 0.30f, 1.0f};
	const float floor_far[4]  = {0.18f, 0.22f, 0.24f, 1.0f};
	const float wall_low[4]   = {0.20f, 0.24f, 0.36f, 1.0f};
	const float wall_high[4]  = {0.07f, 0.09f, 0.18f, 1.0f};
	const float pillar_low[4] = {0.55f, 0.45f, 0.33f, 1.0f};
	const float pillar_top[4] = {0.70f, 0.60f, 0.45f, 1.0f};
	quad(scene + 0, -1.0f, -1.0f, 0.15f, 1.0f, 0.25f, 0.80f, floor_near, floor_far);
	quad(scene + 6, -1.0f, 0.25f, 0.80f, 1.0f, 1.0f, 0.80f, wall_low, wall_high);
	quad(scene + 12, -0.12f, -0.30f, 0.50f, 0.12f, 0.75f, 0.50f, pillar_low, pillar_top);
	if (!create_vertex_buffer(app, scene, sizeof(scene), sizeof(SceneVertex), "scene", &s->scene_buffer, &s->scene_view))
		return false;

	const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
	if (!create_vertex_buffer(app, corners, sizeof(corners), 2 * sizeof(float), "particle corners", &s->corner_buffer, &s->corner_view))
		return false;

	// The puffs, from the framework's generator with a fixed seed (the same
	// on every platform): vents across the floor, each puff at the depth of
	// the floor under its vent, so the floor cuts through it there - hidden
	// below the cut, faded above it - and clears it as it rises (the floor
	// behind it falls away in depth). The ones near the middle pass the
	// pillar's face.
	Particle particles[PARTICLE_COUNT];
	sample_random random = sample_random_make(7, 1);
	for (int i = 0; i < PARTICLE_COUNT; ++i) {
		const float x       = -0.92f + 1.84f * sample_random_float(&random);
		const float y       = -0.95f + 0.80f * sample_random_float(&random);
		const float floor_z = 0.15f + (y + 1.0f) / 1.25f * 0.65f;
		particles[i]        = (Particle){
            {x, y, floor_z, 0.16f + 0.12f * sample_random_float(&random)},
            {sample_random_float(&random), 0.06f + 0.08f * sample_random_float(&random), 0.50f, 0.0f},
        };
	}
	return create_vertex_buffer(app, particles, sizeof(particles), sizeof(Particle), "particles", &s->particle_buffer, &s->particle_view);
}

// The depth image at the back buffers' size, sampled as well as rendered
// to, its two views, and the set the puffs read it through, written with
// the read-only layout. In DEPTH_STENCIL_ATTACHMENT_OPTIMAL between frames.
// Made again on a resize, with no frame in flight.
static bool create_depth(sample_app *app, SoftParticles *s, uint32_t width, uint32_t height) {
	crgpu_image_view_destroy(s->depth_sampled_view);
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	s->depth_sampled_view             = NULL;
	s->depth_view                     = NULL;
	s->depth_image                    = NULL;
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT | CRGPU_IMAGE_USAGE_SAMPLED,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = CRGPU_FORMAT_D32_FLOAT,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .clear_value  = {.format = CRGPU_FORMAT_D32_FLOAT, .depth_stencil = {.depth = 1.0f, .stencil = 0}},
	    .debug_name   = "scene depth",
	};
	CR_RESULT result = crgpu_image_create(sample_device(app), &image_desc, &s->depth_image);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_create (depth): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = s->depth_image,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = CRGPU_IMAGE_ASPECT_DEPTH, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	result = crgpu_image_view_create(s->depth_image, &view_desc, &s->depth_view);
	if (!CR_FAILED(result))
		result = crgpu_image_view_create(s->depth_image, &view_desc, &s->depth_sampled_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_view_create (depth): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_image_info image_info = {.image_view = s->depth_sampled_view, .image_layout = CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY};
	const crgpu_write_descriptor_set write       = {
	          .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	          .dst_set          = s->set,
	          .dst_binding      = 0,
	          .descriptor_count = 1,
	          .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
	          .image_info       = &image_info,
    };
	crgpu_device_update_descriptor_sets(sample_device(app), &write, 1);

	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	return sample_one_time_submit(app, cmd);
}

static bool create_set(sample_app *app, SoftParticles *s) {
	const crgpu_device device                         = sample_device(app);
	const crgpu_descriptor_set_layout_desc layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT}},
	    .binding_count = 1,
	};
	CR_RESULT result = crgpu_descriptor_set_layout_create(device, &layout_desc, &s->set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = 1,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_set_desc set_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
	    .pool        = s->pool,
	    .set_layouts = {s->set_layout},
	    .set_count   = 1,
	};
	result = crgpu_descriptor_set_create(device, &set_desc, &s->set);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool particles_init(sample_app *app, void *user) {
	SoftParticles *s          = (SoftParticles *) user;
	const crgpu_device device = sample_device(app);

	// D32_FLOAT, rendered to and sampled: every adapter reports both here,
	// but it is the adapter's answer (crgpu_adapter_get_format_capabilities).
	CRGPU_FORMAT_CAPABILITIES caps                 = 0;
	const CRGPU_FORMAT_CAPABILITIES needs = CRGPU_FORMAT_CAPABILITY_DEPTH_STENCIL_ATTACHMENT | CRGPU_FORMAT_CAPABILITY_SAMPLED;
	if (crgpu_adapter_get_format_capabilities(sample_adapter(app), CRGPU_FORMAT_D32_FLOAT, &caps) != CR_SUCCESS || (caps & needs) != needs) {
		fprintf(stderr, "The adapter doesn't render to and sample D32_FLOAT\n");
		return false;
	}
	printf("Particles: %s\n", s->hard ? "hard (the depth tested, not sampled)" : "soft (the depth tested and sampled in one pass)");
	if (!create_geometry(app, s) || !create_set(app, s))
		return false;
	s->scene_vert    = sample_create_shader_module(app, &scene_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->scene_frag    = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	s->particle_vert = sample_create_shader_module(app, &particle_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->particle_frag = sample_create_shader_module(app, &particle_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->scene_vert || !s->scene_frag || !s->particle_vert || !s->particle_frag)
		return false;

	// The scene: depth tested and written.
	const crgpu_graphics_pipeline_desc scene_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .debug_name      = "scene",
	    .vertex_module   = s->scene_vert,
	    .fragment_module = s->scene_frag,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(SceneVertex, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(SceneVertex, color)},
	        },
	    .vertex_attribute_count   = 2,
	    .vertex_bindings          = {{.binding = 0, .stride = sizeof(SceneVertex), .per_instance = false}},
	    .vertex_binding_count     = 1,
	    .primitive_topology       = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw           = true,
	    .depth_test_enable        = true,
	    .depth_write_enable       = true,
	    .depth_compare_op         = CRGPU_COMPARE_OP_LESS,
	    .color_attachment_formats = {sample_back_buffer_format(app)},
	    .color_attachment_count   = 1,
	    .depth_format             = CRGPU_FORMAT_D32_FLOAT,
	};
	CR_RESULT result = crgpu_graphics_pipeline_create(device, &scene_desc, &s->scene_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (scene): %s\n", cr_result_str(result));
		return false;
	}

	// The puffs: depth tested and never written (the pass's depth is
	// read-only), blended over the scene, reading the depth through set 0.
	const crgpu_graphics_pipeline_desc particle_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .debug_name      = "particles",
	    .vertex_module   = s->particle_vert,
	    .fragment_module = s->particle_frag,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32_FLOAT, .offset = 0},
	            {.location = 1, .binding = 1, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(Particle, place)},
	            {.location = 2, .binding = 1, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(Particle, motion)},
	        },
	    .vertex_attribute_count = 3,
	    .vertex_bindings =
	        {
	            {.binding = 0, .stride = 2 * sizeof(float), .per_instance = false},
	            {.binding = 1, .stride = sizeof(Particle), .per_instance = true},
	        },
	    .vertex_binding_count = 2,
	    .primitive_topology   = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode            = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw       = true,
	    .depth_test_enable    = true,
	    .depth_write_enable   = false,
	    .depth_compare_op     = CRGPU_COMPARE_OP_LESS,
	    .blend_attachments    = {{
	           .blend_enable           = true,
	           .src_color_blend_factor = CRGPU_BLEND_FACTOR_SRC_ALPHA,
	           .dst_color_blend_factor = CRGPU_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
	           .color_blend_op         = CRGPU_BLEND_OP_ADD,
	           .src_alpha_blend_factor = CRGPU_BLEND_FACTOR_ONE,
	           .dst_alpha_blend_factor = CRGPU_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
	           .alpha_blend_op         = CRGPU_BLEND_OP_ADD,
        }},
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_D32_FLOAT,
	    .descriptor_set_layouts      = {s->set_layout},
	    .descriptor_set_layout_count = 1,
	    .push_constant_ranges        = {{.stage_flags = CRGPU_SHADER_STAGE_VERTEX | CRGPU_SHADER_STAGE_FRAGMENT, .offset = 0, .size = sizeof(ParticlePush)}},
	    .push_constant_range_count   = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &particle_desc, &s->particle_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (particles): %s\n", cr_result_str(result));
		return false;
	}
	return create_depth(app, s, sample_width(app), sample_height(app));
}

static bool particles_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return create_depth(app, (SoftParticles *) user, width, height);
}

static void particles_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) delta;
	((SoftParticles *) user)->time = time;
}

static bool particles_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	SoftParticles *s       = (SoftParticles *) user;
	crgpu_command_list cmd = frame->cmd;
	const CRGPU_VIEWPORT viewport   = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};

	// The scene, its depth written.
	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc scene_pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments      = {{.image_view  = frame->back_buffer,
	                                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                                .store_op    = CRGPU_STORE_OP_STORE,
	                                .clear_color = {0.05f, 0.06f, 0.12f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment       = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &scene_pass);
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->scene_pipeline);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->scene_view);
	crgpu_command_list_draw(cmd, SCENE_VERTEX_COUNT, 0);
	crgpu_command_list_end_rendering(cmd);

	// The depth read-only from here: tested against and sampled at once.
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY);
	const crgpu_rendering_depth_read_only_desc read_only = {
	    .base                    = {CR_STRUCT_TYPE_GPU_RENDERING_DEPTH_READ_ONLY_DESC, NULL},
	    .depth_attachment_layout = CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY,
	};
	const crgpu_rendering_begin_desc particle_pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, &read_only.base},
	    .color_attachments      = {{.image_view = frame->back_buffer, .load_op = CRGPU_LOAD_OP_LOAD, .store_op = CRGPU_STORE_OP_STORE}},
	    .color_attachment_count = 1,
	    // A read-only aspect is loaded and stored: its contents are kept.
	    .depth_attachment = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_LOAD, .depth_store_op = CRGPU_STORE_OP_STORE},
	    .width            = frame->width,
	    .height           = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &particle_pass);
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->particle_pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->particle_pipeline, 0, &s->set, 1);
	crgpu_buffer_view views[2] = {s->corner_view, s->particle_view};
	crgpu_command_list_set_vertex_buffers(cmd, 0, 2, views);
	const ParticlePush push = {{(float) s->time, (float) frame->width / (float) frame->height, s->hard ? 0.0f : FADE, 0.0f}};
	crgpu_command_list_push_graphics_constants(cmd, s->particle_pipeline, 0, sizeof(push), &push);
	crgpu_command_list_draw_instanced(cmd, 6, PARTICLE_COUNT, 0, 0);
	crgpu_command_list_end_rendering(cmd);

	// Back to an attachment for the next frame's scene, the samples' reads
	// ordered before its writes.
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static bool particles_parse_argument(void *user, int argc, char **argv, int *i) {
	(void) argc;
	if (strcmp(argv[*i], "--hard-particles") == 0) {
		((SoftParticles *) user)->hard = true;
		return true;
	}
	return false;
}

static void particles_destroy(sample_app *app, void *user) {
	(void) app;
	SoftParticles *s = (SoftParticles *) user;
	crgpu_image_view_destroy(s->depth_sampled_view);
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_descriptor_pool_destroy(s->pool);
	crgpu_descriptor_set_layout_destroy(s->set_layout);
	crgpu_graphics_pipeline_destroy(s->particle_pipeline);
	crgpu_graphics_pipeline_destroy(s->scene_pipeline);
	crgpu_shader_module_destroy(s->particle_frag);
	crgpu_shader_module_destroy(s->particle_vert);
	crgpu_shader_module_destroy(s->scene_frag);
	crgpu_shader_module_destroy(s->scene_vert);
	crgpu_buffer_view_destroy(s->particle_view);
	crgpu_buffer_destroy(s->particle_buffer);
	crgpu_buffer_view_destroy(s->corner_view);
	crgpu_buffer_destroy(s->corner_buffer);
	crgpu_buffer_view_destroy(s->scene_view);
	crgpu_buffer_destroy(s->scene_buffer);
}

int main(int argc, char **argv) {
	static const sample_desc desc = {
	    .name               = "Carrottus GPU SoftParticles",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // One sampled image: a small budget, the caller's to choose.
	    .max_descriptors = 16,
	    .max_samplers    = 4,
	    .usage           = "  --hard-particles  no fade: the depth tested, not sampled (the feature off)\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = particles_parse_argument,
	    .init           = particles_init,
	    .resize         = particles_resize,
	    .update         = particles_update,
	    .render         = particles_render,
	    .destroy        = particles_destroy,
	};
	SoftParticles state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
