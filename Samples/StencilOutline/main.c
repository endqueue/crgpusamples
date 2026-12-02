//
// StencilOutline: a sample of our own (Microsoft's set has no stencil
// sample), over the samples' framework (Framework/: the window, the device,
// the swap chain, frames in flight) - see ../../README.md and README.md.
//
// What it shows: the stencil test (card A5), a
// crgpu_graphics_pipeline_stencil_desc chained onto a pipeline and the
// reference set per draw with crgpu_command_list_set_stencil_reference.
// Three overlapping shapes, turning, each drawn with the depth test and
// stencil REPLACE, so every pixel's stencil holds the number of the shape
// seen there. Then each shape again, a little larger, at its own depth, in
// the outline colour, with the stencil test NOT_EQUAL to its own number:
// nothing lands on the shape's own pixels, the rim around them is drawn,
// and the depth test keeps a shape's rim behind whatever is in front of it.
// One pipeline a pass, one reference a draw.
//
// --no-stencil draws the outlines with no stencil test: each covers its own
// shape, the "feature off" picture (run_all.sh never runs it; it must fail
// against the reference).
//
// The depth and stencil format is the first of D32_FLOAT_S8X24_UINT and
// D24_UNORM_S8_UINT the adapter takes as a depth/stencil attachment
// (crgpu_adapter_get_format_capabilities): Apple GPUs have no D24_S8, and a
// Vulkan device has at least one of the two.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "flat_frag.shader.h"
#include "shape_vert.shader.h"

#define SHAPE_COUNT 3
// A fan of triangles about the centre: one a point of the outline.
#define HEXAGON_POINTS 6
#define SQUARE_POINTS 4
#define STAR_POINTS 10
#define VERTEX_COUNT (3 * (HEXAGON_POINTS + SQUARE_POINTS + STAR_POINTS))
// How much larger an outline is than its shape.
#define OUTLINE_SCALE 1.08f

typedef struct Push {
	float transform[4]; // cos, sin, scale, depth
	float place[4];     // centre x, centre y, aspect
	float color[4];
} Push;

typedef struct Shape {
	uint32_t first_vertex;
	uint32_t vertex_count;
	float centre[2];
	float size;
	float depth;
	float turn;  // radians at time 0
	float speed; // radians a second
	float color[4];
	uint8_t stencil; // the number it writes
} Shape;

typedef struct StencilOutline {
	bool stencil_off; // --no-stencil
	double time;
	CRGPU_FORMAT depth_format;
	Shape shapes[SHAPE_COUNT];
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline shape_pipeline;
	crgpu_graphics_pipeline outline_pipeline;
	crgpu_image depth_image;
	crgpu_image_view depth_view;
} StencilOutline;

// A fan for an outline of `points` points, alternating between radius 1 and
// `inner` (a star; 1 for a regular polygon), the first at `start` radians.
static uint32_t write_fan(float (*out)[2], uint32_t points, float inner, float start) {
	const float pi = 3.14159265358979f;
	for (uint32_t i = 0; i < points; ++i) {
		const float a0 = start + 2.0f * pi * (float) i / (float) points;
		const float a1 = start + 2.0f * pi * (float) (i + 1) / (float) points;
		const float r0 = (i % 2 == 1) ? inner : 1.0f;
		const float r1 = ((i + 1) % 2 == 1) ? inner : 1.0f;
		out[3 * i + 0][0] = 0.0f;
		out[3 * i + 0][1] = 0.0f;
		out[3 * i + 1][0] = r0 * cosf(a0);
		out[3 * i + 1][1] = r0 * sinf(a0);
		out[3 * i + 2][0] = r1 * cosf(a1);
		out[3 * i + 2][1] = r1 * sinf(a1);
	}
	return 3 * points;
}

static void place_shapes(StencilOutline *s) {
	// Three shapes, each overlapping the next: the hexagon in front of the
	// square, the star in front of both.
	const Shape shapes[SHAPE_COUNT] = {
	    {0, 0, {-0.24f, 0.10f}, 0.44f, 0.40f, 0.0f, 0.35f, {0.10f, 0.62f, 0.62f, 1.0f}, 1},
	    {0, 0, {0.00f, -0.14f}, 0.40f, 0.60f, 0.3f, -0.25f, {0.90f, 0.72f, 0.18f, 1.0f}, 2},
	    {0, 0, {0.24f, 0.08f}, 0.46f, 0.20f, 0.0f, 0.50f, {0.80f, 0.16f, 0.22f, 1.0f}, 3},
	};
	memcpy(s->shapes, shapes, sizeof(shapes));
	s->shapes[0].first_vertex = 0;
	s->shapes[0].vertex_count = 3 * HEXAGON_POINTS;
	s->shapes[1].first_vertex = 3 * HEXAGON_POINTS;
	s->shapes[1].vertex_count = 3 * SQUARE_POINTS;
	s->shapes[2].first_vertex = 3 * (HEXAGON_POINTS + SQUARE_POINTS);
	s->shapes[2].vertex_count = 3 * STAR_POINTS;
}

static bool create_vertices(sample_app *app, StencilOutline *s) {
	float vertices[VERTEX_COUNT][2];
	uint32_t at = 0;
	at += write_fan(vertices + at, HEXAGON_POINTS, 1.0f, 0.0f);
	at += write_fan(vertices + at, SQUARE_POINTS, 1.0f, 0.785398f);
	at += write_fan(vertices + at, STAR_POINTS, 0.45f, 1.570796f);

	const crgpu_buffer_desc buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = sizeof(vertices),
	    .debug_name  = "shape vertices",
	};
	CR_RESULT result = crgpu_buffer_create(sample_device(app), &buffer_desc, &s->vertex_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_create (vertices): %s\n", cr_result_str(result));
		return false;
	}
	void *mapped = NULL;
	result       = crgpu_buffer_map(s->vertex_buffer, 0, 0, &mapped);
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
	const crgpu_buffer_view_desc view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = 2 * sizeof(float),
	    .size                      = sizeof(vertices),
	};
	result = crgpu_buffer_view_create(s->vertex_buffer, &view_desc, &s->vertex_buffer_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// The first depth and stencil format the adapter renders to.
static bool choose_depth_format(sample_app *app, StencilOutline *s) {
	const CRGPU_FORMAT candidates[2] = {CRGPU_FORMAT_D32_FLOAT_S8X24_UINT, CRGPU_FORMAT_D24_UNORM_S8_UINT};
	for (int i = 0; i < 2; ++i) {
		CRGPU_FORMAT_CAPABILITIES caps = 0;
		if (crgpu_adapter_get_format_capabilities(sample_adapter(app), candidates[i], &caps) == CR_SUCCESS &&
		    (caps & CRGPU_FORMAT_CAPABILITY_DEPTH_STENCIL_ATTACHMENT)) {
			s->depth_format = candidates[i];
			printf("Depth and stencil format: %s\n", i == 0 ? "D32_FLOAT_S8X24_UINT" : "D24_UNORM_S8_UINT");
			return true;
		}
	}
	fprintf(stderr, "The adapter renders to no depth and stencil format\n");
	return false;
}

// The depth and stencil image at the back buffers' size, moved once into
// the layout it keeps. Made again on a resize.
static bool create_depth(sample_app *app, StencilOutline *s, uint32_t width, uint32_t height) {
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	s->depth_view                     = NULL;
	s->depth_image                    = NULL;
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = s->depth_format,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .clear_value  = {.format = s->depth_format, .depth_stencil = {.depth = 1.0f, .stencil = 0}},
	    .debug_name   = "depth and stencil",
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
	    .subresource_range = {.aspect_mask       = CRGPU_IMAGE_ASPECT_DEPTH | CRGPU_IMAGE_ASPECT_STENCIL,
	                          .base_mip_level    = 0,
	                          .mip_level_count   = 1,
	                          .base_array_layer  = 0,
	                          .array_layer_count = 1},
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

static crgpu_stencil_face_desc face(CRGPU_STENCIL_OP pass, CRGPU_COMPARE_OP compare) {
	const crgpu_stencil_face_desc f = {
	    .fail_op       = CRGPU_STENCIL_OP_KEEP,
	    .pass_op       = pass,
	    .depth_fail_op = CRGPU_STENCIL_OP_KEEP,
	    .compare_op    = compare,
	};
	return f;
}

static bool outline_init(sample_app *app, void *user) {
	StencilOutline *s         = (StencilOutline *) user;
	const crgpu_device device = sample_device(app);
	place_shapes(s);
	if (!choose_depth_format(app, s) || !create_vertices(app, s))
		return false;
	s->vertex_module   = sample_create_shader_module(app, &shape_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &flat_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->vertex_module || !s->fragment_module)
		return false;

	// The shapes: depth tested and written, and the stencil set to the
	// reference wherever a shape is seen (REPLACE where both tests pass;
	// a shape hidden behind another keeps the nearer one's number).
	const crgpu_graphics_pipeline_stencil_desc write_number = {
	    .base       = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_STENCIL_DESC, NULL},
	    .front      = face(CRGPU_STENCIL_OP_REPLACE, CRGPU_COMPARE_OP_ALWAYS),
	    .back       = face(CRGPU_STENCIL_OP_REPLACE, CRGPU_COMPARE_OP_ALWAYS),
	    .read_mask  = 0xFF,
	    .write_mask = 0xFF,
	};
	crgpu_graphics_pipeline_desc pipeline_desc = {
	    .base                     = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, &write_number.base},
	    .debug_name               = "shapes",
	    .vertex_module            = s->vertex_module,
	    .fragment_module          = s->fragment_module,
	    .vertex_attributes        = {{.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32_FLOAT, .offset = 0}},
	    .vertex_attribute_count   = 1,
	    .vertex_bindings          = {{.binding = 0, .stride = 2 * sizeof(float), .per_instance = false}},
	    .vertex_binding_count     = 1,
	    .primitive_topology       = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw           = true,
	    .depth_test_enable        = true,
	    .depth_write_enable       = true,
	    .depth_compare_op         = CRGPU_COMPARE_OP_LESS,
	    .color_attachment_formats = {sample_back_buffer_format(app)},
	    .color_attachment_count   = 1,
	    .depth_format             = s->depth_format,
	    .push_constant_ranges     = {{.stage_flags = CRGPU_SHADER_STAGE_VERTEX | CRGPU_SHADER_STAGE_FRAGMENT, .offset = 0, .size = sizeof(Push)}},
	    .push_constant_range_count = 1,
	};
	CR_RESULT result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->shape_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (shapes): %s\n", cr_result_str(result));
		return false;
	}

	// The outlines: each at its shape's own depth, tested LESS_OR_EQUAL and
	// not written, and kept off every pixel whose stencil is the shape's own
	// number (NOT_EQUAL to the reference, nothing written).
	const crgpu_graphics_pipeline_stencil_desc not_own = {
	    .base       = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_STENCIL_DESC, NULL},
	    .front      = face(CRGPU_STENCIL_OP_KEEP, CRGPU_COMPARE_OP_NOT_EQUAL),
	    .back       = face(CRGPU_STENCIL_OP_KEEP, CRGPU_COMPARE_OP_NOT_EQUAL),
	    .read_mask  = 0xFF,
	    .write_mask = 0x00,
	};
	pipeline_desc.base.next          = s->stencil_off ? NULL : &not_own.base;
	pipeline_desc.debug_name         = s->stencil_off ? "outlines, no stencil test" : "outlines";
	pipeline_desc.depth_write_enable = false;
	pipeline_desc.depth_compare_op   = CRGPU_COMPARE_OP_LESS_OR_EQUAL;
	result                           = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->outline_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (outlines): %s\n", cr_result_str(result));
		return false;
	}
	return create_depth(app, s, sample_width(app), sample_height(app));
}

static bool outline_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return create_depth(app, (StencilOutline *) user, width, height);
}

static void outline_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) delta;
	((StencilOutline *) user)->time = time;
}

static void draw_shape(crgpu_command_list cmd, crgpu_graphics_pipeline pipeline, const Shape *shape, double time, float aspect, float scale,
                       const float color[4]) {
	const float turn = shape->turn + shape->speed * (float) time;
	const Push push  = {
        {cosf(turn), sinf(turn), shape->size * scale, shape->depth},
        {shape->centre[0], shape->centre[1], aspect, 0.0f},
        {color[0], color[1], color[2], color[3]},
    };
	crgpu_command_list_push_graphics_constants(cmd, pipeline, 0, sizeof(push), &push);
	crgpu_command_list_draw(cmd, shape->vertex_count, shape->first_vertex);
}

static bool outline_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	StencilOutline *s      = (StencilOutline *) user;
	crgpu_command_list cmd = frame->cmd;
	const float aspect     = (float) frame->width / (float) frame->height;

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments      = {{.image_view  = frame->back_buffer,
	                                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                                .store_op    = CRGPU_STORE_OP_STORE,
	                                .clear_color = {0.09f, 0.11f, 0.15f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment       = {.image_view       = s->depth_view,
	                               .depth_load_op    = CRGPU_LOAD_OP_CLEAR,
	                               .depth_store_op   = CRGPU_STORE_OP_DONT_CARE,
	                               .stencil_load_op  = CRGPU_LOAD_OP_CLEAR,
	                               .stencil_store_op = CRGPU_STORE_OP_DONT_CARE,
	                               .clear_depth      = 1.0f,
	                               .clear_stencil    = 0},
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &pass);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->vertex_buffer_view);

	// Each shape writes its own number.
	crgpu_command_list_bind_graphics_pipeline(cmd, s->shape_pipeline);
	for (int i = 0; i < SHAPE_COUNT; ++i) {
		crgpu_command_list_set_stencil_reference(cmd, s->shapes[i].stencil);
		draw_shape(cmd, s->shape_pipeline, &s->shapes[i], s->time, aspect, 1.0f, s->shapes[i].color);
	}

	// Each outline is kept off its own shape's number. The bind left the
	// reference undefined (crgpu.h): each draw sets it again.
	const float outline_color[4] = {1.0f, 0.93f, 0.70f, 1.0f};
	crgpu_command_list_bind_graphics_pipeline(cmd, s->outline_pipeline);
	for (int i = 0; i < SHAPE_COUNT; ++i) {
		if (!s->stencil_off)
			crgpu_command_list_set_stencil_reference(cmd, s->shapes[i].stencil);
		draw_shape(cmd, s->outline_pipeline, &s->shapes[i], s->time, aspect, OUTLINE_SCALE, outline_color);
	}

	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static bool outline_parse_argument(void *user, int argc, char **argv, int *i) {
	(void) argc;
	if (strcmp(argv[*i], "--no-stencil") == 0) {
		((StencilOutline *) user)->stencil_off = true;
		return true;
	}
	return false;
}

static void outline_destroy(sample_app *app, void *user) {
	(void) app;
	StencilOutline *s = (StencilOutline *) user;
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_graphics_pipeline_destroy(s->outline_pipeline);
	crgpu_graphics_pipeline_destroy(s->shape_pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	static const sample_desc desc = {
	    .name               = "Carrottus GPU StencilOutline",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // No descriptor set: a small budget, the caller's to choose.
	    .max_descriptors = 16,
	    .max_samplers    = 4,
	    .usage           = "  --no-stencil  draw the outlines with no stencil test (the feature off)\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = outline_parse_argument,
	    .init           = outline_init,
	    .resize         = outline_resize,
	    .update         = outline_update,
	    .render         = outline_render,
	    .destroy        = outline_destroy,
	};
	StencilOutline state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
