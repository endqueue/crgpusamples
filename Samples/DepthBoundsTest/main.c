//
// Carrottus GPU port of D3D12DepthBoundsTest from Microsoft's
// DirectX-Graphics-Samples. Same scene (one unindexed triangle whose three
// vertices sit at different depths) and the same animated depth bounds
// window, over the samples' framework (Framework/: the window, the device,
// the swap chain, frames in flight) - see ../../README.md.
//
// What it shows: crgpu_command_list_set_depth_bounds and a pipeline's
// depth_bounds_test_enable. A first pass draws the triangle and writes its
// depth; a second draws it again in a highlight colour with the depth test
// off and the bounds test on, so only pixels whose stored depth lies inside
// the animated [min, max] window are highlighted.
//
// One deviation: the original's first pass is depth-only, with no colour
// written. Carrottus GPU has no pipeline without a fragment stage and no
// colour write mask (a gap), so the first pass draws the triangle's own
// colours and the second highlights over them.
//
// The depth bounds test is optional: an adapter without
// CRGPU_FEATURE_DEPTH_BOUNDS_TEST (Metal before Apple10) runs the sample
// with no bounds window, every pixel highlighted.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "highlight_frag.shader.h"
#include "triangle_frag.shader.h"
#include "triangle_vert.shader.h"

// aspect_mask is a plain uint64_t on crgpu_image_subresource_range (see
// crgpu.h): Carrottus GPU has no constant of its own for it yet, so this is
// VK_IMAGE_ASPECT_DEPTH_BIT's value, which every backend reads.
#define CRGPU_ASPECT_DEPTH_BIT 0x00000002u

typedef struct Vertex {
	float position[3];
	float color[4];
} Vertex;

typedef struct DepthBoundsTest {
	bool depth_bounds;
	uint32_t frame_number;
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_shader_module highlight_module;
	crgpu_graphics_pipeline prime_pipeline;
	crgpu_graphics_pipeline bounds_pipeline;
	crgpu_image depth_image;
	crgpu_image_view depth_view;
} DepthBoundsTest;

// The triangle for an aspect ratio, its vertices at depths 0.1, 0.9 and
// 0.5, as the original's.
static bool write_vertices(DepthBoundsTest *s, float aspect_ratio) {
	// Carrottus GPU's clip space is +Y up on every backend, as the
	// original's is: its vertices as they are, the top at the top.
	const Vertex vertices[3] = {
	    {{0.00f, 0.25f * aspect_ratio, 0.1f}, {1.0f, 0.0f, 0.0f, 1.0f}},  // top, red
	    {{0.25f, -0.25f * aspect_ratio, 0.9f}, {0.0f, 1.0f, 0.0f, 1.0f}}, // right, green
	    {{-0.25f, -0.25f * aspect_ratio, 0.5f}, {0.0f, 0.0f, 1.0f, 1.0f}}, // left, blue
	};
	void *mapped     = NULL;
	CR_RESULT result = crgpu_buffer_map(s->vertex_buffer, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_map (vertices): %s\n", cr_result_str(result));
		return false;
	}
	memcpy(mapped, vertices, sizeof(vertices));
	result = crgpu_buffer_flush(s->vertex_buffer, 0, 0);
	crgpu_buffer_unmap(s->vertex_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush (vertices): %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// The depth buffer at the back buffers' size, moved once into the layout it
// keeps for its life. Made again on a resize.
static bool create_depth(sample_app *app, DepthBoundsTest *s, uint32_t width, uint32_t height) {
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

static bool bounds_init(sample_app *app, void *user) {
	DepthBoundsTest *s        = (DepthBoundsTest *) user;
	const crgpu_device device = sample_device(app);

	s->depth_bounds = (sample_device_features(app) & CRGPU_FEATURE_DEPTH_BOUNDS_TEST) != 0;
	printf("Depth bounds test supported: %s\n", s->depth_bounds ? "yes" : "no (the bounds window has no effect)");

	const crgpu_buffer_desc vertex_buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = 3 * sizeof(Vertex),
	    .debug_name  = "triangle vertices",
	};
	CR_RESULT result = crgpu_buffer_create(device, &vertex_buffer_desc, &s->vertex_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_create (vertices): %s\n", cr_result_str(result));
		return false;
	}
	if (!write_vertices(s, (float) sample_width(app) / (float) sample_height(app)))
		return false;
	const crgpu_buffer_view_desc vertex_buffer_view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = sizeof(Vertex),
	    .size                      = 3 * sizeof(Vertex),
	};
	result = crgpu_buffer_view_create(s->vertex_buffer, &vertex_buffer_view_desc, &s->vertex_buffer_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create: %s\n", cr_result_str(result));
		return false;
	}

	s->vertex_module    = sample_create_shader_module(app, &triangle_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module  = sample_create_shader_module(app, &triangle_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	s->highlight_module = sample_create_shader_module(app, &highlight_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->vertex_module || !s->fragment_module || !s->highlight_module)
		return false;

	// The first pass: the triangle's own colours, and its depth written with
	// an ordinary depth test.
	const crgpu_graphics_pipeline_desc prime_pipeline_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->vertex_module,
	    .fragment_module = s->fragment_module,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(Vertex, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(Vertex, color)},
	        },
	    .vertex_attribute_count   = 2,
	    .vertex_bindings          = {{.binding = 0, .stride = sizeof(Vertex), .per_instance = false}},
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
	result = crgpu_graphics_pipeline_create(device, &prime_pipeline_desc, &s->prime_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (prime): %s\n", cr_result_str(result));
		return false;
	}

	// The second: the same triangle in the highlight colour, the depth test
	// off and the bounds test on, so a fragment shows only where the depth
	// the first pass stored lies inside the bounds set.
	crgpu_graphics_pipeline_desc bounds_pipeline_desc = prime_pipeline_desc;
	bounds_pipeline_desc.fragment_module              = s->highlight_module;
	bounds_pipeline_desc.depth_test_enable            = false;
	bounds_pipeline_desc.depth_write_enable           = false;
	bounds_pipeline_desc.depth_bounds_test_enable     = s->depth_bounds;
	result = crgpu_graphics_pipeline_create(device, &bounds_pipeline_desc, &s->bounds_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (bounds): %s\n", cr_result_str(result));
		return false;
	}
	return create_depth(app, s, sample_width(app), sample_height(app));
}

// The triangle keeps its shape and the depth buffer follows the back
// buffers; no frame is in flight here.
static bool bounds_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	DepthBoundsTest *s = (DepthBoundsTest *) user;
	return write_vertices(s, (float) width / (float) height) && create_depth(app, s, width, height);
}

static void bounds_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	(void) delta;
	// The original's animation counts frames, not time.
	((DepthBoundsTest *) user)->frame_number++;
}

static bool bounds_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	DepthBoundsTest *s     = (DepthBoundsTest *) user;
	crgpu_command_list cmd = frame->cmd;

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {
	            {
	                .image_view  = frame->back_buffer,
	                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                .store_op    = CRGPU_STORE_OP_STORE,
	                .clear_color = {0.392f, 0.584f, 0.929f, 1.0f},
	            },
	        },
	    .color_attachment_count = 1,
	    .depth_attachment = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width            = frame->width,
	    .height           = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->vertex_buffer_view);

	// The depth attachment primed with the triangle's own depths.
	crgpu_command_list_bind_graphics_pipeline(cmd, s->prime_pipeline);
	crgpu_command_list_draw(cmd, 3, 0);

	// The bounds window slides across [0, 0.25] from each end, as the
	// original's sinf does.
	const float f = 0.125f + sinf((float) (s->frame_number & 0x7F) / 127.0f) * 0.125f;
	if (s->depth_bounds)
		crgpu_command_list_set_depth_bounds(cmd, 0.0f + f, 1.0f - f);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->bounds_pipeline);
	crgpu_command_list_draw(cmd, 3, 0);
	if (s->depth_bounds)
		crgpu_command_list_set_depth_bounds(cmd, 0.0f, 1.0f);

	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void bounds_destroy(sample_app *app, void *user) {
	(void) app;
	DepthBoundsTest *s = (DepthBoundsTest *) user;
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_graphics_pipeline_destroy(s->bounds_pipeline);
	crgpu_graphics_pipeline_destroy(s->prime_pipeline);
	crgpu_shader_module_destroy(s->highlight_module);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the back buffers and the depth
	// buffer follow it, and the triangle keeps its shape.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU DepthBoundsTest",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .optional_features  = CRGPU_FEATURE_DEPTH_BOUNDS_TEST,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	};
	static const sample_callbacks callbacks = {
	    .init    = bounds_init,
	    .resize  = bounds_resize,
	    .update  = bounds_update,
	    .render  = bounds_render,
	    .destroy = bounds_destroy,
	};
	DepthBoundsTest state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
