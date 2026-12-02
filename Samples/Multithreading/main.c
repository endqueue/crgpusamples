//
// Carrottus GPU port of D3D12Multithreading from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight) - see
// ../../README.md.
//
// What it shows: command lists recorded on threads. The scene (Microsoft's
// SquidRoom: 1,025 draws, 74 textures) is drawn twice a frame, into a
// shadow map from the first of three moving spot lights, then into the back
// buffer lit by all three. Three worker threads of the sample's own each
// record a third of the draws of both passes, into a shadow list and a
// scene list of their own, each from an allocator of its own, while the main
// thread records the lists around them; then the frame's lists go to the
// direct queue in one submission, in order: the clears, the three shadow
// lists, the shadow map's barrier, the three scene lists, and the
// framework's own list last (sample_frame::lists_before).
//
// Carrottus GPU's rule (crgpu.h, "Threads"): every object is used by one
// caller at a time. Each worker uses only its own allocators and lists;
// what they share (the pipelines, the descriptor sets, the buffers) is only
// read by their recording.
//
// Deviations (see ./README.md):
// - One submission a frame: the original submits the shadow lists first,
//   so the GPU starts on them while the scene lists are still recorded.
// - The shadow pass has an empty fragment shader, where the original's
//   shadow pipeline has none: Carrottus GPU has no pipeline without a
//   fragment stage yet (CR_RESULT_GPU_VERTEX_AND_FRAGMENT_SHADER_REQUIRED).
// - Each pass is its own render pass in its own list, begun with its
//   attachments loaded (the original sets render targets in each list and
//   clears in the first). The clears are an empty pass at the start.
// - The window is the original's 1280x720 and not resizable (the shadow
//   map's size is the window's, and the shader's filter has it as a
//   constant, as the original's).
// - A draw's normal map is the texture after its diffuse one, as the
//   original's descriptor table reads it (its NormalTextureIndex is unused
//   there too).
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_camera.h"
#include "sample_file.h"
#include "sample_framework.h"
#include "squidroom.h"

#include "scene_frag.shader.h"
#include "scene_vert.shader.h"
#include "shadow_frag.shader.h"
#include "shadow_vert.shader.h"

// The original's: three worker threads, three lights (NUM_LIGHTS in
// shaders/scene_types.slang), a window and shadow map of 1280x720
// (SHADOW_MAP_SIZE in shaders/scene_frag.slang).
#define NUM_CONTEXTS 3
#define NUM_LIGHTS 3
#define WINDOW_WIDTH 1280
#define WINDOW_HEIGHT 720
#define SAMPLE_PI 3.14159265358979323846f

typedef struct LightState {
	float position[4];
	float direction[4];
	float color[4];
	float falloff[4];
	float view[16];
	float projection[16];
} LightState;

// Matches shaders/scene_types.slang's SceneConstants.
typedef struct SceneConstants {
	float model[16];
	float view[16];
	float projection[16];
	float ambient_color[4];
	uint32_t flags[4];
	LightState lights[NUM_LIGHTS];
} SceneConstants;

// The original's Camera: an eye turned round a point it looks at.
typedef struct OrbitCamera {
	float eye[3];
	float at[3];
	float up[3];
} OrbitCamera;

struct Multithreading;

typedef struct Worker {
	struct Multithreading *s;
	uint32_t index;
	SDL_Thread *thread;
	SDL_Semaphore *begin;
	// A frame slot's lists, from allocators of their own.
	crgpu_command_allocator shadow_allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list shadow_lists[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_allocator scene_allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list scene_lists[SAMPLE_MAX_FRAMES_IN_FLIGHT];
} Worker;

typedef struct Multithreading {
	bool single_threaded; // --single-threaded
	bool script_still;    // --script still
	bool animate;
	bool keys[4]; // left, right, up, down
	OrbitCamera camera;
	OrbitCamera light_cameras[NUM_LIGHTS];
	LightState lights[NUM_LIGHTS];
	uint64_t frames;
	uint64_t cpu_ns;
	uint32_t title_count;

	crgpu_buffer vertex_buffer;
	crgpu_buffer index_buffer;
	crgpu_buffer_view vertex_view;
	crgpu_buffer_view index_view;
	crgpu_image textures[SQUIDROOM_TEXTURE_COUNT];
	crgpu_image_view texture_views[SQUIDROOM_TEXTURE_COUNT];
	crgpu_sampler wrap_sampler;
	crgpu_sampler clamp_sampler;
	crgpu_image depth_image;
	crgpu_image_view depth_view;
	crgpu_image shadow_maps[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_image_view shadow_views[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	sample_per_frame_buffer scene_constants;
	sample_per_frame_buffer shadow_constants;

	crgpu_descriptor_set_layout scene_set_layout;
	crgpu_descriptor_set_layout texture_set_layout;
	crgpu_descriptor_set_layout shadow_set_layout;
	crgpu_descriptor_pool pool;
	crgpu_descriptor_set scene_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_descriptor_set shadow_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	// By a draw's diffuse texture: its diffuse and normal textures.
	crgpu_descriptor_set texture_sets[SQUIDROOM_TEXTURE_COUNT];

	crgpu_shader_module scene_vert;
	crgpu_shader_module scene_frag;
	crgpu_shader_module shadow_vert;
	crgpu_shader_module shadow_frag;
	crgpu_graphics_pipeline scene_pipeline;
	crgpu_graphics_pipeline shadow_pipeline;

	// The main thread's lists around the workers', a frame slot each.
	crgpu_command_allocator pre_allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list pre_lists[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_allocator mid_allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list mid_lists[SAMPLE_MAX_FRAMES_IN_FLIGHT];

	Worker workers[NUM_CONTEXTS];
	SDL_Semaphore *done;
	SDL_AtomicInt stop;
	SDL_AtomicInt failed;
	// What the workers record for, set by the main thread before it lets
	// them begin.
	uint32_t slot;
	crgpu_image_view back_buffer;
} Multithreading;

// ---------------------------------------------------------------------------
// Vectors and the original's cameras
// ---------------------------------------------------------------------------

static void normalize3(float v[3]) {
	const float length = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	v[0] /= length;
	v[1] /= length;
	v[2] /= length;
}

// Rotates `v` round the unit axis `k` by `angle` (Rodrigues), as
// DirectXMath's XMMatrixRotationAxis turns a row vector.
static void rotate_about(float v[3], const float k[3], float angle) {
	const float c     = cosf(angle);
	const float s     = sinf(angle);
	const float dot   = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
	const float cx    = k[1] * v[2] - k[2] * v[1];
	const float cy    = k[2] * v[0] - k[0] * v[2];
	const float cz    = k[0] * v[1] - k[1] * v[0];
	const float out[3] = {
	    v[0] * c + cx * s + k[0] * dot * (1.0f - c),
	    v[1] * c + cy * s + k[1] * dot * (1.0f - c),
	    v[2] * c + cz * s + k[2] * dot * (1.0f - c),
	};
	memcpy(v, out, sizeof(out));
}

static void camera_set(OrbitCamera *camera, const float eye[3], const float at[3], const float up[3]) {
	memcpy(camera->eye, eye, sizeof(camera->eye));
	memcpy(camera->at, at, sizeof(camera->at));
	memcpy(camera->up, up, sizeof(camera->up));
}

// The original's Camera::Get3DViewProjMatrices: a right-handed look-at and
// perspective, depth from 0.01 to 125, the field of view widened for a
// window taller than wide.
static void camera_matrices(const OrbitCamera *camera, float fov_degrees, float width, float height, float view[16], float projection[16]) {
	const float aspect = width / height;
	float fov_y        = fov_degrees * SAMPLE_PI / 180.0f;
	if (aspect < 1.0f)
		fov_y /= aspect;
	const float direction[3] = {camera->at[0] - camera->eye[0], camera->at[1] - camera->eye[1], camera->at[2] - camera->eye[2]};
	sample_mat4_look_to_rh(camera->eye, direction, camera->up, view);
	sample_mat4_perspective_rh(fov_y, aspect, 0.01f, 125.0f, projection);
}

static void camera_rotate_yaw(OrbitCamera *camera, float angle) {
	float axis[3] = {camera->up[0], camera->up[1], camera->up[2]};
	normalize3(axis);
	rotate_about(camera->eye, axis, angle);
}

static void camera_rotate_pitch(OrbitCamera *camera, float angle) {
	// The original turns round the eye crossed with up (not with the line
	// of sight), as Camera::RotatePitch does.
	float right[3] = {
	    camera->eye[1] * camera->up[2] - camera->eye[2] * camera->up[1],
	    camera->eye[2] * camera->up[0] - camera->eye[0] * camera->up[2],
	    camera->eye[0] * camera->up[1] - camera->eye[1] * camera->up[0],
	};
	normalize3(right);
	rotate_about(camera->eye, right, angle);
}

// ---------------------------------------------------------------------------
// Arguments and loading
// ---------------------------------------------------------------------------

static bool mt_parse_argument(void *user, int argc, char **argv, int *i) {
	Multithreading *s = (Multithreading *) user;
	if (strcmp(argv[*i], "--single-threaded") == 0) {
		s->single_threaded = true;
		return true;
	}
	if (strcmp(argv[*i], "--script") == 0) {
		if (*i + 1 >= argc || strcmp(argv[*i + 1], "still") != 0) {
			fprintf(stderr, "--script takes: still\n");
			return false;
		}
		s->script_still = true;
		*i += 1;
		return true;
	}
	return false;
}

// A buffer in UPLOAD memory holding `size` bytes of `data`, as the
// DynamicIndexing sample keeps its city's.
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
	memcpy(mapped, data, (size_t) size);
	result = crgpu_buffer_flush(*out_buffer, 0, 0);
	crgpu_buffer_unmap(*out_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: crgpu_buffer_flush: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

// Records the upload of texture `index` from the file into a new image and
// makes its view. Its staging buffer lives until the one-time list is
// waited for.
static bool record_texture(crgpu_device device, crgpu_command_list cmd, Multithreading *s, uint32_t index, const uint8_t *file,
                           crgpu_buffer *out_staging) {
	const squidroom_texture *t  = &squidroom_textures[index];
	const bool bc1              = t->format == 0;
	const uint32_t rows         = bc1 ? t->height / 4u : t->height;
	const uint64_t row_bytes    = bc1 ? (uint64_t) (t->width / 4u) * 8u : (uint64_t) t->width * 4u;
	const crgpu_image_desc desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_SAMPLED | CRGPU_IMAGE_USAGE_TRANSFER_DST,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = bc1 ? CRGPU_FORMAT_BC1_UNORM : CRGPU_FORMAT_R8G8B8A8_UNORM,
	    .width        = t->width,
	    .height       = t->height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .debug_name   = "SquidRoom texture",
	};
	CR_RESULT result = crgpu_image_create(device, &desc, &s->textures[index]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_create (texture %u): %s\n", index, cr_result_str(result));
		return false;
	}
	uint64_t row_pitch  = 0;
	uint64_t total_size = 0;
	crgpu_image_get_buffer_copy_size(s->textures[index], 0, &row_pitch, &total_size);
	if (row_pitch < row_bytes || total_size < row_pitch * rows) {
		fprintf(stderr, "crgpu_image_get_buffer_copy_size (texture %u): %llu bytes a row, %llu in all, for %u rows of %llu\n", index,
		        (unsigned long long) row_pitch, (unsigned long long) total_size, rows, (unsigned long long) row_bytes);
		return false;
	}
	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = total_size,
	    .debug_name  = "SquidRoom texture staging",
	};
	uint8_t *mapped = NULL;
	result          = crgpu_buffer_create(device, &staging_desc, out_staging);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(*out_staging, 0, 0, (void **) &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the staging buffer (texture %u): %s\n", index, cr_result_str(result));
		return false;
	}
	for (uint32_t y = 0; y < rows; y++)
		memcpy(mapped + y * row_pitch, file + t->offset + (uint64_t) y * t->pitch, (size_t) row_bytes);
	result = crgpu_buffer_flush(*out_staging, 0, 0);
	crgpu_buffer_unmap(*out_staging);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush (texture %u): %s\n", index, cr_result_str(result));
		return false;
	}
	crgpu_command_list_image_barrier(cmd, s->textures[index], CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_TRANSFER_DST);
	// The row length in texels: the pitch's blocks (or texels), each as wide
	// as a block is.
	const uint32_t texels_per_unit                = bc1 ? 4u : 1u;
	const uint32_t bytes_per_unit                 = bc1 ? 8u : 4u;
	const crgpu_image_buffer_copy_desc copy_desc = {
	    .buffer_row_length = (uint32_t) (row_pitch / bytes_per_unit) * texels_per_unit,
	    .array_layer_count = 1,
	    .width             = t->width,
	    .height            = t->height,
	    .depth             = 1,
	};
	result = crgpu_command_list_copy_buffer_to_image(cmd, *out_staging, s->textures[index], &copy_desc);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_list_copy_buffer_to_image (texture %u): %s\n", index, cr_result_str(result));
		return false;
	}
	crgpu_command_list_image_barrier(cmd, s->textures[index], CRGPU_IMAGE_LAYOUT_TRANSFER_DST, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = s->textures[index],
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = CRGPU_IMAGE_ASPECT_COLOR, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	result = crgpu_image_view_create(s->textures[index], &view_desc, &s->texture_views[index]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_view_create (texture %u): %s\n", index, cr_result_str(result));
		return false;
	}
	return true;
}

// SquidRoom.bin: every range in the tables checked against the file, and
// every draw against the vertex and index data, before anything is read.
static bool check_scene(uint64_t file_size) {
	const char *name = SQUIDROOM_FILE_NAME;
	if (!sample_file_range(name, file_size, SQUIDROOM_VERTEX_DATA_OFFSET, SQUIDROOM_VERTEX_DATA_SIZE, "the vertices") ||
	    !sample_file_range(name, file_size, SQUIDROOM_INDEX_DATA_OFFSET, SQUIDROOM_INDEX_DATA_SIZE, "the indices"))
		return false;
	for (uint32_t i = 0; i < SQUIDROOM_TEXTURE_COUNT; i++) {
		const squidroom_texture *t = &squidroom_textures[i];
		const bool bc1             = t->format == 0;
		const uint64_t rows        = bc1 ? t->height / 4u : t->height;
		const uint64_t row_bytes   = bc1 ? (uint64_t) (t->width / 4u) * 8u : (uint64_t) t->width * 4u;
		if (!sample_file_range(name, file_size, t->offset, t->size, "a texture"))
			return false;
		if (t->format > 1 || (bc1 && (t->width % 4u || t->height % 4u)) || t->pitch < row_bytes || (uint64_t) t->pitch * (rows - 1) + row_bytes > t->size) {
			fprintf(stderr, "%s: texture %u's table entry is not a whole texture (%ux%u, pitch %u, %u bytes)\n", name, i, t->width, t->height, t->pitch,
			        t->size);
			return false;
		}
	}
	const uint64_t vertex_count = SQUIDROOM_VERTEX_DATA_SIZE / SQUIDROOM_VERTEX_STRIDE;
	const uint64_t index_count  = SQUIDROOM_INDEX_DATA_SIZE / 4u;
	for (uint32_t i = 0; i < SQUIDROOM_DRAW_COUNT; i++) {
		const squidroom_draw *d = &squidroom_draws[i];
		if (d->diffuse_texture < 0 || (uint32_t) d->diffuse_texture + 1u >= SQUIDROOM_TEXTURE_COUNT ||
		    (uint64_t) d->index_start + d->index_count > index_count || d->vertex_base >= vertex_count) {
			fprintf(stderr, "%s: draw %u is outside the scene (textures %d and %d, indices %u + %u, vertex base %u)\n", name, i, d->diffuse_texture,
			        d->diffuse_texture + 1, d->index_start, d->index_count, d->vertex_base);
			return false;
		}
	}
	return true;
}

static bool load_scene(sample_app *app, Multithreading *s) {
	const crgpu_device device = sample_device(app);
	void *file                = NULL;
	uint64_t file_size        = 0;
	if (!sample_file_read(SQUIDROOM_FILE_NAME, &file, &file_size))
		return false;
	const uint8_t *data = (const uint8_t *) file;
	bool ok             = check_scene(file_size) &&
	          create_filled_buffer(device, CRGPU_BUFFER_USAGE_VERTEX, data + SQUIDROOM_VERTEX_DATA_OFFSET, SQUIDROOM_VERTEX_DATA_SIZE, "SquidRoom vertices",
	                               &s->vertex_buffer) &&
	          create_filled_buffer(device, CRGPU_BUFFER_USAGE_INDEX, data + SQUIDROOM_INDEX_DATA_OFFSET, SQUIDROOM_INDEX_DATA_SIZE, "SquidRoom indices",
	                               &s->index_buffer);
	crgpu_buffer staging[SQUIDROOM_TEXTURE_COUNT] = {0};
	crgpu_command_list cmd                        = NULL;
	if (ok)
		ok = sample_one_time_begin(app, &cmd);
	if (ok) {
		for (uint32_t i = 0; ok && i < SQUIDROOM_TEXTURE_COUNT; i++)
			ok = record_texture(device, cmd, s, i, data, &staging[i]);
		ok = sample_one_time_submit(app, cmd) && ok;
	}
	for (uint32_t i = 0; i < SQUIDROOM_TEXTURE_COUNT; i++)
		crgpu_buffer_destroy(staging[i]);
	sample_file_free(file);
	if (!ok)
		return false;
	const crgpu_buffer_view_desc vertex_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = SQUIDROOM_VERTEX_STRIDE,
	    .size                      = SQUIDROOM_VERTEX_DATA_SIZE,
	};
	const crgpu_buffer_view_desc index_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->index_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = 4,
	    .size                      = SQUIDROOM_INDEX_DATA_SIZE,
	};
	CR_RESULT result = crgpu_buffer_view_create(s->vertex_buffer, &vertex_desc, &s->vertex_view);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_view_create(s->index_buffer, &index_desc, &s->index_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// A D32_FLOAT image of the window's size, and its view.
static bool create_depth(crgpu_device device, CRGPU_IMAGE_USAGE usage, const char *name, crgpu_image *out_image, crgpu_image_view *out_view) {
	const crgpu_image_desc desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = usage,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = CRGPU_FORMAT_D32_FLOAT,
	    .width        = WINDOW_WIDTH,
	    .height       = WINDOW_HEIGHT,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .clear_value  = {.format = CRGPU_FORMAT_D32_FLOAT, .depth_stencil = {.depth = 1.0f, .stencil = 0}},
	    .debug_name   = name,
	};
	CR_RESULT result = crgpu_image_create(device, &desc, out_image);
	if ((result == CR_SUCCESS)) {
		const crgpu_image_view_desc view_desc = {
		    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
		    .parent_image      = *out_image,
		    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
		    .subresource_range = {.aspect_mask = CRGPU_IMAGE_ASPECT_DEPTH, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
		};
		result = crgpu_image_view_create(*out_image, &view_desc, out_view);
	}
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

static bool create_sets(sample_app *app, Multithreading *s) {
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);

	const crgpu_sampler_desc wrap_desc = {
	    .base           = {CR_STRUCT_TYPE_GPU_SAMPLER_DESC, NULL},
	    .mag_filter     = CRGPU_FILTER_LINEAR,
	    .min_filter     = CRGPU_FILTER_LINEAR,
	    .mipmap_filter  = CRGPU_FILTER_LINEAR,
	    .address_mode_u = CRGPU_ADDRESS_MODE_REPEAT,
	    .address_mode_v = CRGPU_ADDRESS_MODE_REPEAT,
	    .address_mode_w = CRGPU_ADDRESS_MODE_REPEAT,
	    .max_lod        = 1000.0f,
	    .max_anisotropy = 1.0f,
	};
	const crgpu_sampler_desc clamp_desc = {
	    .base           = {CR_STRUCT_TYPE_GPU_SAMPLER_DESC, NULL},
	    .mag_filter     = CRGPU_FILTER_NEAREST,
	    .min_filter     = CRGPU_FILTER_NEAREST,
	    .mipmap_filter  = CRGPU_FILTER_NEAREST,
	    .address_mode_u = CRGPU_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .address_mode_v = CRGPU_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .address_mode_w = CRGPU_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .max_lod        = 1000.0f,
	    .max_anisotropy = 1.0f,
	};
	CR_RESULT result = crgpu_sampler_create(device, &wrap_desc, &s->wrap_sampler);
	if ((result == CR_SUCCESS))
		result = crgpu_sampler_create(device, &clamp_desc, &s->clamp_sampler);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_sampler_create: %s\n", cr_result_str(result));
		return false;
	}

	const crgpu_descriptor_set_layout_desc scene_layout = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding     = 0,
	             .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
	             .count       = 1,
	             .stage_flags = CRGPU_SHADER_STAGE_VERTEX | CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 2, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 3, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	        },
	    .binding_count = 4,
	};
	const crgpu_descriptor_set_layout_desc texture_layout = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	        },
	    .binding_count = 2,
	};
	const crgpu_descriptor_set_layout_desc shadow_layout = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX}},
	    .binding_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &scene_layout, &s->scene_set_layout);
	if ((result == CR_SUCCESS))
		result = crgpu_descriptor_set_layout_create(device, &texture_layout, &s->texture_set_layout);
	if ((result == CR_SUCCESS))
		result = crgpu_descriptor_set_layout_create(device, &shadow_layout, &s->shadow_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base     = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets = 2 * frames + SQUIDROOM_TEXTURE_COUNT,
	    .pool_sizes =
	        {
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 2 * frames},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = frames + 2 * SQUIDROOM_TEXTURE_COUNT},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 2 * frames},
	        },
	    .pool_size_count = 3,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create: %s\n", cr_result_str(result));
		return false;
	}

	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_descriptor_set_desc scene_set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->pool,
		    .set_layouts = {s->scene_set_layout},
		    .set_count   = 1,
		};
		const crgpu_descriptor_set_desc shadow_set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->pool,
		    .set_layouts = {s->shadow_set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &scene_set_desc, &s->scene_sets[i]);
		if ((result == CR_SUCCESS))
			result = crgpu_descriptor_set_create(device, &shadow_set_desc, &s->shadow_sets[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (a frame slot's): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info scene_info  = {.buffer = s->scene_constants.buffers[i], .offset = 0, .range = sizeof(SceneConstants)};
		const crgpu_descriptor_buffer_info shadow_info = {.buffer = s->shadow_constants.buffers[i], .offset = 0, .range = sizeof(SceneConstants)};
		const crgpu_descriptor_image_info shadow_map   = {.image_view = s->shadow_views[i], .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY};
		const crgpu_write_descriptor_set writes[5]     = {
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->scene_sets[i],
             .dst_binding      = 0,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             .buffer_info      = &scene_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->scene_sets[i],
             .dst_binding      = 1,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
             .image_info       = &shadow_map},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->scene_sets[i],
             .dst_binding      = 2,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLER,
             .sampler          = s->wrap_sampler},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->scene_sets[i],
             .dst_binding      = 3,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLER,
             .sampler          = s->clamp_sampler},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->shadow_sets[i],
             .dst_binding      = 0,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             .buffer_info      = &shadow_info},
        };
		crgpu_device_update_descriptor_sets(device, writes, 5);
	}

	// A set for each diffuse texture a draw names, with the texture after it
	// as the normal map.
	for (uint32_t i = 0; i < SQUIDROOM_DRAW_COUNT; ++i) {
		const uint32_t diffuse = (uint32_t) squidroom_draws[i].diffuse_texture;
		if (s->texture_sets[diffuse])
			continue;
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->pool,
		    .set_layouts = {s->texture_set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->texture_sets[diffuse]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (textures): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_image_info diffuse_info = {.image_view = s->texture_views[diffuse], .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY};
		const crgpu_descriptor_image_info normal_info  = {.image_view = s->texture_views[diffuse + 1], .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY};
		const crgpu_write_descriptor_set writes[2]     = {
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->texture_sets[diffuse],
             .dst_binding      = 0,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
             .image_info       = &diffuse_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->texture_sets[diffuse],
             .dst_binding      = 1,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
             .image_info       = &normal_info},
        };
		crgpu_device_update_descriptor_sets(device, writes, 2);
	}
	return true;
}

static bool create_pipelines(sample_app *app, Multithreading *s) {
	const crgpu_device device = sample_device(app);
	s->scene_vert             = sample_create_shader_module(app, &scene_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->scene_frag             = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	s->shadow_vert            = sample_create_shader_module(app, &shadow_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->shadow_frag            = sample_create_shader_module(app, &shadow_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->scene_vert || !s->scene_frag || !s->shadow_vert || !s->shadow_frag)
		return false;
	// The original's: back faces culled with clockwise fronts (D3D12's
	// default rasterizer state), depth tested less-or-equal and written.
	const crgpu_graphics_pipeline_desc scene_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->scene_vert,
	    .fragment_module = s->scene_frag,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = 0},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = 12},
	            {.location = 2, .binding = 0, .format = CRGPU_FORMAT_R32G32_FLOAT, .offset = 24},
	            {.location = 3, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = 32},
	        },
	    .vertex_attribute_count      = 4,
	    .vertex_bindings             = {{.binding = 0, .stride = SQUIDROOM_VERTEX_STRIDE, .per_instance = false}},
	    .vertex_binding_count        = 1,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                   = CRGPU_CULL_MODE_BACK,
	    .front_face_ccw              = false,
	    .depth_test_enable           = true,
	    .depth_write_enable          = true,
	    .depth_compare_op            = CRGPU_COMPARE_OP_LESS_OR_EQUAL,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_D32_FLOAT,
	    .descriptor_set_layouts      = {s->scene_set_layout, s->texture_set_layout},
	    .descriptor_set_layout_count = 2,
	};
	// The shadow map's: the same, depth alone, from the vertices'
	// positions only.
	const crgpu_graphics_pipeline_desc shadow_desc = {
	    .base                        = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module               = s->shadow_vert,
	    .fragment_module             = s->shadow_frag,
	    .vertex_attributes           = {{.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = 0}},
	    .vertex_attribute_count      = 1,
	    .vertex_bindings             = {{.binding = 0, .stride = SQUIDROOM_VERTEX_STRIDE, .per_instance = false}},
	    .vertex_binding_count        = 1,
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                   = CRGPU_CULL_MODE_BACK,
	    .front_face_ccw              = false,
	    .depth_test_enable           = true,
	    .depth_write_enable          = true,
	    .depth_compare_op            = CRGPU_COMPARE_OP_LESS_OR_EQUAL,
	    .color_attachment_count      = 0,
	    .depth_format                = CRGPU_FORMAT_D32_FLOAT,
	    .descriptor_set_layouts      = {s->shadow_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	CR_RESULT result = crgpu_graphics_pipeline_create(device, &scene_desc, &s->scene_pipeline);
	if ((result == CR_SUCCESS))
		result = crgpu_graphics_pipeline_create(device, &shadow_desc, &s->shadow_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool create_list(crgpu_device device, const char *name, crgpu_command_allocator *out_allocator, crgpu_command_list *out_list) {
	const crgpu_command_allocator_desc desc = {
	    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
	    .type = CRGPU_COMMAND_LIST_TYPE_DIRECT,
	};
	CR_RESULT result = crgpu_command_allocator_create(device, &desc, out_allocator);
	if ((result == CR_SUCCESS))
		result = crgpu_command_list_create(*out_allocator, out_list);
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// The workers
// ---------------------------------------------------------------------------

// What both passes set first, as the original's SetCommonPipelineState.
static void set_common_state(Multithreading *s, crgpu_command_list cmd) {
	const CRGPU_VIEWPORT viewport    = {.x = 0, .y = 0, .width = WINDOW_WIDTH, .height = WINDOW_HEIGHT, .minDepth = 0.0f, .maxDepth = 1.0f};
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = WINDOW_WIDTH, .height = WINDOW_HEIGHT};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_buffer_view vertex_views[1] = {s->vertex_view};
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, vertex_views);
	crgpu_command_list_set_index_buffer(cmd, s->index_view);
}

// Worker `index`'s share of a frame: every NUM_CONTEXTS-th draw, from its
// index on, into the shadow map and then into the back buffer, each pass
// into a list of its own. False on a failure, printed.
static bool record_share(Multithreading *s, Worker *w, uint32_t slot, crgpu_image_view back_buffer) {
	crgpu_command_list shadow = w->shadow_lists[slot];
	crgpu_command_list scene  = w->scene_lists[slot];
	CR_RESULT result          = crgpu_command_allocator_reset(w->shadow_allocators[slot]);
	if ((result == CR_SUCCESS))
		result = crgpu_command_allocator_reset(w->scene_allocators[slot]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "worker %u: crgpu_command_allocator_reset: %s\n", w->index, cr_result_str(result));
		return false;
	}

	// The shadow pass: depth alone, from the first light.
	crgpu_command_list_begin(shadow);
	const crgpu_rendering_begin_desc shadow_pass = {
	    .base             = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .depth_attachment = {.image_view = s->shadow_views[slot], .depth_load_op = CRGPU_LOAD_OP_LOAD, .depth_store_op = CRGPU_STORE_OP_STORE},
	    .width            = WINDOW_WIDTH,
	    .height           = WINDOW_HEIGHT,
	};
	crgpu_command_list_begin_rendering(shadow, &shadow_pass);
	crgpu_command_list_bind_graphics_pipeline(shadow, s->shadow_pipeline);
	set_common_state(s, shadow);
	crgpu_command_list_bind_graphics_descriptor_sets(shadow, s->shadow_pipeline, 0, &s->shadow_sets[slot], 1);
	for (uint32_t j = w->index; j < SQUIDROOM_DRAW_COUNT; j += NUM_CONTEXTS) {
		const squidroom_draw *d = &squidroom_draws[j];
		crgpu_command_list_draw_indexed(shadow, d->index_count, d->index_start, (int32_t) d->vertex_base);
	}
	crgpu_command_list_end_rendering(shadow);
	crgpu_command_list_end(shadow);

	// The scene pass: into the back buffer, lit, the shadow map sampled.
	crgpu_command_list_begin(scene);
	const crgpu_rendering_begin_desc scene_pass = {
	    .base                   = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments      = {{.image_view = back_buffer, .load_op = CRGPU_LOAD_OP_LOAD, .store_op = CRGPU_STORE_OP_STORE}},
	    .color_attachment_count = 1,
	    .depth_attachment       = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_LOAD, .depth_store_op = CRGPU_STORE_OP_STORE},
	    .width                  = WINDOW_WIDTH,
	    .height                 = WINDOW_HEIGHT,
	};
	crgpu_command_list_begin_rendering(scene, &scene_pass);
	crgpu_command_list_bind_graphics_pipeline(scene, s->scene_pipeline);
	set_common_state(s, scene);
	crgpu_command_list_bind_graphics_descriptor_sets(scene, s->scene_pipeline, 0, &s->scene_sets[slot], 1);
	for (uint32_t j = w->index; j < SQUIDROOM_DRAW_COUNT; j += NUM_CONTEXTS) {
		const squidroom_draw *d = &squidroom_draws[j];
		crgpu_command_list_bind_graphics_descriptor_sets(scene, s->scene_pipeline, 1, &s->texture_sets[d->diffuse_texture], 1);
		crgpu_command_list_draw_indexed(scene, d->index_count, d->index_start, (int32_t) d->vertex_base);
	}
	crgpu_command_list_end_rendering(scene);
	crgpu_command_list_end(scene);
	return true;
}

// A worker: waits to be told to record a frame, records its share, says
// so, until told to stop.
static int SDLCALL worker_thread(void *user) {
	Worker *w         = (Worker *) user;
	Multithreading *s = w->s;
	for (;;) {
		SDL_WaitSemaphore(w->begin);
		if (SDL_GetAtomicInt(&s->stop))
			break;
		if (!record_share(s, w, s->slot, s->back_buffer))
			SDL_SetAtomicInt(&s->failed, 1);
		SDL_SignalSemaphore(s->done);
	}
	return 0;
}

// ---------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------

static bool mt_init(sample_app *app, void *user) {
	Multithreading *s         = (Multithreading *) user;
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);
	s->animate                = true;

	// The original's camera, and its lights, all three starting where the
	// camera is, looking down +Z.
	const float eye[3] = {0.0f, 15.0f, -30.0f};
	const float at[3]  = {0.0f, 8.0f, 0.0f};
	const float up[3]  = {0.0f, 1.0f, 0.0f};
	camera_set(&s->camera, eye, at, up);
	for (int i = 0; i < NUM_LIGHTS; i++) {
		LightState *light = &s->lights[i];
		memset(light, 0, sizeof(*light));
		light->position[0]  = 0.0f;
		light->position[1]  = 15.0f;
		light->position[2]  = -30.0f;
		light->position[3]  = 1.0f;
		light->direction[2] = 1.0f;
		light->falloff[0]   = 800.0f;
		light->falloff[1]   = 1.0f;
		light->falloff[3]   = 1.0f;
		light->color[0] = light->color[1] = light->color[2] = 0.7f;
		light->color[3]                                     = 1.0f;
		const float light_at[3] = {eye[0], eye[1], eye[2] + 1.0f};
		camera_set(&s->light_cameras[i], eye, light_at, up);
	}

	// D32_FLOAT is the main depth and the shadow map, which is sampled.
	CRGPU_FORMAT_CAPABILITIES caps        = 0;
	const CRGPU_FORMAT_CAPABILITIES needs = CRGPU_FORMAT_CAPABILITY_DEPTH_STENCIL_ATTACHMENT | CRGPU_FORMAT_CAPABILITY_SAMPLED;
	if (crgpu_adapter_get_format_capabilities(sample_adapter(app), CRGPU_FORMAT_D32_FLOAT, &caps) != CR_SUCCESS || (caps & needs) != needs) {
		fprintf(stderr, "The adapter doesn't render to and sample D32_FLOAT\n");
		return false;
	}
	if (!load_scene(app, s) ||
	    !create_depth(device, CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT, "depth", &s->depth_image, &s->depth_view))
		return false;
	for (uint32_t i = 0; i < frames; ++i)
		if (!create_depth(device, CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT | CRGPU_IMAGE_USAGE_SAMPLED, "shadow map", &s->shadow_maps[i],
		                  &s->shadow_views[i]))
			return false;
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, sizeof(SceneConstants), "scene constants", &s->scene_constants) ||
	    !sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, sizeof(SceneConstants), "shadow constants", &s->shadow_constants) ||
	    !create_sets(app, s) || !create_pipelines(app, s))
		return false;

	for (uint32_t i = 0; i < frames; ++i) {
		if (!create_list(device, "the clears' list", &s->pre_allocators[i], &s->pre_lists[i]) ||
		    !create_list(device, "the shadow map's barrier list", &s->mid_allocators[i], &s->mid_lists[i]))
			return false;
		for (uint32_t w = 0; w < NUM_CONTEXTS; ++w)
			if (!create_list(device, "a worker's shadow list", &s->workers[w].shadow_allocators[i], &s->workers[w].shadow_lists[i]) ||
			    !create_list(device, "a worker's scene list", &s->workers[w].scene_allocators[i], &s->workers[w].scene_lists[i]))
				return false;
	}

	for (uint32_t w = 0; w < NUM_CONTEXTS; ++w) {
		s->workers[w].s     = s;
		s->workers[w].index = w;
	}
	if (!s->single_threaded) {
		s->done = SDL_CreateSemaphore(0);
		if (!s->done) {
			fprintf(stderr, "SDL_CreateSemaphore: %s\n", SDL_GetError());
			return false;
		}
		for (uint32_t w = 0; w < NUM_CONTEXTS; ++w) {
			s->workers[w].begin = SDL_CreateSemaphore(0);
			if (!s->workers[w].begin) {
				fprintf(stderr, "SDL_CreateSemaphore: %s\n", SDL_GetError());
				return false;
			}
			s->workers[w].thread = SDL_CreateThread(worker_thread, "worker", &s->workers[w]);
			if (!s->workers[w].thread) {
				fprintf(stderr, "SDL_CreateThread: %s\n", SDL_GetError());
				return false;
			}
		}
	}
	return true;
}

static void mt_update(sample_app *app, void *user, double time, double delta) {
	(void) time;
	Multithreading *s = (Multithreading *) user;
	if (s->script_still && s->frames == 10)
		sample_push_scripted_key(app, SDLK_SPACE, SDL_KMOD_NONE);

	const float frame_change = 2.0f * (float) delta;
	if (s->keys[0])
		camera_rotate_yaw(&s->camera, -frame_change);
	if (s->keys[1])
		camera_rotate_yaw(&s->camera, frame_change);
	if (s->keys[2])
		camera_rotate_pitch(&s->camera, frame_change);
	if (s->keys[3])
		camera_rotate_pitch(&s->camera, -frame_change);

	// The original's: each light turns round the vertical, alternate ones
	// the other way, looking at the room's middle.
	if (s->animate) {
		const float y_axis[3] = {0.0f, 1.0f, 0.0f};
		const float at[3]     = {0.0f, 8.0f, 0.0f};
		for (int i = 0; i < NUM_LIGHTS; i++) {
			LightState *light = &s->lights[i];
			rotate_about(light->position, y_axis, (i % 2) ? -frame_change : frame_change);
			float direction[3] = {at[0] - light->position[0], at[1] - light->position[1], at[2] - light->position[2]};
			normalize3(direction);
			light->direction[0] = direction[0];
			light->direction[1] = direction[1];
			light->direction[2] = direction[2];
			light->direction[3] = 0.0f;
			camera_set(&s->light_cameras[i], light->position, at, y_axis);
			camera_matrices(&s->light_cameras[i], 90.0f, (float) sample_width(app), (float) sample_height(app), light->view, light->projection);
		}
	}
	s->frames += 1;
}

static void mt_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	(void) app;
	Multithreading *s = (Multithreading *) user;
	switch (event->key) {
	case SDLK_LEFT: s->keys[0] = event->down; break;
	case SDLK_RIGHT: s->keys[1] = event->down; break;
	case SDLK_UP: s->keys[2] = event->down; break;
	case SDLK_DOWN: s->keys[3] = event->down; break;
	case SDLK_SPACE:
		if (event->down && !event->repeat)
			s->animate = !s->animate;
		break;
	default: break;
	}
}

// The original's FrameResource::WriteConstantBuffers: the world scaled down,
// the scene from the camera, the shadow map from the first light.
static void write_constants(sample_app *app, Multithreading *s, const sample_frame *frame) {
	SceneConstants scene;
	SceneConstants shadow;
	memset(&scene, 0, sizeof(scene));
	memset(&shadow, 0, sizeof(shadow));
	float model[16];
	sample_mat4_identity(model);
	model[0] = model[5] = model[10] = 0.1f;
	memcpy(scene.model, model, sizeof(model));
	memcpy(shadow.model, model, sizeof(model));
	camera_matrices(&s->camera, 90.0f, (float) sample_width(app), (float) sample_height(app), scene.view, scene.projection);
	camera_matrices(&s->light_cameras[0], 90.0f, (float) sample_width(app), (float) sample_height(app), shadow.view, shadow.projection);
	memcpy(scene.lights, s->lights, sizeof(s->lights));
	memcpy(shadow.lights, s->lights, sizeof(s->lights));
	shadow.flags[0]       = 0; // the shadow pass writes the shadow map
	scene.flags[0]        = 1; // the scene pass samples it
	const float ambient[4] = {0.1f, 0.2f, 0.3f, 1.0f};
	memcpy(scene.ambient_color, ambient, sizeof(ambient));
	memcpy(shadow.ambient_color, ambient, sizeof(ambient));
	sample_per_frame_buffer_write(&s->scene_constants, frame, 0, &scene, sizeof(scene));
	sample_per_frame_buffer_write(&s->shadow_constants, frame, 0, &shadow, sizeof(shadow));
}

// The list before the workers': the back buffer, the depth and the shadow
// map into their attachment layouts and cleared, by two passes with no
// draw.
static bool record_pre(Multithreading *s, uint32_t slot, crgpu_image_view back_buffer) {
	crgpu_command_list cmd = s->pre_lists[slot];
	const CR_RESULT result = crgpu_command_allocator_reset(s->pre_allocators[slot]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_allocator_reset (clears): %s\n", cr_result_str(result));
		return false;
	}
	crgpu_command_list_begin(cmd);
	crgpu_command_list_image_barrier_view(cmd, back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	crgpu_command_list_image_barrier(cmd, s->shadow_maps[slot], CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc clear_scene = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {{.image_view = back_buffer, .load_op = CRGPU_LOAD_OP_CLEAR, .store_op = CRGPU_STORE_OP_STORE, .clear_color = {0.0f, 0.0f, 0.0f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width            = WINDOW_WIDTH,
	    .height           = WINDOW_HEIGHT,
	};
	crgpu_command_list_begin_rendering(cmd, &clear_scene);
	crgpu_command_list_end_rendering(cmd);
	const crgpu_rendering_begin_desc clear_shadow = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .depth_attachment =
	        {.image_view = s->shadow_views[slot], .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width  = WINDOW_WIDTH,
	    .height = WINDOW_HEIGHT,
	};
	crgpu_command_list_begin_rendering(cmd, &clear_shadow);
	crgpu_command_list_end_rendering(cmd);
	crgpu_command_list_end(cmd);
	return true;
}

// The list between the passes: the shadow map from written to sampled.
static bool record_mid(Multithreading *s, uint32_t slot) {
	crgpu_command_list cmd = s->mid_lists[slot];
	const CR_RESULT result = crgpu_command_allocator_reset(s->mid_allocators[slot]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_allocator_reset (barrier): %s\n", cr_result_str(result));
		return false;
	}
	crgpu_command_list_begin(cmd);
	crgpu_command_list_image_barrier(cmd, s->shadow_maps[slot], CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	crgpu_command_list_end(cmd);
	return true;
}

static bool mt_render(sample_app *app, void *user, sample_frame *frame) {
	Multithreading *s       = (Multithreading *) user;
	const uint64_t start_ns = SDL_GetTicksNS();
	const uint32_t slot     = frame->index;
	write_constants(app, s, frame);

	// The workers record their shares while this thread records the lists
	// around them.
	s->slot        = slot;
	s->back_buffer = frame->back_buffer;
	if (!s->single_threaded)
		for (uint32_t w = 0; w < NUM_CONTEXTS; ++w)
			SDL_SignalSemaphore(s->workers[w].begin);
	bool ok = record_pre(s, slot, frame->back_buffer) && record_mid(s, slot);
	if (s->single_threaded) {
		for (uint32_t w = 0; w < NUM_CONTEXTS; ++w)
			ok = record_share(s, &s->workers[w], slot, frame->back_buffer) && ok;
	} else {
		for (uint32_t w = 0; w < NUM_CONTEXTS; ++w)
			SDL_WaitSemaphore(s->done);
		if (SDL_GetAtomicInt(&s->failed))
			ok = false;
	}
	if (!ok)
		return false;

	// One submission: the clears, the shadow lists, the barrier, the scene
	// lists, then the framework's list (where it moves the back buffer on).
	uint32_t n                = 0;
	frame->lists_before[n++] = s->pre_lists[slot];
	for (uint32_t w = 0; w < NUM_CONTEXTS; ++w)
		frame->lists_before[n++] = s->workers[w].shadow_lists[slot];
	frame->lists_before[n++] = s->mid_lists[slot];
	for (uint32_t w = 0; w < NUM_CONTEXTS; ++w)
		frame->lists_before[n++] = s->workers[w].scene_lists[slot];
	frame->list_before_count  = n;
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	// The original's title: the CPU's milliseconds a frame for recording,
	// averaged over 200 frames.
	s->cpu_ns += SDL_GetTicksNS() - start_ns;
	if (++s->title_count == 200) {
		char detail[64];
		snprintf(detail, sizeof(detail), "%.4f ms CPU%s", (double) s->cpu_ns / 200.0 / 1e6, s->single_threaded ? ", one thread" : "");
		sample_set_title_detail(app, detail);
		s->title_count = 0;
		s->cpu_ns      = 0;
	}
	return true;
}

static void mt_destroy(sample_app *app, void *user) {
	(void) app;
	Multithreading *s = (Multithreading *) user;
	SDL_SetAtomicInt(&s->stop, 1);
	for (uint32_t w = 0; w < NUM_CONTEXTS; ++w) {
		if (s->workers[w].thread) {
			SDL_SignalSemaphore(s->workers[w].begin);
			SDL_WaitThread(s->workers[w].thread, NULL);
		}
		SDL_DestroySemaphore(s->workers[w].begin);
	}
	SDL_DestroySemaphore(s->done);
	for (uint32_t i = 0; i < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++i) {
		for (uint32_t w = 0; w < NUM_CONTEXTS; ++w) {
			crgpu_command_list_destroy(s->workers[w].shadow_lists[i]);
			crgpu_command_allocator_destroy(s->workers[w].shadow_allocators[i]);
			crgpu_command_list_destroy(s->workers[w].scene_lists[i]);
			crgpu_command_allocator_destroy(s->workers[w].scene_allocators[i]);
		}
		crgpu_command_list_destroy(s->pre_lists[i]);
		crgpu_command_allocator_destroy(s->pre_allocators[i]);
		crgpu_command_list_destroy(s->mid_lists[i]);
		crgpu_command_allocator_destroy(s->mid_allocators[i]);
		crgpu_image_view_destroy(s->shadow_views[i]);
		crgpu_image_destroy(s->shadow_maps[i]);
	}
	crgpu_graphics_pipeline_destroy(s->shadow_pipeline);
	crgpu_graphics_pipeline_destroy(s->scene_pipeline);
	crgpu_shader_module_destroy(s->shadow_frag);
	crgpu_shader_module_destroy(s->shadow_vert);
	crgpu_shader_module_destroy(s->scene_frag);
	crgpu_shader_module_destroy(s->scene_vert);
	crgpu_descriptor_pool_destroy(s->pool);
	crgpu_descriptor_set_layout_destroy(s->shadow_set_layout);
	crgpu_descriptor_set_layout_destroy(s->texture_set_layout);
	crgpu_descriptor_set_layout_destroy(s->scene_set_layout);
	sample_per_frame_buffer_destroy(&s->shadow_constants);
	sample_per_frame_buffer_destroy(&s->scene_constants);
	crgpu_sampler_destroy(s->clamp_sampler);
	crgpu_sampler_destroy(s->wrap_sampler);
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	for (uint32_t i = 0; i < SQUIDROOM_TEXTURE_COUNT; ++i) {
		crgpu_image_view_destroy(s->texture_views[i]);
		crgpu_image_destroy(s->textures[i]);
	}
	crgpu_buffer_view_destroy(s->index_view);
	crgpu_buffer_view_destroy(s->vertex_view);
	crgpu_buffer_destroy(s->index_buffer);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	static const sample_desc desc = {
	    .name   = "Carrottus GPU Multithreading",
	    .width  = WINDOW_WIDTH,
	    .height = WINDOW_HEIGHT,
	    // The original's window doesn't resize: its shadow map is the
	    // window's size, which its shader has as a constant.
	    .resizable          = false,
	    .required_features  = CRGPU_FEATURE_TEXTURE_COMPRESSION_BC,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    .max_descriptors    = 512,
	    .max_samplers       = 16,
	    .usage              = "  --single-threaded  every list recorded on the main thread (the original's SINGLETHREADED)\n"
	                          "  --script still     press Space at frame 10: the lights stop\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = mt_parse_argument,
	    .init           = mt_init,
	    .update         = mt_update,
	    .render         = mt_render,
	    .key            = mt_key,
	    .destroy        = mt_destroy,
	};
	static Multithreading state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
