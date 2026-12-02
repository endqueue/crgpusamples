//
// Carrottus GPU port of D3D12Fullscreen from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain made again on a resize, frames in
// flight) - see ../../README.md.
//
// What it shows: a window that is resized, minimised and made full screen,
// and a scene drawn at a resolution of its own. A thin white bar crosses an
// image of the scene's resolution (800x600 to 3840x2160, chosen by Left and
// Right); a second pass scales that image into the back buffer, inside a
// viewport that keeps the scene's aspect, and the rest of the back buffer is
// the letterbox's black. Space and Alt+Enter toggle full screen.
//
// Where it differs:
// - Full screen is borderless (SDL's desktop mode). The original's
//   SetFullscreenState is DXGI's exclusive mode, which no other API has; it
//   takes the borderless path itself where the system offers tearing.
// - The post pass's sampler clamps to the edge where the original's static
//   sampler has a border: crgpu_sampler_desc has no border colour, and
//   Carrottus GPU no static sampler (gaps; the draft of card S7's shape).
//   Its coordinates stay within [0, 1], so the picture is the same.
// - The original's scene image is a render target recreated on every
//   resolution change after a WaitForGpu; so is this one, its view and the
//   post pass's descriptor set written again with nothing in flight.
// - The swap chain is made again by the framework when the window's size
//   in pixels changes (the original resizes its buffers in OnSizeChanged),
//   and nothing is presented while it is minimised, as the original's
//   m_windowVisible.
// - --script resolution|fullscreen: the sample presses its own keys
//   (sample_push_scripted_key, events in its own window's queue only), so
//   run_all.sh tests them unattended. "resolution" presses Left twice at
//   frames 10 and 11 (1280x720 to 800x600, pillarboxed); "fullscreen"
//   presses Space at frame 10, checks at frame 100 that the window is full
//   screen and the back buffers the display's size, presses Space again at
//   frame 150, and checks at frame 250 that it is back at 1280x720, so its
//   capture is the same picture as the default's after two swap chains made
//   again.
//

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

#include "post_frag.shader.h"
#include "post_vert.shader.h"
#include "scene_frag.shader.h"
#include "scene_vert.shader.h"

#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

// The original's thin quad, in the scene's pixels.
#define QUAD_WIDTH  20.0f
#define QUAD_HEIGHT 720.0f

typedef struct Resolution {
	uint32_t width;
	uint32_t height;
} Resolution;

// The original's m_resolutionOptions, starting at 1280x720 (index 2).
static const Resolution resolution_options[] = {
    {800u, 600u}, {1200u, 900u}, {1280u, 720u}, {1920u, 1080u}, {1920u, 1200u}, {2560u, 1440u}, {3440u, 1440u}, {3840u, 2160u},
};
#define RESOLUTION_COUNT   ((uint32_t) (sizeof(resolution_options) / sizeof(resolution_options[0])))
#define RESOLUTION_DEFAULT 2u

typedef struct SceneVertex {
	float position[3];
	float color[4];
} SceneVertex;

typedef struct PostVertex {
	float position[4];
	float uv[2];
} PostVertex;

// The scene's constants: column-major, as the shaders read them.
typedef struct SceneConstantBuffer {
	float transform[16];
	float offset[4];
} SceneConstantBuffer;

typedef enum Script { SCRIPT_NONE, SCRIPT_RESOLUTION, SCRIPT_FULLSCREEN } Script;

typedef struct Fullscreen {
	Script script;
	uint64_t updates; // update calls so far: the frame being made
	bool script_failed;

	uint32_t resolution_index;

	crgpu_buffer scene_vertex_buffer;
	crgpu_buffer_view scene_vertex_view;
	crgpu_buffer post_vertex_buffer;
	crgpu_buffer_view post_vertex_view;

	sample_per_frame_buffer scene_buffers;
	SceneConstantBuffer scene;
	crgpu_descriptor_set_layout scene_set_layout;
	crgpu_descriptor_set_layout post_set_layout;
	crgpu_descriptor_pool descriptor_pool;
	crgpu_descriptor_set scene_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_descriptor_set post_set;
	crgpu_sampler sampler;

	// The scene's image, at the scene's resolution: a colour attachment the
	// scene pass draws and the post pass samples. Between frames it is in
	// SHADER_READ_ONLY.
	crgpu_image scene_image;
	crgpu_image_view scene_view;

	crgpu_shader_module scene_vertex_module;
	crgpu_shader_module scene_fragment_module;
	crgpu_shader_module post_vertex_module;
	crgpu_shader_module post_fragment_module;
	crgpu_graphics_pipeline scene_pipeline;
	crgpu_graphics_pipeline post_pipeline;
} Fullscreen;

// A vertex buffer in UPLOAD memory, written once, and its view.
static bool create_vertex_buffer(sample_app *app, const void *data, uint64_t size, uint32_t stride, const char *name, crgpu_buffer *out_buffer,
                                 crgpu_buffer_view *out_view) {
	const crgpu_buffer_desc buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = size,
	    .debug_name  = name,
	};
	CR_RESULT result = crgpu_buffer_create(sample_device(app), &buffer_desc, out_buffer);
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
	const crgpu_buffer_view_desc view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = *out_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = stride,
	    .size                      = size,
	};
	result = crgpu_buffer_view_create(*out_buffer, &view_desc, out_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: crgpu_buffer_view_create: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

static void update_title(sample_app *app, const Fullscreen *s) {
	const Resolution r = resolution_options[s->resolution_index];
	char detail[128];
	snprintf(detail, sizeof(detail), "( %u x %u ) scaled to ( %u x %u )", r.width, r.height, sample_width(app), sample_height(app));
	sample_set_title_detail(app, detail);
}

// The original's LoadSceneResolutionDependentResources: the scene's image
// at the chosen resolution, its view, and the post pass's set pointing at
// it. With nothing in flight that uses the old ones.
static bool create_scene_image(sample_app *app, Fullscreen *s) {
	const crgpu_device device = sample_device(app);
	crgpu_image_view_destroy(s->scene_view);
	crgpu_image_destroy(s->scene_image);
	s->scene_view  = NULL;
	s->scene_image = NULL;

	const Resolution r                = resolution_options[s->resolution_index];
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_COLOR_ATTACHMENT | CRGPU_IMAGE_USAGE_SAMPLED,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = sample_back_buffer_format(app),
	    .width        = r.width,
	    .height       = r.height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .debug_name   = "scene image",
	};
	CR_RESULT result = crgpu_image_create(device, &image_desc, &s->scene_image);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_create (the scene's image, %ux%u): %s\n", r.width, r.height, cr_result_str(result));
		return false;
	}
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = s->scene_image,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = 1 /* COLOR */, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	result = crgpu_image_view_create(s->scene_image, &view_desc, &s->scene_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_view_create (the scene's image): %s\n", cr_result_str(result));
		return false;
	}
	// Into the layout it keeps between frames, so the first frame's barrier
	// waits on something defined.
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	crgpu_command_list_image_barrier(cmd, s->scene_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	if (!sample_one_time_submit(app, cmd))
		return false;

	const crgpu_descriptor_image_info image_info = {
	    .image_view   = s->scene_view,
	    .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY,
	};
	const crgpu_write_descriptor_set writes[2] = {
	    {
	        .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	        .dst_set          = s->post_set,
	        .dst_binding      = 0,
	        .descriptor_count = 1,
	        .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
	        .image_info       = &image_info,
	    },
	    {
	        .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	        .dst_set          = s->post_set,
	        .dst_binding      = 1,
	        .descriptor_count = 1,
	        .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLER,
	        .sampler          = s->sampler,
	    },
	};
	crgpu_device_update_descriptor_sets(device, writes, 2);
	update_title(app, s);
	printf("Scene resolution %ux%u\n", r.width, r.height);
	return true;
}

static bool create_descriptors(sample_app *app, Fullscreen *s) {
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);

	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, sizeof(SceneConstantBuffer), "scene constants", &s->scene_buffers))
		return false;

	const crgpu_descriptor_set_layout_desc scene_layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX}},
	    .binding_count = 1,
	};
	CR_RESULT result = crgpu_descriptor_set_layout_create(device, &scene_layout_desc, &s->scene_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create (scene): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_set_layout_desc post_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	        },
	    .binding_count = 2,
	};
	result = crgpu_descriptor_set_layout_create(device, &post_layout_desc, &s->post_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create (post): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base     = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets = frames + 1,
	    .pool_sizes =
	        {
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = frames},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1},
	        },
	    .pool_size_count = 3,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->descriptor_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create: %s\n", cr_result_str(result));
		return false;
	}
	// The scene's constants: a set a frame slot, each over its slot's buffer
	// (the original's CBV a frame, m_frameIndex + 1 in its heap).
	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->descriptor_pool,
		    .set_layouts = {s->scene_set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->scene_sets[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (scene): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info buffer_info = {.buffer = s->scene_buffers.buffers[i], .offset = 0, .range = sizeof(SceneConstantBuffer)};
		const crgpu_write_descriptor_set write         = {
		            .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
		            .dst_set          = s->scene_sets[i],
		            .dst_binding      = 0,
		            .descriptor_count = 1,
		            .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		            .buffer_info      = &buffer_info,
        };
		crgpu_device_update_descriptor_sets(device, &write, 1);
	}
	// The post pass's one set: the scene's image and the sampler, written
	// with each new image (create_scene_image).
	const crgpu_descriptor_set_desc post_set_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
	    .pool        = s->descriptor_pool,
	    .set_layouts = {s->post_set_layout},
	    .set_count   = 1,
	};
	result = crgpu_descriptor_set_create(device, &post_set_desc, &s->post_set);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_create (post): %s\n", cr_result_str(result));
		return false;
	}
	// The original's static sampler: linear, no mips. Clamped to the edge
	// for its border (no border colour here; the coordinates stay inside).
	const crgpu_sampler_desc sampler_desc = {
	    .base           = {CR_STRUCT_TYPE_GPU_SAMPLER_DESC, NULL},
	    .mag_filter     = CRGPU_FILTER_LINEAR,
	    .min_filter     = CRGPU_FILTER_LINEAR,
	    .mipmap_filter  = CRGPU_FILTER_LINEAR,
	    .address_mode_u = CRGPU_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .address_mode_v = CRGPU_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .address_mode_w = CRGPU_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .max_lod        = 0.0f,
	    .max_anisotropy = 1.0f,
	};
	result = crgpu_sampler_create(device, &sampler_desc, &s->sampler);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_sampler_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool create_pipelines(sample_app *app, Fullscreen *s) {
	const crgpu_device device = sample_device(app);
	s->scene_vertex_module    = sample_create_shader_module(app, &scene_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->scene_fragment_module  = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	s->post_vertex_module     = sample_create_shader_module(app, &post_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->post_fragment_module   = sample_create_shader_module(app, &post_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->scene_vertex_module || !s->scene_fragment_module || !s->post_vertex_module || !s->post_fragment_module)
		return false;

	const crgpu_graphics_pipeline_desc scene_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->scene_vertex_module,
	    .fragment_module = s->scene_fragment_module,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(SceneVertex, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(SceneVertex, color)},
	        },
	    .vertex_attribute_count      = 2,
	    .vertex_bindings             = {{.binding = 0, .stride = sizeof(SceneVertex), .per_instance = false}},
	    .vertex_binding_count        = 1,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
	    .cull_mode                   = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw              = true,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->scene_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	CR_RESULT result = crgpu_graphics_pipeline_create(device, &scene_desc, &s->scene_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (scene): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_graphics_pipeline_desc post_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->post_vertex_module,
	    .fragment_module = s->post_fragment_module,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(PostVertex, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32_FLOAT, .offset = offsetof(PostVertex, uv)},
	        },
	    .vertex_attribute_count      = 2,
	    .vertex_bindings             = {{.binding = 0, .stride = sizeof(PostVertex), .per_instance = false}},
	    .vertex_binding_count        = 1,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
	    .cull_mode                   = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw              = true,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->post_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &post_desc, &s->post_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create (post): %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool fullscreen_init(sample_app *app, void *user) {
	Fullscreen *s       = (Fullscreen *) user;
	s->resolution_index = RESOLUTION_DEFAULT;

	// "A thin quad that will animate across the screen", white, at z 1.
	const float x                         = QUAD_WIDTH / 2.0f;
	const float y                         = QUAD_HEIGHT / 2.0f;
	static const float white[4]           = {1.0f, 1.0f, 1.0f, 1.0f};
	SceneVertex scene_vertices[4]         = {
                {{-x, -y, 1.0f}, {0}},
                {{-x, y, 1.0f}, {0}},
                {{x, -y, 1.0f}, {0}},
                {{x, y, 1.0f}, {0}},
        };
	for (int i = 0; i < 4; ++i)
		memcpy(scene_vertices[i].color, white, sizeof(white));
	// The full-screen quad, with the original's coordinates: the bottom
	// left of the viewport samples (0, 0), the image's top left. Carrottus
	// GPU's clip space is +Y up as Direct3D's, so this is the original's
	// picture (which a bar spanning the scene's height can't show).
	static const PostVertex post_vertices[4] = {
	    {{-1.0f, -1.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
	    {{-1.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
	    {{1.0f, -1.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
	    {{1.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
	};
	if (!create_vertex_buffer(app, scene_vertices, sizeof(scene_vertices), sizeof(SceneVertex), "scene vertices", &s->scene_vertex_buffer,
	                          &s->scene_vertex_view) ||
	    !create_vertex_buffer(app, post_vertices, sizeof(post_vertices), sizeof(PostVertex), "post vertices", &s->post_vertex_buffer,
	                          &s->post_vertex_view))
		return false;
	return create_descriptors(app, s) && create_pipelines(app, s) && create_scene_image(app, s);
}

static bool fullscreen_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	printf("Back buffers %ux%u\n", width, height);
	update_title(app, (Fullscreen *) user);
	return true;
}

static bool fullscreen_parse_argument(void *user, int argc, char **argv, int *i) {
	Fullscreen *s = (Fullscreen *) user;
	if (strcmp(argv[*i], "--script") != 0)
		return false;
	if (*i + 1 >= argc) {
		fprintf(stderr, "--script needs resolution or fullscreen\n");
		return false;
	}
	const char *name = argv[*i + 1];
	if (strcmp(name, "resolution") == 0)
		s->script = SCRIPT_RESOLUTION;
	else if (strcmp(name, "fullscreen") == 0)
		s->script = SCRIPT_FULLSCREEN;
	else {
		fprintf(stderr, "--script %s: resolution or fullscreen\n", name);
		return false;
	}
	*i += 1;
	return true;
}

// The fullscreen script's checks: whether the window is full screen, and
// the back buffers' size against the display's (in) or the window's own
// 1280x720 (out).
static bool check_fullscreen_state(sample_app *app, bool expect_fullscreen) {
	SDL_Window *window    = sample_window(app);
	const bool fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
	uint32_t want_width   = WINDOW_WIDTH;
	uint32_t want_height  = WINDOW_HEIGHT;
	if (expect_fullscreen) {
		const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window));
		if (!mode) {
			fprintf(stderr, "--script fullscreen: SDL_GetDesktopDisplayMode: %s\n", SDL_GetError());
			return false;
		}
		want_width  = (uint32_t) ((float) mode->w * mode->pixel_density + 0.5f);
		want_height = (uint32_t) ((float) mode->h * mode->pixel_density + 0.5f);
	}
	const bool ok = fullscreen == expect_fullscreen && sample_width(app) == want_width && sample_height(app) == want_height;
	printf("--script fullscreen: %s, back buffers %ux%u, expected %s at %ux%u: %s\n", fullscreen ? "full screen" : "windowed", sample_width(app),
	       sample_height(app), expect_fullscreen ? "full screen" : "windowed", want_width, want_height, ok ? "as expected" : "WRONG");
	return ok;
}

static void fullscreen_update(sample_app *app, void *user, double time, double delta) {
	(void) time;
	(void) delta;
	Fullscreen *s        = (Fullscreen *) user;
	const uint64_t frame = s->updates++;

	// The script: keys pushed into the sample's own queue, reaching
	// fullscreen_key at the next frame's events.
	if (s->script == SCRIPT_RESOLUTION && (frame == 10 || frame == 11))
		s->script_failed |= !sample_push_scripted_key(app, SDLK_LEFT, SDL_KMOD_NONE);
	if (s->script == SCRIPT_FULLSCREEN) {
		if (frame == 10 || frame == 150)
			s->script_failed |= !sample_push_scripted_key(app, SDLK_SPACE, SDL_KMOD_NONE);
		if (frame == 100)
			s->script_failed |= !check_fullscreen_state(app, true);
		if (frame == 250)
			s->script_failed |= !check_fullscreen_state(app, false);
	}

	// The original's OnUpdate, a step a frame: the bar moves 0.0001 of clip
	// space to the right, wrapping from 1 to -1.
	const float translation_speed = 0.0001f;
	const float offset_bounds     = 1.0f;
	s->scene.offset[0] += translation_speed;
	if (s->scene.offset[0] > offset_bounds)
		s->scene.offset[0] = -offset_bounds;

	// An orthographic projection of the scene's resolution (XMMatrixOrthographicLH,
	// near 0, far 100), then the offset in clip space; column-major.
	const Resolution r = resolution_options[s->resolution_index];
	float *m           = s->scene.transform;
	memset(m, 0, sizeof(s->scene.transform));
	m[0]  = 2.0f / (float) r.width;
	m[5]  = 2.0f / (float) r.height;
	m[10] = 1.0f / 100.0f;
	m[12] = s->scene.offset[0];
	m[15] = 1.0f;
}

static void fullscreen_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	Fullscreen *s = (Fullscreen *) user;
	if (!event->down || event->repeat)
		return;
	switch (event->key) {
	case SDLK_SPACE:
		// As Alt+Enter: the framework makes the swap chain again at the new size.
		sample_toggle_fullscreen(app);
		break;
	case SDLK_LEFT:
	case SDLK_RIGHT:
		s->resolution_index = event->key == SDLK_RIGHT ? (s->resolution_index + 1) % RESOLUTION_COUNT
		                                               : (s->resolution_index + RESOLUTION_COUNT - 1) % RESOLUTION_COUNT;
		// "Wait for the GPU to finish with the resources we're about to free."
		if (!sample_wait_idle(app) || !create_scene_image(app, s))
			s->script_failed = true;
		break;
	default:
		break;
	}
}

// The original's UpdatePostViewAndScissor: the largest viewport of the
// scene's aspect inside the back buffer, centred.
static void post_view_and_scissor(const Fullscreen *s, uint32_t width, uint32_t height, CRGPU_VIEWPORT *out_viewport, CRGPU_SCISSOR_RECT *out_scissor) {
	const Resolution r            = resolution_options[s->resolution_index];
	const float view_width_ratio  = (float) r.width / (float) width;
	const float view_height_ratio = (float) r.height / (float) height;
	float x                       = 1.0f;
	float y                       = 1.0f;
	if (view_width_ratio < view_height_ratio)
		x = view_width_ratio / view_height_ratio;
	else
		y = view_height_ratio / view_width_ratio;
	out_viewport->x        = (float) width * (1.0f - x) / 2.0f;
	out_viewport->y        = (float) height * (1.0f - y) / 2.0f;
	out_viewport->width    = x * (float) width;
	out_viewport->height   = y * (float) height;
	out_viewport->minDepth = 0.0f;
	out_viewport->maxDepth = 1.0f;
	// The original's LONG rectangle, its edges truncated.
	const float left   = (float) (long) out_viewport->x;
	const float top    = (float) (long) out_viewport->y;
	const float right  = (float) (long) (out_viewport->x + out_viewport->width);
	const float bottom = (float) (long) (out_viewport->y + out_viewport->height);
	out_scissor->x      = left;
	out_scissor->y      = top;
	out_scissor->width  = right - left;
	out_scissor->height = bottom - top;
}

static bool fullscreen_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	Fullscreen *s          = (Fullscreen *) user;
	crgpu_command_list cmd = frame->cmd;
	if (s->script_failed)
		return false;
	const Resolution r = resolution_options[s->resolution_index];

	sample_per_frame_buffer_write(&s->scene_buffers, frame, 0, &s->scene, sizeof(s->scene));

	// The scene pass: the bar into the scene's image, at its resolution.
	crgpu_command_list_image_barrier(cmd, s->scene_image, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc scene_pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments      = {{.image_view  = s->scene_view,
	                                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                                .store_op    = CRGPU_STORE_OP_STORE,
	                                .clear_color = {0.0f, 0.2f, 0.4f, 1.0f}}},
	    .color_attachment_count = 1,
	    .width                  = r.width,
	    .height                 = r.height,
	};
	crgpu_command_list_begin_rendering(cmd, &scene_pass);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->scene_pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->scene_pipeline, 0, &s->scene_sets[frame->index], 1);
	const CRGPU_VIEWPORT scene_viewport   = {.x = 0, .y = 0, .width = (float) r.width, .height = (float) r.height, .minDepth = 0.0f, .maxDepth = 1.0f};
	const CRGPU_SCISSOR_RECT scene_scissor = {.x = 0, .y = 0, .width = (float) r.width, .height = (float) r.height};
	crgpu_command_list_set_viewports(cmd, 0, 1, &scene_viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scene_scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->scene_vertex_view);
	crgpu_command_list_draw(cmd, 4, 0);
	crgpu_command_list_end_rendering(cmd);

	// The post pass: the letterbox's black, then the scene's image scaled
	// into the viewport that keeps its aspect.
	crgpu_command_list_image_barrier(cmd, s->scene_image, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc post_pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments      = {{.image_view  = frame->back_buffer,
	                                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                                .store_op    = CRGPU_STORE_OP_STORE,
	                                .clear_color = {0.0f, 0.0f, 0.0f, 1.0f}}},
	    .color_attachment_count = 1,
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &post_pass);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->post_pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->post_pipeline, 0, &s->post_set, 1);
	CRGPU_VIEWPORT post_viewport;
	CRGPU_SCISSOR_RECT post_scissor;
	post_view_and_scissor(s, frame->width, frame->height, &post_viewport, &post_scissor);
	crgpu_command_list_set_viewports(cmd, 0, 1, &post_viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &post_scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->post_vertex_view);
	crgpu_command_list_draw(cmd, 4, 0);
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void fullscreen_destroy(sample_app *app, void *user) {
	(void) app;
	Fullscreen *s = (Fullscreen *) user;
	crgpu_graphics_pipeline_destroy(s->post_pipeline);
	crgpu_graphics_pipeline_destroy(s->scene_pipeline);
	crgpu_shader_module_destroy(s->post_fragment_module);
	crgpu_shader_module_destroy(s->post_vertex_module);
	crgpu_shader_module_destroy(s->scene_fragment_module);
	crgpu_shader_module_destroy(s->scene_vertex_module);
	crgpu_image_view_destroy(s->scene_view);
	crgpu_image_destroy(s->scene_image);
	crgpu_sampler_destroy(s->sampler);
	crgpu_descriptor_pool_destroy(s->descriptor_pool);
	crgpu_descriptor_set_layout_destroy(s->post_set_layout);
	crgpu_descriptor_set_layout_destroy(s->scene_set_layout);
	sample_per_frame_buffer_destroy(&s->scene_buffers);
	crgpu_buffer_view_destroy(s->post_vertex_view);
	crgpu_buffer_destroy(s->post_vertex_buffer);
	crgpu_buffer_view_destroy(s->scene_vertex_view);
	crgpu_buffer_destroy(s->scene_vertex_buffer);
}

int main(int argc, char **argv) {
	static const sample_desc desc = {
	    .name               = "Carrottus GPU Fullscreen - Space or Alt+Enter toggles full screen, Left and Right change the scene's resolution",
	    .width              = WINDOW_WIDTH,
	    .height             = WINDOW_HEIGHT,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    .max_descriptors    = 1024,
	    .max_samplers       = 64,
	    .usage              = "  --script resolution|fullscreen  press the sample's own keys (Left twice, or Space in and out), for run_all.sh\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = fullscreen_parse_argument,
	    .init           = fullscreen_init,
	    .resize         = fullscreen_resize,
	    .update         = fullscreen_update,
	    .render         = fullscreen_render,
	    .key            = fullscreen_key,
	    .destroy        = fullscreen_destroy,
	};
	Fullscreen state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
