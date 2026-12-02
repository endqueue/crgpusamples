//
// Carrottus GPU port of D3D12DynamicIndexing from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight, the camera) - see
// ../../README.md. A 15 x 8 grid of the "occcity" building mesh; each
// building's pixel shader indexes one shared table of textures (Carrottus
// GPU's bindless sampled images) to pick its own generated material, blended
// with the city's diffuse texture. WASD, the arrow keys and the mouse move
// the camera.
//
// The diffuse texture is occcity.bin's BC1 image, uploaded as
// CRGPU_FORMAT_BC1_UNORM where the adapter reports
// CRGPU_FEATURE_TEXTURE_COMPRESSION_BC, as the original uploads it. On an
// adapter without it the sample decodes it on the CPU into R8G8B8A8_UNORM
// (--decode-bc1-on-cpu takes that path anywhere). The original's mip chain
// is not uploaded: one level, as before.
//
// Per frame in flight: a constant buffer of every building's slice and one
// descriptor set naming it, as the original keeps a frame resource a frame.
// Where the original makes a constant buffer view a building, each draw here
// binds the frame's set at its building's offset (a dynamic uniform buffer,
// card A3: crgpu_command_list_bind_graphics_descriptor_sets_dynamic).
//
// occcity.bin is copied unchanged from Microsoft's
// Samples/Desktop/D3D12DynamicIndexing/src/; its offsets and sizes below are
// that sample's occcity.h.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_camera.h"
#include "sample_file.h"
#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "scene_frag.shader.h"
#include "scene_vert.shader.h"

#if !CRGPU_EXT_BINDLESS
#error "DynamicIndexing needs CRGPU_EXT_BINDLESS (Vulkan and D3D12 only: see carrottus/CLAUDE.md and ../../README.md)."
#endif

#define CITY_ROW_COUNT 15
#define CITY_COLUMN_COUNT 8
#define CITY_MATERIAL_COUNT (CITY_ROW_COUNT * CITY_COLUMN_COUNT) // 120
#define CITY_MATERIAL_TEXTURE_WIDTH 64
#define CITY_MATERIAL_TEXTURE_HEIGHT 64
#define CITY_SPACING_INTERVAL 16.0f

// occcity.bin's layout, from Microsoft's occcity.h.
#define VERTEX_DATA_OFFSET 524288u
#define VERTEX_DATA_SIZE 820248u
#define INDEX_DATA_OFFSET 1344536u
#define INDEX_DATA_SIZE 74568u
#define VERTEX_STRIDE 44u
#define DIFFUSE_BC1_OFFSET 0u
#define DIFFUSE_BC1_ROW_PITCH 2048u
#define DIFFUSE_TEXTURE_WIDTH 1024u
#define DIFFUSE_TEXTURE_HEIGHT 1024u
// Its first level: 256 rows of 256 blocks of 8 bytes.
#define DIFFUSE_BC1_SIZE (DIFFUSE_BC1_ROW_PITCH * (DIFFUSE_TEXTURE_HEIGHT / 4u))

// Each building's constants are a slice of its frame's buffer,
// DynamicIndexing::cbv_stride apart: a matrix rounded up to the adapter's
// uniform offset alignment, as every dynamic offset must be a multiple of
// it.

// Vulkan's aspect bits (COLOR 1, DEPTH 2, STENCIL 4): crgpu.h's
// subresource range has no named constants for them yet.
#define CRGPU_ASPECT_DEPTH_BIT 0x00000002u

typedef struct Vertex {
	float position[3];
	float normal[3]; // unused by these shaders; kept for occcity.bin's layout
	float uv[2];
	float tangent[3]; // unused
} Vertex;

typedef struct PushConstants {
	uint32_t diffuse_index;
	uint32_t material_index;
} PushConstants;

// BC1 (DXT1) to RGBA8 on the CPU, for an adapter without BC.
static void bc1_unpack_565(uint16_t c, uint8_t rgb[3]) {
	rgb[0] = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
	rgb[1] = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
	rgb[2] = (uint8_t)((c & 0x1F) * 255 / 31);
}

static void bc1_decode_block(const uint8_t *block, uint32_t x0, uint32_t y0, uint32_t width, uint32_t height, uint8_t *out_rgba) {
	uint16_t c0 = (uint16_t)(block[0] | (block[1] << 8));
	uint16_t c1 = (uint16_t)(block[2] | (block[3] << 8));
	// Widened before shifting: a byte promotes to int, and 255 << 24 overflows it.
	uint32_t indices = (uint32_t)block[4] | ((uint32_t)block[5] << 8) | ((uint32_t)block[6] << 16) | ((uint32_t)block[7] << 24);

	uint8_t colors[4][3];
	bc1_unpack_565(c0, colors[0]);
	bc1_unpack_565(c1, colors[1]);
	if (c0 > c1) {
		for (int i = 0; i < 3; i++) {
			colors[2][i] = (uint8_t)((2 * colors[0][i] + colors[1][i]) / 3);
			colors[3][i] = (uint8_t)((colors[0][i] + 2 * colors[1][i]) / 3);
		}
	} else {
		for (int i = 0; i < 3; i++) {
			colors[2][i] = (uint8_t)((colors[0][i] + colors[1][i]) / 2);
			colors[3][i] = 0;
		}
	}

	for (uint32_t py = 0; py < 4; py++) {
		uint32_t y = y0 + py;
		if (y >= height) continue;
		for (uint32_t px = 0; px < 4; px++) {
			uint32_t x = x0 + px;
			if (x >= width) continue;
			uint32_t idx = (indices >> (2 * (py * 4 + px))) & 0x3u;
			uint8_t *dst = out_rgba + (size_t) (y * width + x) * 4;
			dst[0] = colors[idx][0];
			dst[1] = colors[idx][1];
			dst[2] = colors[idx][2];
			dst[3] = 255;
		}
	}
}

static void bc1_decode(const uint8_t *src, uint32_t width, uint32_t height, uint32_t src_row_pitch, uint8_t *out_rgba) {
	for (uint32_t by = 0; by * 4 < height; by++) {
		for (uint32_t bx = 0; bx * 4 < width; bx++) {
			const uint8_t *block = src + (size_t) by * src_row_pitch + (size_t) bx * 8;
			bc1_decode_block(block, bx * 4, by * 4, width, height, out_rgba);
		}
	}
}

// ---------------------------------------------------------------------------
// HSL -> RGB, for the procedurally-generated material textures (same
// rainbow-gradient technique as the original sample).
// ---------------------------------------------------------------------------

static float hsl_hue_to_rgb(float p, float q, float t) {
	if (t < 0.0f) t += 1.0f;
	if (t > 1.0f) t -= 1.0f;
	if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
	if (t < 1.0f / 2.0f) return q;
	if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
	return p;
}

static void hsl_to_rgb8(float h, float s, float l, uint8_t out[3]) {
	float r, g, b;
	if (s == 0.0f) {
		r = g = b = l;
	} else {
		float q = l < 0.5f ? l * (1.0f + s) : l + s - l * s;
		float p = 2.0f * l - q;
		r = hsl_hue_to_rgb(p, q, h + 1.0f / 3.0f);
		g = hsl_hue_to_rgb(p, q, h);
		b = hsl_hue_to_rgb(p, q, h - 1.0f / 3.0f);
	}
	out[0] = (uint8_t)(r * 255.0f);
	out[1] = (uint8_t)(g * 255.0f);
	out[2] = (uint8_t)(b * 255.0f);
}

typedef struct DynamicIndexing {
	bool force_cpu_decode;
	sample_camera camera;
	float model_matrices[CITY_MATERIAL_COUNT][16];
	uint32_t index_count;
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_buffer index_buffer;
	crgpu_buffer_view index_buffer_view;
	crgpu_image diffuse_image;
	crgpu_image_view diffuse_view;
	uint32_t diffuse_bindless_index;
	crgpu_image material_images[CITY_MATERIAL_COUNT];
	crgpu_image_view material_views[CITY_MATERIAL_COUNT];
	uint32_t material_bindless_index[CITY_MATERIAL_COUNT];
	crgpu_buffer staging_buffers[CITY_MATERIAL_COUNT + 1];
	crgpu_sampler sampler;
	crgpu_descriptor_set_layout sampler_layout;
	crgpu_descriptor_pool sampler_pool;
	crgpu_descriptor_set sampler_set;
	crgpu_descriptor_set_layout cbv_layout;
	crgpu_descriptor_pool cbv_pool;
	sample_per_frame_buffer cbv_buffers;
	uint32_t cbv_stride;
	crgpu_descriptor_set cbv_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
	crgpu_image depth_image;
	crgpu_image_view depth_view;
} DynamicIndexing;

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

// Records the upload of one level of `format` into a new image: `rows` rows
// of `row_bytes` bytes each (rows of texels, or of blocks for BC1), copied
// into a staging buffer laid out as crgpu_image_get_buffer_copy_size says.
// The staging buffer lives until the one-time list is waited for. NULL,
// printed, on failure.
static crgpu_image record_upload(crgpu_device device, crgpu_command_list cmd, CRGPU_FORMAT format, uint32_t width, uint32_t height,
                                 const uint8_t *data, uint64_t data_row_pitch, uint32_t rows, uint64_t row_bytes, uint32_t texels_per_row_unit,
                                 const char *name, crgpu_buffer *out_staging) {
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_SAMPLED | CRGPU_IMAGE_USAGE_TRANSFER_DST,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = format,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .debug_name   = name,
	};
	crgpu_image image = NULL;
	CR_RESULT result  = crgpu_image_create(device, &image_desc, &image);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_create (%s): %s\n", name, cr_result_str(result));
		return NULL;
	}
	uint64_t row_pitch  = 0;
	uint64_t total_size = 0;
	crgpu_image_get_buffer_copy_size(image, 0, &row_pitch, &total_size);
	if (row_pitch < row_bytes || total_size < row_pitch * rows) {
		fprintf(stderr, "crgpu_image_get_buffer_copy_size (%s): %llu bytes a row, %llu in all, for %u rows of %llu\n", name,
		        (unsigned long long) row_pitch, (unsigned long long) total_size, rows, (unsigned long long) row_bytes);
		crgpu_image_destroy(image);
		return NULL;
	}
	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = total_size,
	    .debug_name  = name,
	};
	uint8_t *mapped = NULL;
	result          = crgpu_buffer_create(device, &staging_desc, out_staging);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(*out_staging, 0, 0, (void **) &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the staging buffer (%s): %s\n", name, cr_result_str(result));
		crgpu_image_destroy(image);
		return NULL;
	}
	for (uint32_t y = 0; y < rows; y++)
		memcpy(mapped + y * row_pitch, data + y * data_row_pitch, (size_t) row_bytes);
	result = crgpu_buffer_flush(*out_staging, 0, 0);
	crgpu_buffer_unmap(*out_staging);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush (%s): %s\n", name, cr_result_str(result));
		crgpu_image_destroy(image);
		return NULL;
	}
	crgpu_command_list_image_barrier(cmd, image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_TRANSFER_DST);
	// The row length is in texels: the pitch's blocks (or texels) times the
	// texels each spans across.
	const crgpu_image_buffer_copy_desc copy_desc = {
	    .buffer_row_length = (uint32_t) (row_pitch / (row_bytes / ((width + texels_per_row_unit - 1) / texels_per_row_unit))) * texels_per_row_unit,
	    .array_layer_count = 1,
	    .width             = width,
	    .height            = height,
	    .depth             = 1,
	};
	result = crgpu_command_list_copy_buffer_to_image(cmd, *out_staging, image, &copy_desc);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_list_copy_buffer_to_image (%s): %s\n", name, cr_result_str(result));
		crgpu_image_destroy(image);
		return NULL;
	}
	crgpu_command_list_image_barrier(cmd, image, CRGPU_IMAGE_LAYOUT_TRANSFER_DST, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	return image;
}

// A 2D view of an image's one level, registered in the bindless table.
static bool view_and_register(crgpu_device device, crgpu_image image, crgpu_image_view *out_view, uint32_t *out_index) {
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = image,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = 1 /* COLOR */, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	CR_RESULT result = crgpu_image_view_create(image, &view_desc, out_view);
	if ((result == CR_SUCCESS))
		result = crgpu_bindless_register_sampled_image(device, *out_view, out_index);
	if (CR_FAILED(result)) {
		fprintf(stderr, "a texture's view and bindless slot: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// The depth buffer at the back buffers' size. Made again on a resize; it
// is cleared every pass, so it comes from UNDEFINED each frame.
static bool create_depth(sample_app *app, DynamicIndexing *s, uint32_t width, uint32_t height) {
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
	return true;
}

// Uploads the diffuse texture and the materials, and registers each.
static bool upload_textures(sample_app *app, DynamicIndexing *s, const uint8_t *file) {
	const crgpu_device device = sample_device(app);
	const bool bc1_on_gpu     = (sample_device_features(app) & CRGPU_FEATURE_TEXTURE_COMPRESSION_BC) && !s->force_cpu_decode;
	printf("Diffuse texture: %s\n", bc1_on_gpu ? "BC1_UNORM, sampled as it is" : "BC1 decoded on the CPU into R8G8B8A8_UNORM");
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	uint32_t staging_count = 0;
	bool ok                = true;
	if (bc1_on_gpu) {
		// Rows of blocks: 256 rows of 2048 bytes, each block 4 texels wide.
		s->diffuse_image = record_upload(device, cmd, CRGPU_FORMAT_BC1_UNORM, DIFFUSE_TEXTURE_WIDTH, DIFFUSE_TEXTURE_HEIGHT, file + DIFFUSE_BC1_OFFSET,
		                                 DIFFUSE_BC1_ROW_PITCH, DIFFUSE_TEXTURE_HEIGHT / 4u, DIFFUSE_BC1_ROW_PITCH, 4, "diffuse (BC1)",
		                                 &s->staging_buffers[staging_count++]);
	} else {
		uint8_t *rgba = (uint8_t *) malloc((size_t) DIFFUSE_TEXTURE_WIDTH * DIFFUSE_TEXTURE_HEIGHT * 4);
		if (!rgba) {
			fprintf(stderr, "No memory for the decoded diffuse texture\n");
			ok = false;
		} else {
			bc1_decode(file + DIFFUSE_BC1_OFFSET, DIFFUSE_TEXTURE_WIDTH, DIFFUSE_TEXTURE_HEIGHT, DIFFUSE_BC1_ROW_PITCH, rgba);
			s->diffuse_image = record_upload(device, cmd, CRGPU_FORMAT_R8G8B8A8_UNORM, DIFFUSE_TEXTURE_WIDTH, DIFFUSE_TEXTURE_HEIGHT, rgba,
			                                 (uint64_t) DIFFUSE_TEXTURE_WIDTH * 4, DIFFUSE_TEXTURE_HEIGHT, (uint64_t) DIFFUSE_TEXTURE_WIDTH * 4, 1,
			                                 "diffuse (decoded)", &s->staging_buffers[staging_count++]);
			free(rgba);
		}
	}
	ok = ok && s->diffuse_image;

	// The materials: a rainbow ramp across them, as the original makes.
	uint8_t *material_rgba = ok ? (uint8_t *) malloc((size_t) CITY_MATERIAL_TEXTURE_WIDTH * CITY_MATERIAL_TEXTURE_HEIGHT * 4) : NULL;
	if (ok && !material_rgba) {
		fprintf(stderr, "No memory for a material texture\n");
		ok = false;
	}
	const float grad_step = 1.0f / (float) CITY_MATERIAL_COUNT;
	for (uint32_t i = 0; ok && i < CITY_MATERIAL_COUNT; i++) {
		const float t = (float) i * grad_step;
		for (uint32_t y = 0; y < CITY_MATERIAL_TEXTURE_HEIGHT; y++) {
			const float t_row = t + ((float) y / (float) CITY_MATERIAL_TEXTURE_HEIGHT) * grad_step;
			uint8_t rgb[3];
			hsl_to_rgb8(t_row, 0.5f, 0.5f, rgb);
			for (uint32_t x = 0; x < CITY_MATERIAL_TEXTURE_WIDTH; x++) {
				uint8_t *dst = material_rgba + (size_t) (y * CITY_MATERIAL_TEXTURE_WIDTH + x) * 4;
				dst[0]       = rgb[0];
				dst[1]       = rgb[1];
				dst[2]       = rgb[2];
				dst[3]       = 255;
			}
		}
		s->material_images[i] = record_upload(device, cmd, CRGPU_FORMAT_R8G8B8A8_UNORM, CITY_MATERIAL_TEXTURE_WIDTH, CITY_MATERIAL_TEXTURE_HEIGHT,
		                                      material_rgba, CITY_MATERIAL_TEXTURE_WIDTH * 4, CITY_MATERIAL_TEXTURE_HEIGHT,
		                                      CITY_MATERIAL_TEXTURE_WIDTH * 4, 1, "material", &s->staging_buffers[staging_count++]);
		ok = s->material_images[i] != NULL;
	}
	free(material_rgba);
	ok = sample_one_time_submit(app, cmd) && ok;
	for (uint32_t i = 0; i < staging_count; i++) {
		crgpu_buffer_destroy(s->staging_buffers[i]);
		s->staging_buffers[i] = NULL;
	}
	if (!ok || !view_and_register(device, s->diffuse_image, &s->diffuse_view, &s->diffuse_bindless_index))
		return false;
	for (uint32_t i = 0; i < CITY_MATERIAL_COUNT; i++)
		if (!view_and_register(device, s->material_images[i], &s->material_views[i], &s->material_bindless_index[i]))
			return false;
	return true;
}

static bool indexing_init(sample_app *app, void *user) {
	DynamicIndexing *s        = (DynamicIndexing *) user;
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);
	s->diffuse_bindless_index = CRGPU_BINDLESS_INVALID_INDEX;
	for (uint32_t i = 0; i < CITY_MATERIAL_COUNT; i++)
		s->material_bindless_index[i] = CRGPU_BINDLESS_INVALID_INDEX;
	sample_camera_init(&s->camera, (CITY_COLUMN_COUNT / 2.0f) * CITY_SPACING_INTERVAL - (CITY_SPACING_INTERVAL / 2.0f), 15.0f, 50.0f);
	s->camera.move_speed = CITY_SPACING_INTERVAL * 2.0f;

	// occcity.bin: the diffuse texture, the vertices and the indices, each
	// range checked against the file before it is read.
	void *file         = NULL;
	uint64_t file_size = 0;
	if (!sample_file_read("occcity.bin", &file, &file_size))
		return false;
	const uint8_t *data = (const uint8_t *) file;
	bool ok             = sample_file_range("occcity.bin", file_size, DIFFUSE_BC1_OFFSET, DIFFUSE_BC1_SIZE, "the diffuse texture") &&
	          sample_file_range("occcity.bin", file_size, VERTEX_DATA_OFFSET, VERTEX_DATA_SIZE, "the vertices") &&
	          sample_file_range("occcity.bin", file_size, INDEX_DATA_OFFSET, INDEX_DATA_SIZE, "the indices") &&
	          create_filled_buffer(device, CRGPU_BUFFER_USAGE_VERTEX, data + VERTEX_DATA_OFFSET, VERTEX_DATA_SIZE, "city vertices", &s->vertex_buffer) &&
	          create_filled_buffer(device, CRGPU_BUFFER_USAGE_INDEX, data + INDEX_DATA_OFFSET, INDEX_DATA_SIZE, "city indices", &s->index_buffer) &&
	          upload_textures(app, s, data);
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

	const crgpu_sampler_desc sampler_desc = {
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
	result = crgpu_sampler_create(device, &sampler_desc, &s->sampler);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_sampler_create: %s\n", cr_result_str(result));
		return false;
	}

	// Sets: 0 the bindless table, 1 the sampler, 2 a building's constants.
	const crgpu_descriptor_set_layout_desc sampler_layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT}},
	    .binding_count = 1,
	};
	const crgpu_descriptor_pool_desc sampler_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = 1,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &sampler_layout_desc, &s->sampler_layout);
	if ((result == CR_SUCCESS))
		result = crgpu_descriptor_pool_create(device, &sampler_pool_desc, &s->sampler_pool);
	if ((result == CR_SUCCESS)) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL}, .pool = s->sampler_pool, .set_layouts = {s->sampler_layout}, .set_count = 1};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->sampler_set);
	}
	if (CR_FAILED(result)) {
		fprintf(stderr, "the sampler's set: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_write_descriptor_set sampler_write = {
	    .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	    .dst_set          = s->sampler_set,
	    .dst_binding      = 0,
	    .descriptor_count = 1,
	    .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLER,
	    .sampler          = s->sampler,
	};
	crgpu_device_update_descriptor_sets(device, &sampler_write, 1);

	const crgpu_descriptor_set_layout_desc cbv_layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX}},
	    .binding_count = 1,
	};
	const crgpu_descriptor_pool_desc cbv_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = frames,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .count = frames}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &cbv_layout_desc, &s->cbv_layout);
	if ((result == CR_SUCCESS))
		result = crgpu_descriptor_pool_create(device, &cbv_pool_desc, &s->cbv_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the constants' layout and pool: %s\n", cr_result_str(result));
		return false;
	}
	const uint32_t alignment = sample_adapter_properties(app)->uniform_buffer_offset_alignment;
	s->cbv_stride            = (uint32_t) ((sizeof(float) * 16 + alignment - 1) / alignment * alignment);
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, (uint64_t) s->cbv_stride * CITY_MATERIAL_COUNT, "building constants", &s->cbv_buffers))
		return false;
	for (uint32_t f = 0; f < frames; ++f) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL}, .pool = s->cbv_pool, .set_layouts = {s->cbv_layout}, .set_count = 1};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->cbv_sets[f]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create: %s\n", cr_result_str(result));
			return false;
		}
		// One building's matrix; each draw's offset says whose.
		const crgpu_descriptor_buffer_info buffer_info = {.buffer = s->cbv_buffers.buffers[f], .offset = 0, .range = sizeof(float) * 16};
		const crgpu_write_descriptor_set write         = {
		    .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
		    .dst_set          = s->cbv_sets[f],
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
			sample_mat4_translation(col * CITY_SPACING_INTERVAL, 0.02f * (float) i, -(float) row * CITY_SPACING_INTERVAL, s->model_matrices[i]);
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
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32_FLOAT, .offset = offsetof(Vertex, uv)},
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
	    .descriptor_set_layouts      = {crgpu_device_get_bindless_descriptor_set_layout(device), s->sampler_layout, s->cbv_layout},
	    .descriptor_set_layout_count = 3,
	    .push_constant_ranges        = {{.offset = 0, .size = sizeof(PushConstants), .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT}},
	    .push_constant_range_count   = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return create_depth(app, s, sample_width(app), sample_height(app));
}

static bool indexing_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return create_depth(app, (DynamicIndexing *) user, width, height);
}

// --decode-bc1-on-cpu: the path an adapter without BC takes, on any
// adapter, so an unattended run can capture it.
static bool indexing_parse_argument(void *user, int argc, char **argv, int *i) {
	(void) argc;
	if (strcmp(argv[*i], "--decode-bc1-on-cpu") != 0)
		return false;
	((DynamicIndexing *) user)->force_cpu_decode = true;
	return true;
}

static void indexing_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	sample_camera_update(&((DynamicIndexing *) user)->camera, (float) delta);
}

static void indexing_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	(void) app;
	sample_camera_on_key(&((DynamicIndexing *) user)->camera, event);
}

static void indexing_mouse(sample_app *app, void *user, const SDL_Event *event) {
	(void) app;
	sample_camera_on_mouse(&((DynamicIndexing *) user)->camera, event);
}

static bool indexing_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	DynamicIndexing *s     = (DynamicIndexing *) user;
	crgpu_command_list cmd = frame->cmd;

	float view[16], proj[16], view_proj[16];
	sample_camera_view(&s->camera, view);
	sample_mat4_perspective_rh(0.8f, (float) frame->width / (float) frame->height, 1.0f, 1000.0f, proj);
	sample_mat4_multiply(proj, view, view_proj);
	for (uint32_t i = 0; i < CITY_MATERIAL_COUNT; i++) {
		float mvp[16];
		sample_mat4_multiply(view_proj, s->model_matrices[i], mvp);
		sample_per_frame_buffer_write(&s->cbv_buffers, frame, (uint64_t) i * s->cbv_stride, mvp, sizeof(mvp));
	}

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {{.image_view = frame->back_buffer, .load_op = CRGPU_LOAD_OP_CLEAR, .store_op = CRGPU_STORE_OP_STORE, .clear_color = {0.0f, 0.2f, 0.4f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width            = frame->width,
	    .height           = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->pipeline);
	crgpu_command_list_bind_graphics_bindless_resources(cmd, s->pipeline, 0);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->pipeline, 1, &s->sampler_set, 1);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->vertex_buffer_view);
	crgpu_command_list_set_index_buffer(cmd, s->index_buffer_view);
	for (uint32_t i = 0; i < CITY_MATERIAL_COUNT; i++) {
		const PushConstants pc = {.diffuse_index = s->diffuse_bindless_index, .material_index = s->material_bindless_index[i]};
		crgpu_command_list_push_graphics_constants(cmd, s->pipeline, 0, sizeof(pc), &pc);
		const uint32_t offset = i * s->cbv_stride;
		const CR_RESULT bound = crgpu_command_list_bind_graphics_descriptor_sets_dynamic(cmd, s->pipeline, 2, &s->cbv_sets[frame->index], 1, &offset, 1);
		if (CR_FAILED(bound)) {
			fprintf(stderr, "crgpu_command_list_bind_graphics_descriptor_sets_dynamic: %s\n", cr_result_str(bound));
			return false;
		}
		crgpu_command_list_draw_indexed(cmd, s->index_count, 0, 0);
	}
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void indexing_destroy(sample_app *app, void *user) {
	DynamicIndexing *s        = (DynamicIndexing *) user;
	const crgpu_device device = sample_device(app);
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	sample_per_frame_buffer_destroy(&s->cbv_buffers);
	crgpu_descriptor_pool_destroy(s->cbv_pool);
	crgpu_descriptor_set_layout_destroy(s->cbv_layout);
	crgpu_descriptor_pool_destroy(s->sampler_pool);
	crgpu_descriptor_set_layout_destroy(s->sampler_layout);
	crgpu_sampler_destroy(s->sampler);
	for (uint32_t i = 0; i < CITY_MATERIAL_COUNT; i++) {
		if (s->material_bindless_index[i] != CRGPU_BINDLESS_INVALID_INDEX)
			crgpu_bindless_unregister_sampled_image(device, s->material_bindless_index[i]);
		crgpu_image_view_destroy(s->material_views[i]);
		crgpu_image_destroy(s->material_images[i]);
	}
	if (s->diffuse_bindless_index != CRGPU_BINDLESS_INVALID_INDEX)
		crgpu_bindless_unregister_sampled_image(device, s->diffuse_bindless_index);
	crgpu_image_view_destroy(s->diffuse_view);
	crgpu_image_destroy(s->diffuse_image);
	for (uint32_t i = 0; i < CITY_MATERIAL_COUNT + 1; i++)
		crgpu_buffer_destroy(s->staging_buffers[i]);
	crgpu_buffer_view_destroy(s->index_buffer_view);
	crgpu_buffer_destroy(s->index_buffer);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the projection follows the aspect.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU DynamicIndexing",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .required_features  = CRGPU_FEATURE_BINDLESS,
	    .optional_features  = CRGPU_FEATURE_TEXTURE_COMPRESSION_BC,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // The sample's own pools, with room to spare; the bindless table is
	    // added to the budget it comes out of.
	    .max_descriptors       = 1024,
	    .max_samplers          = 64,
	    .budget_bindless_table = true,
	    .usage                 = "  --decode-bc1-on-cpu     decode the diffuse texture on the CPU, as an adapter without BC does\n",
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = indexing_parse_argument,
	    .init           = indexing_init,
	    .resize         = indexing_resize,
	    .update         = indexing_update,
	    .render         = indexing_render,
	    .key            = indexing_key,
	    .mouse          = indexing_mouse,
	    .destroy        = indexing_destroy,
	};
	static DynamicIndexing state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
