//
// Multisample: a sample of our own (Microsoft's set has no MSAA sample),
// over the samples' framework (Framework/: the window, the device, the swap
// chain, frames in flight) - see ../../README.md and README.md.
//
// What it shows: multisampling, resolve and alpha to coverage (card A4). A
// bed of leaves and grass, turning slowly. Each leaf is a quad its fragment
// shader cuts out by alpha (a pointed blade with slits between its veins);
// each blade of grass is a thin solid quad. They are drawn into a
// multisampled colour and depth target (crgpu_image_multisample_desc,
// CRGPU_IMAGE_USAGE_TRANSIENT_ATTACHMENT: never stored), by pipelines of the
// same sample count with alpha to coverage
// (crgpu_graphics_pipeline_multisample_desc), and the colour is resolved
// into the back buffer at the end of the pass (crgpu_rendering_resolve_desc).
// The grass's edges are smoothed by the samples alone; the leaves' cut-out
// edges by alpha to coverage, which turns alpha into the share of samples
// covered, so they stay soft where a 1x alpha test leaves stairs.
//
// M cycles the sample count through 1, 2, 4 and 8, each where the back
// buffer's format and D32_FLOAT report it
// (crgpu_adapter_get_format_capabilities); 1 draws into the back buffer
// directly, with no resolve. --samples N starts at N (default 4, the
// reference's); --samples 1 is the "feature off" picture (run_all.sh never
// runs it; it must fail against the reference).
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "leaf_frag.shader.h"
#include "leaf_vert.shader.h"

#define LEAF_COUNT 36
#define BLADE_COUNT 24
#define COUNTS 4 // 1, 2, 4, 8

typedef struct Push {
	float transform[4]; // cos, sin, scale, depth
	float place[4];     // centre x, centre y, aspect, 1 for a leaf (0: grass)
	float color[4];
} Push;

typedef struct Plant {
	float centre[2];
	float size;
	float depth;
	float turn;  // radians at time 0
	float speed; // radians a second
	float color[3];
	bool leaf;
} Plant;

typedef struct Multisample {
	uint32_t samples;    // the count drawn with now
	uint32_t start;      // --samples
	uint32_t supported;  // bit i: count 1 << i is reported for both formats
	double time;
	Plant plants[LEAF_COUNT + BLADE_COUNT];
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipelines[COUNTS]; // one a count, NULL where unreported
	// The multisampled targets (none at 1x) and the depth at every count.
	crgpu_image color_image, depth_image;
	crgpu_image_view color_view, depth_view;
	uint32_t width, height;
} Multisample;

// A small hash of an index to [0, 1): the layout is the same on every run
// and every platform, with no generator to seed.
static float hash01(uint32_t i, uint32_t salt) {
	uint32_t x = i * 747796405u + salt * 2891336453u + 1u;
	x          = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
	x          = (x >> 22u) ^ x;
	return (float) (x & 0xFFFFFFu) / 16777216.0f;
}

static void place_plants(Multisample *s) {
	for (uint32_t i = 0; i < LEAF_COUNT + BLADE_COUNT; ++i) {
		Plant *p = &s->plants[i];
		p->leaf  = i < LEAF_COUNT;
		if (p->leaf) {
			// Leaves on a jittered 9 x 4 grid, near ones lower and larger.
			const uint32_t col = i % 9, row = i / 9;
			p->centre[0] = -0.88f + 0.22f * (float) col + 0.12f * (hash01(i, 1) - 0.5f);
			p->centre[1] = 0.55f - 0.42f * (float) row + 0.10f * (hash01(i, 2) - 0.5f);
			p->size      = 0.16f + 0.05f * (float) row + 0.04f * hash01(i, 3);
			p->depth     = 0.8f - 0.15f * (float) row - 0.05f * hash01(i, 4);
			p->color[0]  = 0.18f + 0.20f * hash01(i, 5);
			p->color[1]  = 0.45f + 0.30f * hash01(i, 6);
			p->color[2]  = 0.12f + 0.10f * hash01(i, 7);
		} else {
			// Blades of grass along the bottom, in front.
			const uint32_t b = i - LEAF_COUNT;
			p->centre[0]     = -0.95f + 1.9f * ((float) b + hash01(i, 1)) / (float) BLADE_COUNT;
			p->centre[1]     = -0.80f + 0.10f * hash01(i, 2);
			p->size          = 0.25f + 0.15f * hash01(i, 3);
			p->depth         = 0.1f + 0.05f * hash01(i, 4);
			p->color[0]      = 0.40f + 0.20f * hash01(i, 5);
			p->color[1]      = 0.60f + 0.25f * hash01(i, 6);
			p->color[2]      = 0.15f;
		}
		p->turn  = 6.2831853f * hash01(i, 8);
		p->speed = (hash01(i, 9) - 0.5f) * (p->leaf ? 0.6f : 0.15f);
		if (!p->leaf)
			p->turn = 0.35f * (hash01(i, 8) - 0.5f); // upright, swaying
	}
}

static bool create_vertices(sample_app *app, Multisample *s) {
	// One quad, two triangles, corners at -1 and 1.
	static const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
	const crgpu_buffer_desc buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = sizeof(corners),
	    .debug_name  = "quad corners",
	};
	CR_RESULT result = crgpu_buffer_create(sample_device(app), &buffer_desc, &s->vertex_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_create (corners): %s\n", cr_result_str(result));
		return false;
	}
	void *mapped = NULL;
	result       = crgpu_buffer_map(s->vertex_buffer, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_map (corners): %s\n", cr_result_str(result));
		return false;
	}
	memcpy(mapped, corners, sizeof(corners));
	result = crgpu_buffer_flush(s->vertex_buffer, 0, 0);
	crgpu_buffer_unmap(s->vertex_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush (corners): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_buffer_view_desc view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = 2 * sizeof(float),
	    .size                      = sizeof(corners),
	};
	result = crgpu_buffer_view_create(s->vertex_buffer, &view_desc, &s->vertex_buffer_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static CRGPU_FORMAT_CAPABILITIES count_bit(uint32_t samples) {
	switch (samples) {
	case 2:
		return CRGPU_FORMAT_CAPABILITY_SAMPLE_COUNT_2;
	case 4:
		return CRGPU_FORMAT_CAPABILITY_SAMPLE_COUNT_4;
	case 8:
		return CRGPU_FORMAT_CAPABILITY_SAMPLE_COUNT_8;
	default:
		return 0;
	}
}

// Which counts both formats take, and the back buffer's resolve: what the
// adapter reports, never assumed.
static bool read_counts(sample_app *app, Multisample *s) {
	CRGPU_FORMAT_CAPABILITIES color = 0, depth = 0;
	CR_RESULT result = crgpu_adapter_get_format_capabilities(sample_adapter(app), sample_back_buffer_format(app), &color);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_adapter_get_format_capabilities (back buffer): %s\n", cr_result_str(result));
		return false;
	}
	result = crgpu_adapter_get_format_capabilities(sample_adapter(app), CRGPU_FORMAT_D32_FLOAT, &depth);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_adapter_get_format_capabilities (D32_FLOAT): %s\n", cr_result_str(result));
		return false;
	}
	s->supported = 1; // one sample, always
	printf("Sample counts:");
	for (uint32_t i = 1; i < COUNTS; ++i) {
		const CRGPU_FORMAT_CAPABILITIES bit = count_bit(1u << i);
		if ((color & bit) && (depth & bit) && (color & CRGPU_FORMAT_CAPABILITY_RESOLVE)) {
			s->supported |= 1u << i;
			printf(" %u", 1u << i);
		}
	}
	printf(" (and 1)\n");
	if (!(s->supported & (s->start >> 1 ? s->start : 1))) {
		fprintf(stderr, "--samples %u: the adapter doesn't report it for the back buffer's format and D32_FLOAT\n", s->start);
		return false;
	}
	return true;
}

static uint32_t count_index(uint32_t samples) {
	return samples == 1 ? 0 : samples == 2 ? 1 : samples == 4 ? 2 : 3;
}

static bool create_pipelines(sample_app *app, Multisample *s) {
	for (uint32_t i = 0; i < COUNTS; ++i) {
		if (!(s->supported & (1u << i)))
			continue;
		// Alpha to coverage at every count: at 1x it is a hard cut at alpha
		// 0.5, the stairs the samples remove.
		const crgpu_graphics_pipeline_multisample_desc multisample = {
		    .base              = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_MULTISAMPLE_DESC, NULL},
		    .sample_count      = 1u << i,
		    .alpha_to_coverage = true,
		};
		const crgpu_graphics_pipeline_desc pipeline_desc = {
		    .base                     = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, &multisample.base},
		    .debug_name               = "plants",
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
		    .depth_format             = CRGPU_FORMAT_D32_FLOAT,
		    .push_constant_ranges     = {{.stage_flags = CRGPU_SHADER_STAGE_VERTEX | CRGPU_SHADER_STAGE_FRAGMENT, .offset = 0, .size = sizeof(Push)}},
		    .push_constant_range_count = 1,
		};
		const CR_RESULT result = crgpu_graphics_pipeline_create(sample_device(app), &pipeline_desc, &s->pipelines[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_graphics_pipeline_create (%ux): %s\n", 1u << i, cr_result_str(result));
			return false;
		}
	}
	return true;
}

static void destroy_targets(Multisample *s) {
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_image_view_destroy(s->color_view);
	crgpu_image_destroy(s->color_image);
	s->depth_view  = NULL;
	s->depth_image = NULL;
	s->color_view  = NULL;
	s->color_image = NULL;
}

static bool create_view(crgpu_image image, CRGPU_IMAGE_ASPECT aspect, crgpu_image_view *out, const char *what) {
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = image,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = aspect, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	const CR_RESULT result = crgpu_image_view_create(image, &view_desc, out);
	if (CR_FAILED(result))
		fprintf(stderr, "crgpu_image_view_create (%s): %s\n", what, cr_result_str(result));
	return !CR_FAILED(result);
}

// The targets at the back buffers' size and the current count, moved once
// into the layouts they keep. Transient above 1x: drawn, resolved and never
// stored. Made again on a resize and on M.
static bool create_targets(sample_app *app, Multisample *s, uint32_t width, uint32_t height) {
	destroy_targets(s);
	s->width                                   = width;
	s->height                                  = height;
	const crgpu_image_multisample_desc samples = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_MULTISAMPLE_DESC, NULL},
	    .sample_count = s->samples,
	};
	const CRGPU_IMAGE_USAGE transient = s->samples > 1 ? CRGPU_IMAGE_USAGE_TRANSIENT_ATTACHMENT : 0;
	crgpu_image_desc image_desc       = {
	          .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, &samples.base},
	          .usage        = CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT | transient,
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
		fprintf(stderr, "crgpu_image_create (depth, %ux): %s\n", s->samples, cr_result_str(result));
		return false;
	}
	if (!create_view(s->depth_image, CRGPU_IMAGE_ASPECT_DEPTH, &s->depth_view, "depth"))
		return false;
	if (s->samples > 1) {
		image_desc.usage                = CRGPU_IMAGE_USAGE_COLOR_ATTACHMENT | transient;
		image_desc.format               = sample_back_buffer_format(app);
		image_desc.clear_value.format   = image_desc.format;
		image_desc.clear_value.color[0] = 0.62f;
		image_desc.clear_value.color[1] = 0.78f;
		image_desc.clear_value.color[2] = 0.86f;
		image_desc.clear_value.color[3] = 1.0f;
		image_desc.debug_name           = "multisampled colour";
		result                          = crgpu_image_create(sample_device(app), &image_desc, &s->color_image);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_image_create (colour, %ux): %s\n", s->samples, cr_result_str(result));
			return false;
		}
		if (!create_view(s->color_image, CRGPU_IMAGE_ASPECT_COLOR, &s->color_view, "colour"))
			return false;
	}
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	if (s->color_image)
		crgpu_command_list_image_barrier(cmd, s->color_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	return sample_one_time_submit(app, cmd);
}

static bool multisample_init(sample_app *app, void *user) {
	Multisample *s = (Multisample *) user;
	place_plants(s);
	s->samples = s->start;
	if (!read_counts(app, s) || !create_vertices(app, s))
		return false;
	s->vertex_module   = sample_create_shader_module(app, &leaf_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &leaf_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->vertex_module || !s->fragment_module || !create_pipelines(app, s))
		return false;
	printf("Drawing at %ux\n", s->samples);
	return create_targets(app, s, sample_width(app), sample_height(app));
}

static bool multisample_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return create_targets(app, (Multisample *) user, width, height);
}

static void multisample_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) delta;
	((Multisample *) user)->time = time;
}

static void multisample_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	Multisample *s = (Multisample *) user;
	if (!event->down || event->repeat || event->key != SDLK_M)
		return;
	// The next count the adapter reports, wrapping to 1.
	uint32_t next = s->samples;
	do {
		next = next == 8 ? 1 : next * 2;
	} while (!(s->supported & (1u << count_index(next))));
	if (next == s->samples)
		return;
	// The targets are the frames': let every frame in flight finish first.
	if (!sample_wait_idle(app))
		return;
	s->samples = next;
	printf("Drawing at %ux\n", s->samples);
	if (!create_targets(app, s, s->width, s->height))
		fprintf(stderr, "The %ux targets weren't made\n", s->samples);
}

static void draw_plant(crgpu_command_list cmd, crgpu_graphics_pipeline pipeline, const Plant *p, double time, float aspect) {
	const float turn = p->turn + p->speed * (float) (p->leaf ? time : sin(time * 0.8 + p->centre[0] * 3.0));
	const Push push  = {
        {cosf(turn), sinf(turn), p->size, p->depth},
        {p->centre[0], p->centre[1], aspect, p->leaf ? 1.0f : 0.0f},
        {p->color[0], p->color[1], p->color[2], 1.0f},
    };
	crgpu_command_list_push_graphics_constants(cmd, pipeline, 0, sizeof(push), &push);
	crgpu_command_list_draw(cmd, 6, 0);
}

static bool multisample_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	Multisample *s         = (Multisample *) user;
	crgpu_command_list cmd = frame->cmd;
	const float aspect     = (float) frame->width / (float) frame->height;
	const bool resolved    = s->samples > 1;

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	// Above 1x the pass draws into the multisampled target, which is never
	// stored (DONT_CARE), and resolves it into the back buffer at its end.
	const crgpu_rendering_resolve_desc resolve = {
	    .base                = {CR_STRUCT_TYPE_GPU_RENDERING_RESOLVE_DESC, NULL},
	    .color_resolve_views = {frame->back_buffer},
	};
	const crgpu_rendering_begin_desc pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, resolved ? &resolve.base : NULL},
	    .color_attachments      = {{.image_view  = resolved ? s->color_view : frame->back_buffer,
	                                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                                .store_op    = resolved ? CRGPU_STORE_OP_DONT_CARE : CRGPU_STORE_OP_STORE,
	                                .clear_color = {0.62f, 0.78f, 0.86f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment       = {.image_view       = s->depth_view,
	                               .depth_load_op    = CRGPU_LOAD_OP_CLEAR,
	                               .depth_store_op   = CRGPU_STORE_OP_DONT_CARE,
	                               .stencil_load_op  = CRGPU_LOAD_OP_DONT_CARE,
	                               .stencil_store_op = CRGPU_STORE_OP_DONT_CARE,
	                               .clear_depth      = 1.0f},
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &pass);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->vertex_buffer_view);

	// The pipeline of the pass's own count: another count is undefined
	// (crgpu_graphics_pipeline_multisample_desc).
	const crgpu_graphics_pipeline pipeline = s->pipelines[count_index(s->samples)];
	crgpu_command_list_bind_graphics_pipeline(cmd, pipeline);
	for (uint32_t i = 0; i < LEAF_COUNT + BLADE_COUNT; ++i)
		draw_plant(cmd, pipeline, &s->plants[i], s->time, aspect);

	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static bool multisample_parse_argument(void *user, int argc, char **argv, int *i) {
	Multisample *s = (Multisample *) user;
	if (strcmp(argv[*i], "--samples") != 0)
		return false;
	if (*i + 1 >= argc) {
		fprintf(stderr, "--samples needs a count: 1, 2, 4 or 8\n");
		exit(SAMPLE_EXIT_FAILURE);
	}
	const char *text = argv[++*i];
	char *end        = NULL;
	const unsigned long value = strtoul(text, &end, 10);
	if (end == text || *end != '\0' || (value != 1 && value != 2 && value != 4 && value != 8)) {
		fprintf(stderr, "--samples %s: not 1, 2, 4 or 8\n", text);
		exit(SAMPLE_EXIT_FAILURE);
	}
	s->start = (uint32_t) value;
	return true;
}

static void multisample_destroy(sample_app *app, void *user) {
	(void) app;
	Multisample *s = (Multisample *) user;
	destroy_targets(s);
	for (uint32_t i = 0; i < COUNTS; ++i)
		crgpu_graphics_pipeline_destroy(s->pipelines[i]);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	static const sample_desc desc = {
	    .name               = "Carrottus GPU Multisample",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // No descriptor set: a small budget, the caller's to choose.
	    .max_descriptors = 16,
	    .max_samplers    = 4,
	    .usage           = "  --samples N  start at N samples a pixel: 1, 2, 4 or 8 (default 4; 1 is the feature off)\n"
	                       "  M            the next sample count the adapter reports\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = multisample_parse_argument,
	    .init           = multisample_init,
	    .resize         = multisample_resize,
	    .update         = multisample_update,
	    .key            = multisample_key,
	    .render         = multisample_render,
	    .destroy        = multisample_destroy,
	};
	Multisample state;
	memset(&state, 0, sizeof(state));
	state.start = 4;
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
