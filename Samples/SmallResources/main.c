//
// Carrottus GPU port of D3D12SmallResources from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight) - see
// ../../README.md. What it shows: heaps and the resources placed in them
// (crgpu_heap_create, crgpu_heap_get_*_placement_requirements,
// crgpu_buffer_create_placed, crgpu_image_create_placed).
//
// An 11 x 7 grid of small (32 x 32) checkerboard textures, each drawn on its
// own quad. Space switches between the two ways of making the textures:
// placed, one after another in a single heap, or committed, one device
// allocation each - the switch D3D12SmallResources makes with
// m_usePlacedResources. The window title says which, and how much heap the
// placed textures take.
//
// Deviations from the original:
// - The vertex buffer is placed too, in a heap of device memory, and the
//   staging buffer that fills it and the textures is placed in a heap of
//   upload memory where the device has one (CRGPU_FEATURE_MAPPABLE_HEAPS;
//   not a Mac without Apple silicon, where it falls back to
//   crgpu_buffer_create). The original has no buffer heaps. This way the
//   sample places every kind of resource Carrottus GPU can place.
// - The title shows the heap's size, not the adapter's memory use: Carrottus GPU
//   has no memory budget query (QueryVideoMemoryInfo,
//   VK_EXT_memory_budget, MTLDevice.currentAllocatedSize) yet. So the
//   committed mode can't say what it costs.
// - Textures are placed at the alignment the heap reports. On D3D12 that is
//   64 KiB per texture today, as committed: Carrottus GPU doesn't ask for
//   D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT (4 KiB) yet, which is the
//   original's whole point (see carrottus/CLAUDE.md). On Vulkan and Metal the
//   placed textures pack as tightly as the driver allows.
// - One upload on the graphics queue instead of a copy queue, as in
//   ../HelloTexture, and one staging buffer for all textures, filled once,
//   instead of one per texture per switch.
// - A dynamic sampler and separate SAMPLED_IMAGE + SAMPLER descriptors, for
//   the same reasons as ../HelloTexture (see its header). One descriptor set
//   per texture stands in for the original's SRV table slot per texture.
// - Random colours from the framework's generator (sample_random.h, seeded
//   with the original's 100) instead of rand(), so the picture is the same
//   on every platform.
//
// Nothing is rewritten a frame, so nothing is kept a frame in flight: the
// switch and a resize wait for the GPU first, as the original's switch
// does.
//

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"
#include "sample_random.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "heaps_vert.shader.h"
#include "heaps_frag.shader.h"

#define GRID_WIDTH 11
#define GRID_HEIGHT 7
#define TEXTURE_COUNT (GRID_WIDTH * GRID_HEIGHT)
#define TEXTURE_WIDTH 32
#define TEXTURE_HEIGHT 32
#define TEXTURE_PIXEL_SIZE 4

// Where texture data starts in a buffer: D3D12's
// D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, the strictest of the three APIs.
#define TEXTURE_DATA_ALIGNMENT 512u

typedef struct Vertex {
	float position[3];
	float uv[2];
} Vertex;

// false, printed, on failure.
static bool check(CR_RESULT result, const char *what) {
	if (CR_FAILED(result)) {
		fprintf(stderr, "%s: %s\n", what, cr_result_str(result));
		return false;
	}
	return true;
}

static uint64_t align_up(uint64_t value, uint64_t alignment) {
	return (value + alignment - 1) / alignment * alignment;
}

// D3D12SmallResources::GenerateTexture: an 8 x 8 checkerboard of black and
// one random colour from `random`, which the caller seeds so the colours
// come out the same every time.
static void generate_texture(sample_random *random, uint8_t *pixels) {
	const uint32_t row_pitch    = TEXTURE_WIDTH * TEXTURE_PIXEL_SIZE;
	const uint32_t cell_pitch   = row_pitch >> 3;
	const uint32_t cell_height  = TEXTURE_WIDTH >> 3;
	const uint32_t texture_size = row_pitch * TEXTURE_HEIGHT;

	const uint8_t r = (uint8_t) (sample_random_next(random) & 0xff);
	const uint8_t g = (uint8_t) (sample_random_next(random) & 0xff);
	const uint8_t b = (uint8_t) (sample_random_next(random) & 0xff);
	for (uint32_t n = 0; n < texture_size; n += TEXTURE_PIXEL_SIZE) {
		const uint32_t i = (n % row_pitch) / cell_pitch;
		const uint32_t j = (n / row_pitch) / cell_height;
		const bool black = i % 2 == j % 2;
		pixels[n]        = black ? 0x00 : r;
		pixels[n + 1]    = black ? 0x00 : g;
		pixels[n + 2]    = black ? 0x00 : b;
		pixels[n + 3]    = 0xff;
	}
}

// Rounds a heap size up to what crgpu_heap_create takes.
static uint64_t heap_size_for(uint64_t bytes) {
	return align_up(bytes, CRGPU_HEAP_SIZE_GRANULARITY);
}

static const crgpu_image_desc texture_desc = {
    .base = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
    .usage        = CRGPU_IMAGE_USAGE_SAMPLED | CRGPU_IMAGE_USAGE_TRANSFER_DST,
    .type         = CRGPU_IMAGE_TYPE_2D,
    .format       = CRGPU_FORMAT_R8G8B8A8_UNORM,
    .width        = TEXTURE_WIDTH,
    .height       = TEXTURE_HEIGHT,
    .depth        = 1,
    .array_layers = 1,
    .mip_levels   = 1,
};

// The textures of one mode, and the heap they are in if they are placed.
typedef struct Textures {
	bool placed;
	crgpu_heap heap; // NULL when committed
	crgpu_placement_requirements requirements;
	uint64_t stride; // Bytes from one placed texture to the next
	crgpu_image images[TEXTURE_COUNT];
	crgpu_image_view views[TEXTURE_COUNT];
} Textures;

// D3D12SmallResources::CreateTextures, without the upload: the images, in
// one heap when [placed] and one allocation each when not. False, printed,
// on failure; what was made is left in [out] for destroy_textures.
static bool create_textures(crgpu_device device, bool placed, Textures *out) {
	memset(out, 0, sizeof(*out));
	out->placed = placed;

	if (placed) {
		// A heap is needed to ask what a texture needs from one, and its
		// size depends on the answer: ask a small heap of the same kind and
		// class first. The answer is the same for every heap of that kind
		// and class on a device.
		crgpu_heap_desc probe_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_HEAP_DESC, NULL},
		    .memory_kind    = CRGPU_MEMORY_KIND_DEVICE,
		    .resource_class = CRGPU_HEAP_RESOURCE_CLASS_IMAGES,
		    .size           = CRGPU_HEAP_SIZE_GRANULARITY,
		};
		crgpu_heap probe = NULL;
		if (!check(crgpu_heap_create(device, &probe_desc, &probe), "crgpu_heap_create (probe)"))
			return false;
		out->requirements.base = (CR_STRUCT_BASE_OUT) {CR_STRUCT_TYPE_GPU_PLACEMENT_REQUIREMENTS, NULL};
		bool probed = check(crgpu_heap_get_image_placement_requirements(probe, &texture_desc, &out->requirements),
		                    "crgpu_heap_get_image_placement_requirements");
		crgpu_heap_destroy(probe);
		if (!probed)
			return false;

		// The textures one after another, each at the next offset its
		// alignment allows.
		out->stride = align_up(out->requirements.size, out->requirements.alignment);
		crgpu_heap_desc heap_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_HEAP_DESC, NULL},
		    .memory_kind    = CRGPU_MEMORY_KIND_DEVICE,
		    .resource_class = CRGPU_HEAP_RESOURCE_CLASS_IMAGES,
		    .size           = heap_size_for(out->stride * TEXTURE_COUNT),
		};
		if (!check(crgpu_heap_create(device, &heap_desc, &out->heap), "crgpu_heap_create (textures)"))
			return false;

		for (uint32_t n = 0; n < TEXTURE_COUNT; n++)
			if (!check(crgpu_image_create_placed(out->heap, n * out->stride, &texture_desc, &out->images[n]),
			           "crgpu_image_create_placed"))
				return false;
	} else {
		for (uint32_t n = 0; n < TEXTURE_COUNT; n++)
			if (!check(crgpu_image_create(device, &texture_desc, &out->images[n]), "crgpu_image_create"))
				return false;
	}

	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		crgpu_image_view_desc view_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
		    .parent_image      = out->images[n],
		    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
		    .subresource_range = {.aspect_mask = CRGPU_IMAGE_ASPECT_COLOR, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
		};
		if (!check(crgpu_image_view_create(out->images[n], &view_desc, &out->views[n]), "crgpu_image_view_create"))
			return false;
	}
	return true;
}

// Every placed image is destroyed before its heap.
static void destroy_textures(Textures *textures) {
	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		crgpu_image_view_destroy(textures->views[n]);
		crgpu_image_destroy(textures->images[n]);
	}
	crgpu_heap_destroy(textures->heap);
	memset(textures, 0, sizeof(*textures));
}

// Records the copy of every texture's pixels from [staging], where texture
// n starts at texture_offsets[n] with rows [row_pitch] apart.
static void record_texture_upload(
    crgpu_command_list cmd,
    const Textures *textures,
    crgpu_buffer staging,
    const uint64_t *texture_offsets,
    uint64_t row_pitch) {
	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		// A placed image's contents are undefined, as a new image's are:
		// UNDEFINED is the honest old layout either way.
		crgpu_command_list_image_barrier(cmd, textures->images[n], CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_TRANSFER_DST);
		crgpu_image_buffer_copy_desc copy_desc = {
		    .buffer_offset       = texture_offsets[n],
		    .buffer_row_length   = (uint32_t) (row_pitch / TEXTURE_PIXEL_SIZE),
		    .buffer_image_height = TEXTURE_HEIGHT,
		    .array_layer_count   = 1,
		    .width               = TEXTURE_WIDTH,
		    .height              = TEXTURE_HEIGHT,
		    .depth               = 1,
		};
		crgpu_command_list_copy_buffer_to_image(cmd, staging, textures->images[n], &copy_desc);
		crgpu_command_list_image_barrier(cmd, textures->images[n], CRGPU_IMAGE_LAYOUT_TRANSFER_DST, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	}
}

// Points each texture's descriptor set at its view.
static void write_texture_sets(crgpu_device device, const Textures *textures, crgpu_descriptor_set *sets, crgpu_sampler sampler) {
	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		crgpu_descriptor_image_info image_info = {
		    .image_view   = textures->views[n],
		    .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY,
		};
		crgpu_write_descriptor_set writes[2] = {
		    {.base = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL}, .dst_set = sets[n], .dst_binding = 0, .descriptor_count = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .image_info = &image_info},
		    {.base = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL}, .dst_set = sets[n], .dst_binding = 1, .descriptor_count = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .sampler = sampler},
		};
		crgpu_device_update_descriptor_sets(device, writes, 2);
	}
}

static void set_title(sample_app *app, const Textures *textures) {
	char title[256];
	if (textures->placed) {
		snprintf(title, sizeof(title), "[Placed] %u textures in one %llu KB heap (%llu B each, %llu B alignment) - Space: committed", TEXTURE_COUNT,
		         (unsigned long long) (heap_size_for(textures->stride * TEXTURE_COUNT) / 1024), (unsigned long long) textures->requirements.size,
		         (unsigned long long) textures->requirements.alignment);
	} else {
		snprintf(title, sizeof(title), "[Committed] %u textures, one device allocation each - Space: placed", TEXTURE_COUNT);
	}
	sample_set_title_detail(app, title);
}

typedef struct SmallResources {
	bool mappable_heaps;
	bool switch_textures;
	Textures textures;
	uint64_t row_pitch;
	uint64_t texture_offsets[TEXTURE_COUNT];
	Vertex quad_vertices[TEXTURE_COUNT * 4];
	crgpu_heap staging_heap; // NULL when the staging buffer is its own allocation
	crgpu_buffer staging;
	crgpu_heap vertex_heap;
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_sampler sampler;
	crgpu_descriptor_set_layout set_layout;
	crgpu_descriptor_pool descriptor_pool;
	crgpu_descriptor_set texture_sets[TEXTURE_COUNT];
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
} SmallResources;

// The quads for an aspect ratio, four vertices each, drawn as a triangle
// strip and laid out as in the original.
static void layout_quads(SmallResources *s, float aspect_ratio) {
	uint32_t index       = 0;
	const float offset_x = 0.15f;
	const float margin_x = offset_x / 10.0f;
	const float start_x  = (GRID_WIDTH / 2.0f) * -(offset_x + margin_x) + margin_x / 2.0f;
	const float offset_y = offset_x * aspect_ratio;
	const float margin_y = offset_y / 10.0f;
	float y              = (GRID_HEIGHT / 2.0f) * (offset_y + margin_y) - margin_y / 2.0f;
	for (uint32_t row = 0; row < GRID_HEIGHT; row++) {
		float x = start_x;
		for (uint32_t column = 0; column < GRID_WIDTH; column++) {
			// Carrottus GPU's clip space is +Y up on every backend, as the
			// original's is: the original's positions as they are.
			s->quad_vertices[index++] = (Vertex) {{x, y - offset_y, 0.0f}, {0.0f, 0.0f}};
			s->quad_vertices[index++] = (Vertex) {{x, y, 0.0f}, {0.0f, 1.0f}};
			s->quad_vertices[index++] = (Vertex) {{x + offset_x, y - offset_y, 0.0f}, {1.0f, 0.0f}};
			s->quad_vertices[index++] = (Vertex) {{x + offset_x, y, 0.0f}, {1.0f, 1.0f}};
			x += offset_x + margin_x;
		}
		y -= offset_y + margin_y;
	}
}

// Writes the quads into the staging buffer's first bytes and records their
// copy into the vertex buffer, from `state_before`.
static bool stage_vertices(SmallResources *s, crgpu_command_list cmd, CRGPU_RESOURCE_STATE state_before) {
	uint8_t *mapped = NULL;
	if (!check(crgpu_buffer_map(s->staging, 0, 0, (void **) &mapped), "crgpu_buffer_map (staging)"))
		return false;
	memcpy(mapped, s->quad_vertices, sizeof(s->quad_vertices));
	const bool flushed = check(crgpu_buffer_flush(s->staging, 0, sizeof(s->quad_vertices)), "crgpu_buffer_flush (staging)");
	crgpu_buffer_unmap(s->staging);
	if (!flushed)
		return false;
	crgpu_buffer_barrier to_copy = {
	    .base = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL}, .buffer = s->vertex_buffer, .state_before = state_before, .state_after = CRGPU_RESOURCE_STATE_COPY_DEST};
	crgpu_command_list_pipeline_barrier(cmd, &to_copy, 1, NULL, 0);
	crgpu_command_list_copy_buffer(cmd, s->staging, s->vertex_buffer, 0, 0, sizeof(s->quad_vertices));
	crgpu_buffer_barrier to_vertex = {.base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
	                                  .buffer       = s->vertex_buffer,
	                                  .state_before = CRGPU_RESOURCE_STATE_COPY_DEST,
	                                  .state_after  = CRGPU_RESOURCE_STATE_VERTEX_BUFFER};
	crgpu_command_list_pipeline_barrier(cmd, &to_vertex, 1, NULL, 0);
	return true;
}

static bool resources_init(sample_app *app, void *user) {
	SmallResources *s         = (SmallResources *) user;
	const crgpu_device device = sample_device(app);

	// Upload heaps where the device has them; buffers otherwise.
	s->mappable_heaps = (sample_device_features(app) & CRGPU_FEATURE_MAPPABLE_HEAPS) != 0;
	printf("Mappable heaps: %s\n", s->mappable_heaps ? "yes" : "no");
	layout_quads(s, (float) sample_width(app) / (float) sample_height(app));

	// The textures, placed to begin with as in the original. They are made
	// before the staging buffer because its layout depends on the row pitch
	// a copy into one of them needs.
	if (!create_textures(device, true, &s->textures))
		return false;
	uint64_t texture_copy_size = 0;
	crgpu_image_get_buffer_copy_size(s->textures.images[0], 0, &s->row_pitch, &texture_copy_size);
	if (s->row_pitch == 0 || texture_copy_size == 0) {
		fprintf(stderr, "crgpu_image_get_buffer_copy_size: the textures' format has no copy layout\n");
		return false;
	}

	// Staging: the vertices first, then each texture at the next offset
	// texture data may start at.
	uint64_t staging_size = sizeof(s->quad_vertices);
	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		s->texture_offsets[n] = align_up(staging_size, TEXTURE_DATA_ALIGNMENT);
		staging_size          = s->texture_offsets[n] + texture_copy_size;
	}

	// The staging buffer, placed in a heap of upload memory where the
	// device has one, and the vertex buffer, placed in a heap of device
	// memory. Each heap is asked what its buffer needs, and sized to fit.
	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = staging_size,
	};
	if (s->mappable_heaps) {
		const crgpu_heap_desc probe_desc = {
		    .base           = {CR_STRUCT_TYPE_GPU_HEAP_DESC, NULL},
		    .memory_kind    = CRGPU_MEMORY_KIND_UPLOAD,
		    .resource_class = CRGPU_HEAP_RESOURCE_CLASS_BUFFERS,
		    .size           = CRGPU_HEAP_SIZE_GRANULARITY,
		};
		crgpu_heap probe = NULL;
		if (!check(crgpu_heap_create(device, &probe_desc, &probe), "crgpu_heap_create (upload probe)"))
			return false;
		crgpu_placement_requirements staging_requirements = {.base = {CR_STRUCT_TYPE_GPU_PLACEMENT_REQUIREMENTS, NULL}};
		const bool probed = check(crgpu_heap_get_buffer_placement_requirements(probe, &staging_desc, &staging_requirements),
		                          "crgpu_heap_get_buffer_placement_requirements (staging)");
		crgpu_heap_destroy(probe);
		if (!probed)
			return false;
		crgpu_heap_desc heap_desc = probe_desc;
		heap_desc.size            = heap_size_for(staging_requirements.size);
		if (!check(crgpu_heap_create(device, &heap_desc, &s->staging_heap), "crgpu_heap_create (upload)") ||
		    !check(crgpu_buffer_create_placed(s->staging_heap, 0, &staging_desc, &s->staging), "crgpu_buffer_create_placed (staging)"))
			return false;
	} else if (!check(crgpu_buffer_create(device, &staging_desc, &s->staging), "crgpu_buffer_create (staging)")) {
		return false;
	}

	// The textures' pixels, written once: random colours, the seed the
	// original's, so they are the same every run.
	{
		uint8_t *mapped = NULL;
		if (!check(crgpu_buffer_map(s->staging, 0, 0, (void **) &mapped), "crgpu_buffer_map (staging)"))
			return false;
		sample_random random = sample_random_make(100, 0);
		uint8_t pixels[TEXTURE_WIDTH * TEXTURE_HEIGHT * TEXTURE_PIXEL_SIZE];
		for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
			generate_texture(&random, pixels);
			for (uint32_t y = 0; y < TEXTURE_HEIGHT; y++)
				memcpy(mapped + s->texture_offsets[n] + y * s->row_pitch, pixels + (size_t) y * TEXTURE_WIDTH * TEXTURE_PIXEL_SIZE,
				       (size_t) TEXTURE_WIDTH * TEXTURE_PIXEL_SIZE);
		}
		const bool flushed = check(crgpu_buffer_flush(s->staging, 0, 0), "crgpu_buffer_flush (staging)");
		crgpu_buffer_unmap(s->staging);
		if (!flushed)
			return false;
	}

	const crgpu_buffer_desc vertex_buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX | CRGPU_BUFFER_USAGE_TRANSFER_DST,
	    .memory_kind = CRGPU_MEMORY_KIND_DEVICE,
	    .size        = sizeof(s->quad_vertices),
	};
	{
		const crgpu_heap_desc heap_desc = {
		    .base           = {CR_STRUCT_TYPE_GPU_HEAP_DESC, NULL},
		    .memory_kind    = CRGPU_MEMORY_KIND_DEVICE,
		    .resource_class = CRGPU_HEAP_RESOURCE_CLASS_BUFFERS,
		    .size           = CRGPU_HEAP_SIZE_GRANULARITY,
		};
		if (!check(crgpu_heap_create(device, &heap_desc, &s->vertex_heap), "crgpu_heap_create (vertices)"))
			return false;
		crgpu_placement_requirements vertex_requirements = {.base = {CR_STRUCT_TYPE_GPU_PLACEMENT_REQUIREMENTS, NULL}};
		if (!check(crgpu_heap_get_buffer_placement_requirements(s->vertex_heap, &vertex_buffer_desc, &vertex_requirements),
		           "crgpu_heap_get_buffer_placement_requirements (vertices)"))
			return false;
		// 6 KB of vertices fits in the smallest heap there is; a caller
		// that didn't know that would size the heap from the answer.
		if (vertex_requirements.size > heap_desc.size) {
			fprintf(stderr, "the vertex buffer needs %llu bytes, more than its heap\n", (unsigned long long) vertex_requirements.size);
			return false;
		}
		if (!check(crgpu_buffer_create_placed(s->vertex_heap, 0, &vertex_buffer_desc, &s->vertex_buffer), "crgpu_buffer_create_placed (vertices)"))
			return false;
	}
	const crgpu_buffer_view_desc vertex_buffer_view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = sizeof(Vertex),
	    .size                      = sizeof(s->quad_vertices),
	};
	if (!check(crgpu_buffer_view_create(s->vertex_buffer, &vertex_buffer_view_desc, &s->vertex_buffer_view), "crgpu_buffer_view_create"))
		return false;

	// The first upload: vertices and textures.
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	const bool staged = stage_vertices(s, cmd, CRGPU_RESOURCE_STATE_COMMON);
	record_texture_upload(cmd, &s->textures, s->staging, s->texture_offsets, s->row_pitch);
	if (!sample_one_time_submit(app, cmd) || !staged)
		return false;

	// The sampler, a descriptor set a texture, the pipeline.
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
	if (!check(crgpu_sampler_create(device, &sampler_desc, &s->sampler), "crgpu_sampler_create"))
		return false;
	const crgpu_descriptor_set_layout_desc set_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	        },
	    .binding_count = 2,
	};
	if (!check(crgpu_descriptor_set_layout_create(device, &set_layout_desc, &s->set_layout), "crgpu_descriptor_set_layout_create"))
		return false;
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base     = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets = TEXTURE_COUNT,
	    .pool_sizes =
	        {
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = TEXTURE_COUNT},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = TEXTURE_COUNT},
	        },
	    .pool_size_count = 2,
	};
	if (!check(crgpu_descriptor_pool_create(device, &pool_desc, &s->descriptor_pool), "crgpu_descriptor_pool_create"))
		return false;
	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->descriptor_pool,
		    .set_layouts = {s->set_layout},
		    .set_count   = 1,
		};
		if (!check(crgpu_descriptor_set_create(device, &set_desc, &s->texture_sets[n]), "crgpu_descriptor_set_create"))
			return false;
	}
	write_texture_sets(device, &s->textures, s->texture_sets, s->sampler);
	set_title(app, &s->textures);

	s->vertex_module   = sample_create_shader_module(app, &heaps_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &heaps_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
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
	    .primitive_topology          = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
	    .cull_mode                   = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw              = true,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->set_layout},
	    .descriptor_set_layout_count = 1,
	};
	return check(crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->pipeline), "crgpu_graphics_pipeline_create");
}

// The quads follow the window's aspect, copied again into the vertex
// buffer; no frame is in flight here.
static bool resources_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	SmallResources *s = (SmallResources *) user;
	layout_quads(s, (float) width / (float) height);
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	const bool staged = stage_vertices(s, cmd, CRGPU_RESOURCE_STATE_VERTEX_BUFFER);
	return sample_one_time_submit(app, cmd) && staged;
}

static void resources_key(sample_app *app, void *user, const SDL_KeyboardEvent *event) {
	(void) app;
	if (event->down && !event->repeat && event->key == SDLK_SPACE)
		((SmallResources *) user)->switch_textures = true;
}

// D3D12SmallResources::OnKeyDown: wait for the GPU, then make the textures
// again the other way. The old ones (and their heap) go first: nothing
// references them once every frame in flight is done.
static bool switch_textures(sample_app *app, SmallResources *s) {
	s->switch_textures = false;
	if (!sample_wait_idle(app))
		return false;
	const bool placed = !s->textures.placed;
	destroy_textures(&s->textures);
	if (!create_textures(sample_device(app), placed, &s->textures))
		return false;
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	record_texture_upload(cmd, &s->textures, s->staging, s->texture_offsets, s->row_pitch);
	if (!sample_one_time_submit(app, cmd))
		return false;
	write_texture_sets(sample_device(app), &s->textures, s->texture_sets, s->sampler);
	set_title(app, &s->textures);
	return true;
}

static bool resources_render(sample_app *app, void *user, sample_frame *frame) {
	SmallResources *s      = (SmallResources *) user;
	crgpu_command_list cmd = frame->cmd;
	if (s->switch_textures && !switch_textures(app, s))
		return false;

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
	crgpu_command_list_bind_graphics_pipeline(cmd, s->pipeline);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->vertex_buffer_view);
	for (uint32_t n = 0; n < TEXTURE_COUNT; n++) {
		crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->pipeline, 0, &s->texture_sets[n], 1);
		crgpu_command_list_draw(cmd, 4, n * 4);
	}
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void resources_destroy(sample_app *app, void *user) {
	(void) app;
	SmallResources *s = (SmallResources *) user;
	// Placed resources before the heaps they are in.
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_descriptor_pool_destroy(s->descriptor_pool);
	crgpu_descriptor_set_layout_destroy(s->set_layout);
	crgpu_sampler_destroy(s->sampler);
	destroy_textures(&s->textures);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
	crgpu_heap_destroy(s->vertex_heap);
	crgpu_buffer_destroy(s->staging);
	crgpu_heap_destroy(s->staging_heap);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the quads follow the aspect.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU SmallResources",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .optional_features  = CRGPU_FEATURE_MAPPABLE_HEAPS,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // The one descriptor pool: a sampled image and a sampler a texture.
	    // The caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = TEXTURE_COUNT,
	    .max_samplers    = TEXTURE_COUNT,
	};
	static const sample_callbacks callbacks = {
	    .init    = resources_init,
	    .resize  = resources_resize,
	    .render  = resources_render,
	    .key     = resources_key,
	    .destroy = resources_destroy,
	};
	static SmallResources state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
