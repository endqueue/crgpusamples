//
// Carrottus GPU port of D3D12Bundles from Microsoft's DirectX-Graphics-Samples,
// over the samples' framework (Framework/: the window, the device, the swap
// chain, frames in flight, the camera) - see ../../README.md. A
// CITY_ROW_COUNT x CITY_COLUMN_COUNT grid of the "occcity" building mesh
// (the asset DynamicIndexing uses), each with its own constants. What
// it shows is two ways of getting the same 30 draws to the GPU every frame:
//
//   - Bundles (the default): the whole bind-and-draw sequence is recorded
//     once into a CRGPU_COMMAND_LIST_TYPE_BUNDLE list, then replayed every
//     frame with one crgpu_command_list_execute_bundle. Only the constant
//     buffers' bytes change from frame to frame (new view-projection
//     matrices); the commands naming them never do.
//   - Direct: the same sequence recorded again into the frame's list every
//     frame.
//
// C toggles between them, as in the original; WASD, the arrow keys and the
// mouse move the camera. CRGPU_EXT_BUNDLES is 0 on Metal: a bundle needs
// reusable recorded commands, which Metal's single-use command buffers and
// encoders don't have (see carrottus/CLAUDE.md), so the sample doesn't
// build there.
//
// As the original keeps a frame resource a frame in flight, each holding its
// constant buffers and its own bundle, this keeps a constant buffer, one
// descriptor set and a bundle a frame slot. Where the original makes a
// constant buffer view a building, each building's constants here are a
// slice of its frame's one buffer, and every draw binds the frame's one set
// at its slice's offset (a dynamic uniform buffer, card A3:
// crgpu_command_list_bind_graphics_descriptor_sets_dynamic). The offsets
// are recorded into the bundle once, as the original's views are.
//
// One deviation: no diffuse texture and material grid (DynamicIndexing's
// subject). Each building gets a fixed colour from an HSL ramp in its
// constant buffer beside its matrix, so the sample is the bundle and
// nothing else.
//
// occcity.bin is copied unchanged from Microsoft's
// Samples/Desktop/D3D12DynamicIndexing/src/ (the asset D3D12Bundles uses
// too); its offsets and sizes below are that sample's occcity.h.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_camera.h"
#include "sample_file.h"
#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "scene_frag.shader.h"
#include "scene_vert.shader.h"

#if !CRGPU_EXT_BUNDLES
#error "Bundles needs CRGPU_EXT_BUNDLES (Vulkan and D3D12 only: see carrottus/CLAUDE.md and ../../README.md)."
#endif

// The original D3D12Bundles' CityRowCount and CityColumnCount.
#define CITY_ROW_COUNT 10
#define CITY_COLUMN_COUNT 3
#define CITY_OBJECT_COUNT (CITY_ROW_COUNT * CITY_COLUMN_COUNT) // 30
// The original's SetCityPositions(8.0f, -8.0f): the cities overlap, each
// raised 0.02 above the last against z-fighting where they do.
#define CITY_SPACING_INTERVAL 8.0f
#define CITY_RISE 0.02f

// occcity.bin's layout, from Microsoft's occcity.h. Only the mesh is read
// here: see the file comment for why the texture isn't.
#define VERTEX_DATA_OFFSET 524288u
#define VERTEX_DATA_SIZE 820248u
#define INDEX_DATA_OFFSET 1344536u
#define INDEX_DATA_SIZE 74568u
#define VERTEX_STRIDE 44u

// Each building's constants are a slice of its frame's buffer,
// Bundles::cbv_stride apart: their size rounded up to the adapter's uniform
// offset alignment (256 on D3D12; RADV's is 4), as every dynamic offset
// must be a multiple of it.

#define CRGPU_ASPECT_DEPTH_BIT 0x00000002u

typedef struct Vertex {
	float position[3];
	float normal[3]; // Feeds basic directional lighting in scene_frag.slang.
	float uv[2];      // Unused (no texturing).
	float tangent[3]; // Unused.
} Vertex;

// Matches shaders/scene_vert.slang's CBV exactly (float4x4 + float4 need no
// manual padding). One per building; mvp is rewritten every frame, color
// is written once at init and never touched again.
typedef struct ObjectCB {
	float mvp[16];
	float color[4];
} ObjectCB;

// ---------------------------------------------------------------------------
// HSL -> RGB, for each building's fixed per-object color (a portable stand-in
// for the original's per-building diffuse texture -- see the file comment
// above).
// ---------------------------------------------------------------------------

static float hsl_hue_to_rgb(float p, float q, float t) {
	if (t < 0.0f) t += 1.0f;
	if (t > 1.0f) t -= 1.0f;
	if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
	if (t < 1.0f / 2.0f) return q;
	if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
	return p;
}

static void hsl_to_rgb_f(float h, float s, float l, float out[3]) {
	if (s == 0.0f) {
		out[0] = out[1] = out[2] = l;
		return;
	}
	float q = l < 0.5f ? l * (1.0f + s) : l + s - l * s;
	float p = 2.0f * l - q;
	out[0]  = hsl_hue_to_rgb(p, q, h + 1.0f / 3.0f);
	out[1]  = hsl_hue_to_rgb(p, q, h);
	out[2]  = hsl_hue_to_rgb(p, q, h - 1.0f / 3.0f);
}

// Records the fixed sequence every building's draw needs: bind the pipeline,
// vertex/index buffers, then per building bind the frame's set at the
// building's offset and draw. Called exactly once, into the bundle, in bundle mode; called every
// frame, into the direct command list, in direct mode -- see the file
// comment above.
//
// Viewport/scissor are NOT set here -- D3D12 bundles inherit both from the
// calling command list and error on RSSetViewports/RSSetScissorRects
// (EXECUTION ERROR #546: INVALID_BUNDLE_API); the caller sets them on cmd
// once per frame instead, before either executing the bundle or calling
// this function directly. A Vulkan secondary buffer inherits neither, so
// the bundle is also given them in its crgpu_bundle_inheritance_desc.
static bool record_city_draws(
    crgpu_command_list target,
    crgpu_graphics_pipeline pipeline,
    crgpu_buffer_view vertex_buffer_view,
    crgpu_buffer_view index_buffer_view,
    uint32_t index_count,
    crgpu_descriptor_set frame_set,
    uint32_t cbv_stride) {
	crgpu_command_list_bind_graphics_pipeline(target, pipeline);

	crgpu_command_list_set_vertex_buffers(target, 0, 1, &vertex_buffer_view);
	crgpu_command_list_set_index_buffer(target, index_buffer_view);

	for (uint32_t i = 0; i < CITY_OBJECT_COUNT; i++) {
		const uint32_t offset = i * cbv_stride;
		const CR_RESULT bound = crgpu_command_list_bind_graphics_descriptor_sets_dynamic(target, pipeline, 0, &frame_set, 1, &offset, 1);
		if (CR_FAILED(bound)) {
			fprintf(stderr, "crgpu_command_list_bind_graphics_descriptor_sets_dynamic: %s\n", cr_result_str(bound));
			return false;
		}
		crgpu_command_list_draw_indexed(target, index_count, 0, 0);
	}
	return true;
}

typedef struct Bundles {
	bool start_direct;
	bool use_bundles;
	sample_camera camera;
	float model_matrices[CITY_OBJECT_COUNT][16];
	uint32_t index_count;
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_buffer index_buffer;
	crgpu_buffer_view index_buffer_view;
	crgpu_descriptor_set_layout cbv_layout;
	crgpu_descriptor_pool cbv_pool;
	sample_per_frame_buffer cbv_buffers;
	uint32_t cbv_stride;
	crgpu_descriptor_set frame_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
	crgpu_image depth_image;
	crgpu_image_view depth_view;
	crgpu_command_allocator bundle_allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list bundles[SAMPLE_MAX_FRAMES_IN_FLIGHT];
} Bundles;

// The one viewport and scissor every draw uses: named to the bundles when
// they are recorded, and set on the frame's list before it executes one, as
// crgpu.h's bundle rules require the two to match.
static CRGPU_VIEWPORT full_viewport(uint32_t width, uint32_t height) {
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) width, .height = (float) height, .minDepth = 0.0f, .maxDepth = 1.0f};
	return viewport;
}

static CRGPU_SCISSOR_RECT full_scissor(uint32_t width, uint32_t height) {
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) width, .height = (float) height};
	return scissor;
}

// A buffer of `usage` in UPLOAD memory holding `size` bytes of `data`.
static bool create_filled_buffer(crgpu_device device, CRGPU_BUFFER_USAGE usage, const uint8_t *data, uint64_t size, const char *name,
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
	memcpy(mapped, data, (size_t) size);
	result = crgpu_buffer_flush(*out_buffer, 0, 0);
	crgpu_buffer_unmap(*out_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: crgpu_buffer_flush: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

// The depth buffer at the back buffers' size, moved once into the layout it
// keeps. Made again on a resize.
static bool create_depth(sample_app *app, Bundles *s, uint32_t width, uint32_t height) {
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	s->depth_view                     = NULL;
	s->depth_image                    = NULL;
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = CRGPU_FORMAT_D32_FLOAT,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .clear_value  = {.format = CRGPU_FORMAT_D32_FLOAT, .depth_stencil = {.depth = 1.0f, .stencil = 0}},
	    .debug_name   = "depth",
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
	    .subresource_range = {.aspect_mask = CRGPU_ASPECT_DEPTH_BIT, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	result = crgpu_image_view_create(s->depth_image, &view_desc, &s->depth_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_view_create (depth): %s\n", cr_result_str(result));
		return false;
	}
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	return sample_one_time_submit(app, cmd);
}

// Records each frame slot's bundle: once at init, and again on a resize,
// since a bundle is recorded for one viewport and scissor.
static bool record_bundles(sample_app *app, Bundles *s, uint32_t width, uint32_t height) {
	const crgpu_bundle_inheritance_desc inheritance = {
	    .base                     = {CR_STRUCT_TYPE_GPU_BUNDLE_INHERITANCE_DESC, NULL},
	    .color_attachment_formats = {sample_back_buffer_format(app)},
	    .color_attachment_count   = 1,
	    .depth_format             = CRGPU_FORMAT_D32_FLOAT,
	    .viewport                 = full_viewport(width, height),
	    .scissor_rect             = full_scissor(width, height),
	};
	for (uint32_t f = 0; f < sample_frames_in_flight(app); ++f) {
		if (!s->bundle_allocators[f]) {
			const crgpu_command_allocator_desc allocator_desc = {
			    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
			    .type = CRGPU_COMMAND_LIST_TYPE_BUNDLE,
			};
			CR_RESULT result = crgpu_command_allocator_create(sample_device(app), &allocator_desc, &s->bundle_allocators[f]);
			if ((result == CR_SUCCESS))
				result = crgpu_command_list_create(s->bundle_allocators[f], &s->bundles[f]);
			if (CR_FAILED(result)) {
				fprintf(stderr, "the bundle's allocator and list: %s\n", cr_result_str(result));
				return false;
			}
		} else {
			// Nothing in flight uses it: the resize waited for the GPU.
			const CR_RESULT result = crgpu_command_allocator_reset(s->bundle_allocators[f]);
			if (CR_FAILED(result)) {
				fprintf(stderr, "crgpu_command_allocator_reset (bundle): %s\n", cr_result_str(result));
				return false;
			}
		}
		crgpu_command_list_begin_bundle(s->bundles[f], &inheritance);
		const bool recorded =
		    record_city_draws(s->bundles[f], s->pipeline, s->vertex_buffer_view, s->index_buffer_view, s->index_count, s->frame_sets[f], s->cbv_stride);
		crgpu_command_list_end(s->bundles[f]);
		if (!recorded)
			return false;
	}
	return true;
}

static bool bundles_init(sample_app *app, void *user) {
	Bundles *s                = (Bundles *) user;
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);
	s->use_bundles            = !s->start_direct;
	sample_camera_init(&s->camera, ((CITY_COLUMN_COUNT - 1) / 2.0f) * CITY_SPACING_INTERVAL, 8.0f, 30.0f);
	s->camera.move_speed = CITY_SPACING_INTERVAL * 2.0f;

	// The mesh: occcity.bin's vertices and indices, each range checked
	// against the file before it is read.
	void *file          = NULL;
	uint64_t file_size  = 0;
	if (!sample_file_read("occcity.bin", &file, &file_size))
		return false;
	const uint8_t *mesh = (const uint8_t *) file;
	bool ok             = sample_file_range("occcity.bin", file_size, VERTEX_DATA_OFFSET, VERTEX_DATA_SIZE, "the vertices") &&
	          sample_file_range("occcity.bin", file_size, INDEX_DATA_OFFSET, INDEX_DATA_SIZE, "the indices") &&
	          create_filled_buffer(device, CRGPU_BUFFER_USAGE_VERTEX, mesh + VERTEX_DATA_OFFSET, VERTEX_DATA_SIZE, "city vertices", &s->vertex_buffer) &&
	          create_filled_buffer(device, CRGPU_BUFFER_USAGE_INDEX, mesh + INDEX_DATA_OFFSET, INDEX_DATA_SIZE, "city indices", &s->index_buffer);
	sample_file_free(file);
	if (!ok)
		return false;
	const crgpu_buffer_view_desc vertex_view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = VERTEX_STRIDE,
	    .size                      = VERTEX_DATA_SIZE,
	};
	const crgpu_buffer_view_desc index_view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->index_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = 4,
	    .size                      = INDEX_DATA_SIZE,
	};
	CR_RESULT result = crgpu_buffer_view_create(s->vertex_buffer, &vertex_view_desc, &s->vertex_buffer_view);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_view_create(s->index_buffer, &index_view_desc, &s->index_buffer_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create: %s\n", cr_result_str(result));
		return false;
	}
	s->index_count = INDEX_DATA_SIZE / 4;

	// Each building's constants: a slice of its frame's buffer, reached by
	// the frame's one set at the slice's offset (a dynamic uniform buffer).
	const uint32_t alignment = sample_adapter_properties(app)->uniform_buffer_offset_alignment;
	s->cbv_stride            = (uint32_t) ((sizeof(ObjectCB) + alignment - 1) / alignment * alignment);
	const crgpu_descriptor_set_layout_desc cbv_layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX}},
	    .binding_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &cbv_layout_desc, &s->cbv_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc cbv_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = frames,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .count = frames}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_pool_create(device, &cbv_pool_desc, &s->cbv_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create: %s\n", cr_result_str(result));
		return false;
	}
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, (uint64_t) s->cbv_stride * CITY_OBJECT_COUNT, "object constants", &s->cbv_buffers))
		return false;
	for (uint32_t f = 0; f < frames; ++f) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->cbv_pool,
		    .set_layouts = {s->cbv_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->frame_sets[f]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create: %s\n", cr_result_str(result));
			return false;
		}
		// The binding reads one building's constants; each draw's offset
		// says whose.
		const crgpu_descriptor_buffer_info buffer_info = {.buffer = s->cbv_buffers.buffers[f], .offset = 0, .range = sizeof(ObjectCB)};
		const crgpu_write_descriptor_set write         = {
		    .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
		    .dst_set          = s->frame_sets[f],
		    .dst_binding      = 0,
		    .descriptor_count = 1,
		    .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
		    .buffer_info      = &buffer_info,
		};
		crgpu_device_update_descriptor_sets(device, &write, 1);
	}
	for (uint32_t row = 0; row < CITY_ROW_COUNT; row++) {
		for (uint32_t col = 0; col < CITY_COLUMN_COUNT; col++) {
			const uint32_t i = row * CITY_COLUMN_COUNT + col;
			sample_mat4_translation(col * CITY_SPACING_INTERVAL, CITY_RISE * (float) i, -(float) row * CITY_SPACING_INTERVAL, s->model_matrices[i]);
			// The colour is written once into every frame's buffer; only the
			// matrix changes from frame to frame.
			float color[3];
			hsl_to_rgb_f((float) i / (float) CITY_OBJECT_COUNT, 0.6f, 0.55f, color);
			for (uint32_t f = 0; f < frames; ++f) {
				ObjectCB *cb = (ObjectCB *) ((uint8_t *) s->cbv_buffers.mapped[f] + (size_t) i * s->cbv_stride);
				cb->color[0] = color[0];
				cb->color[1] = color[1];
				cb->color[2] = color[2];
				cb->color[3] = 1.0f;
				result       = crgpu_buffer_flush(s->cbv_buffers.buffers[f], (uint64_t) i * s->cbv_stride + offsetof(ObjectCB, color), sizeof(cb->color));
				if (CR_FAILED(result)) {
					fprintf(stderr, "crgpu_buffer_flush (colours): %s\n", cr_result_str(result));
					return false;
				}
			}
		}
	}

	s->vertex_module   = sample_create_shader_module(app, &scene_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->vertex_module || !s->fragment_module)
		return false;
	const crgpu_graphics_pipeline_desc pipeline_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->vertex_module,
	    .fragment_module = s->fragment_module,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(Vertex, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(Vertex, normal)},
	        },
	    .vertex_attribute_count      = 2,
	    .vertex_bindings             = {{.binding = 0, .stride = sizeof(Vertex), .per_instance = false}},
	    .vertex_binding_count        = 1,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                   = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw              = true,
	    .depth_test_enable           = true,
	    .depth_write_enable          = true,
	    .depth_compare_op            = CRGPU_COMPARE_OP_LESS,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_D32_FLOAT,
	    .descriptor_set_layouts      = {s->cbv_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return create_depth(app, s, sample_width(app), sample_height(app)) && record_bundles(app, s, sample_width(app), sample_height(app));
}

// The depth buffer follows the back buffers, and the bundles are recorded
// again for the new viewport; no frame is in flight here.
static bool bundles_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	Bundles *s = (Bundles *) user;
	return create_depth(app, s, width, height) && record_bundles(app, s, width, height);
}

// --direct: start with the draws recorded every frame (C's other mode), so
// an unattended run can capture it.
static bool bundles_parse_argument(void *user, int argc, char **argv, int *i) {
	(void) argc;
	if (strcmp(argv[*i], "--direct") != 0)
		return false;
	((Bundles *) user)->start_direct = true;
	return true;
}

static void bundles_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	sample_camera_update(&((Bundles *) user)->camera, (float) delta);
}

static void bundles_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	Bundles *s = (Bundles *) user;
	if (event->down && !event->repeat && event->key == SDLK_C) {
		s->use_bundles = !s->use_bundles;
		sample_set_title_detail(app, s->use_bundles ? "Bundles on" : "Bundles off: recorded every frame");
		printf("Bundles %s\n", s->use_bundles ? "on (recorded once, replayed)" : "off (recorded again every frame)");
	}
	sample_camera_on_key(&s->camera, event);
}

static void bundles_mouse(sample_app *app, void *user, const SDL_Event *event) {
	(void) app;
	sample_camera_on_mouse(&((Bundles *) user)->camera, event);
}

static bool bundles_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	Bundles *s             = (Bundles *) user;
	crgpu_command_list cmd = frame->cmd;

	// This frame's matrices, into this frame slot's buffer.
	float view[16], proj[16], view_proj[16];
	sample_camera_view(&s->camera, view);
	sample_mat4_perspective_rh(0.8f, (float) frame->width / (float) frame->height, 1.0f, 1000.0f, proj);
	sample_mat4_multiply(proj, view, view_proj);
	for (uint32_t i = 0; i < CITY_OBJECT_COUNT; i++) {
		float mvp[16];
		sample_mat4_multiply(view_proj, s->model_matrices[i], mvp);
		sample_per_frame_buffer_write(&s->cbv_buffers, frame, (uint64_t) i * s->cbv_stride, mvp, sizeof(mvp));
	}

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {{.image_view = frame->back_buffer, .load_op = CRGPU_LOAD_OP_CLEAR, .store_op = CRGPU_STORE_OP_STORE, .clear_color = {0.0f, 0.2f, 0.4f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width            = frame->width,
	    .height           = frame->height,
	    .will_execute_bundles = s->use_bundles,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	// The viewport and scissor are set on the frame's list: a bundle can't
	// set its own (record_city_draws). They are the two the bundles were
	// recorded with.
	const CRGPU_VIEWPORT viewport   = full_viewport(frame->width, frame->height);
	const CRGPU_SCISSOR_RECT scissor = full_scissor(frame->width, frame->height);
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	if (s->use_bundles) {
		// Executing a bundle needs the list's descriptor heaps to match the
		// bundle's on D3D12: bind the pipeline (the root signature, before
		// any descriptor table) and the frame's set on the list to set them;
		// the bundle's own binds replace what this sets.
		crgpu_command_list_bind_graphics_pipeline(cmd, s->pipeline);
		const uint32_t first_offset = 0;
		const CR_RESULT bound = crgpu_command_list_bind_graphics_descriptor_sets_dynamic(cmd, s->pipeline, 0, &s->frame_sets[frame->index], 1, &first_offset, 1);
		if (CR_FAILED(bound)) {
			fprintf(stderr, "crgpu_command_list_bind_graphics_descriptor_sets_dynamic: %s\n", cr_result_str(bound));
			return false;
		}
		crgpu_command_list_execute_bundle(cmd, s->bundles[frame->index]);
	} else if (!record_city_draws(cmd, s->pipeline, s->vertex_buffer_view, s->index_buffer_view, s->index_count, s->frame_sets[frame->index],
	                              s->cbv_stride)) {
		return false;
	}
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void bundles_destroy(sample_app *app, void *user) {
	(void) app;
	Bundles *s = (Bundles *) user;
	for (uint32_t f = 0; f < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++f) {
		crgpu_command_list_destroy(s->bundles[f]);
		crgpu_command_allocator_destroy(s->bundle_allocators[f]);
	}
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	sample_per_frame_buffer_destroy(&s->cbv_buffers);
	crgpu_descriptor_pool_destroy(s->cbv_pool);
	crgpu_descriptor_set_layout_destroy(s->cbv_layout);
	crgpu_buffer_view_destroy(s->index_buffer_view);
	crgpu_buffer_destroy(s->index_buffer);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the projection follows the
	// aspect, and the bundles are recorded again for the new viewport.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU Bundles",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	    .usage           = "  --direct                start with the draws recorded every frame, not the bundles\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = bundles_parse_argument,
	    .init    = bundles_init,
	    .resize  = bundles_resize,
	    .update  = bundles_update,
	    .render  = bundles_render,
	    .key     = bundles_key,
	    .mouse   = bundles_mouse,
	    .destroy = bundles_destroy,
	};
	static Bundles state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
