//
// Carrottus GPU port of D3D12HelloWorld/HelloTexture from Microsoft's
// DirectX-Graphics-Samples. Same unindexed triangle as ../HelloTriangle,
// but the pixel shader samples a generated black and white checkerboard
// instead of interpolating a colour a vertex, over the samples' framework
// (Framework/: the window, the device, the swap chain, frames in flight) -
// see ../../README.md.
//
// What it shows: a texture uploaded once through a staging buffer laid out
// as crgpu_image_get_buffer_copy_size says (D3D12's rows are 256-byte
// aligned, Vulkan's and Metal's are not), its view and a sampler bound
// through a descriptor set.
//
// Three deviations from the original:
// - No static sampler. Carrottus GPU has no equivalent of D3D12's
//   D3D12_STATIC_SAMPLER_DESC or Vulkan's immutable samplers yet (a gap),
//   so this is a crgpu_sampler bound like any descriptor: the same picture
//   for a sampler that never changes, not the same zero-descriptor cost.
// - A SAMPLED_IMAGE and a SAMPLER descriptor instead of one combined image
//   sampler, the split texture2D and sampler idiom DynamicIndexing uses.
//   (Combined image samplers work on every backend since 2026-10-22; the
//   sample may go back to the original's: SAMPLES_TODO.md.)
// - CLAMP_TO_EDGE instead of the original's CLAMP_TO_BORDER with a
//   transparent black border: crgpu_sampler_desc has no border colour (a
//   gap). The triangle's UVs never leave [0, 1], so the picture is the same.
//

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "texture_frag.shader.h"
#include "texture_vert.shader.h"

#define TEXTURE_WIDTH 256
#define TEXTURE_HEIGHT 256

typedef struct Vertex {
	float position[3];
	float uv[2];
} Vertex;

typedef struct HelloTexture {
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_image texture;
	crgpu_image_view texture_view;
	crgpu_sampler sampler;
	crgpu_descriptor_set_layout set_layout;
	crgpu_descriptor_pool descriptor_pool;
	crgpu_descriptor_set texture_set;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
} HelloTexture;

// A black and white checkerboard of 8 by 8 cells, as the original's
// GenerateTextureData. NULL, printed, if there's no memory for it.
static uint8_t *generate_checkerboard_texture(uint32_t width, uint32_t height) {
	const uint32_t pixel_size   = 4;
	const uint32_t row_pitch    = width * pixel_size;
	const uint32_t cell_pitch   = row_pitch >> 3;
	const uint32_t cell_height  = width >> 3;
	const uint32_t texture_size = row_pitch * height;

	uint8_t *data = (uint8_t *) malloc(texture_size);
	if (!data) {
		fprintf(stderr, "No memory for the checkerboard texture\n");
		return NULL;
	}
	for (uint32_t n = 0; n < texture_size; n += pixel_size) {
		const uint32_t x = n % row_pitch;
		const uint32_t y = n / row_pitch;
		const uint32_t i = x / cell_pitch;
		const uint32_t j = y / cell_height;

		const uint8_t value = (i % 2 == j % 2) ? 0x00 : 0xff;
		data[n]             = value;
		data[n + 1]         = value;
		data[n + 2]         = value;
		data[n + 3]         = 0xff;
	}
	return data;
}

// Writes the triangle for an aspect ratio: the original's shape, a quarter
// of the height wide and kept square on screen.
static bool write_vertices(HelloTexture *s, float aspect_ratio) {
	// Carrottus GPU's clip space is +Y up on every backend, as the
	// original's is: its vertices as they are, the apex at the top.
	const Vertex vertices[3] = {
	    {{0.0f, 0.25f * aspect_ratio, 0.0f}, {0.5f, 0.0f}},
	    {{0.25f, -0.25f * aspect_ratio, 0.0f}, {1.0f, 1.0f}},
	    {{-0.25f, -0.25f * aspect_ratio, 0.0f}, {0.0f, 1.0f}},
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

// Uploads `pixels` (tightly packed, width * height * 4 bytes) into the
// R8G8B8A8_UNORM texture through a staging buffer laid out as
// crgpu_image_get_buffer_copy_size reports, rather than assuming tightly
// packed rows.
static bool upload_texture(sample_app *app, HelloTexture *s, const uint8_t *pixels, uint32_t width, uint32_t height) {
	const crgpu_device device         = sample_device(app);
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_SAMPLED | CRGPU_IMAGE_USAGE_TRANSFER_DST,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = CRGPU_FORMAT_R8G8B8A8_UNORM,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .debug_name   = "checkerboard",
	};
	CR_RESULT result = crgpu_image_create(device, &image_desc, &s->texture);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_create: %s\n", cr_result_str(result));
		return false;
	}
	uint64_t row_pitch  = 0;
	uint64_t total_size = 0;
	crgpu_image_get_buffer_copy_size(s->texture, 0, &row_pitch, &total_size);
	if (row_pitch == 0 || total_size == 0) {
		fprintf(stderr, "crgpu_image_get_buffer_copy_size: the texture's format has no copy layout\n");
		return false;
	}
	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = total_size,
	    .debug_name  = "checkerboard staging",
	};
	crgpu_buffer staging = NULL;
	result               = crgpu_buffer_create(device, &staging_desc, &staging);
	uint8_t *mapped      = NULL;
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(staging, 0, 0, (void **) &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the staging buffer: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(staging);
		return false;
	}
	for (uint32_t y = 0; y < height; y++)
		memcpy(mapped + y * row_pitch, pixels + (size_t) y * width * 4, (size_t) width * 4);
	result = crgpu_buffer_flush(staging, 0, 0);
	crgpu_buffer_unmap(staging);
	crgpu_command_list cmd = NULL;
	if (CR_FAILED(result) || !sample_one_time_begin(app, &cmd)) {
		if (CR_FAILED(result))
			fprintf(stderr, "crgpu_buffer_flush (staging): %s\n", cr_result_str(result));
		crgpu_buffer_destroy(staging);
		return false;
	}
	crgpu_command_list_image_barrier(cmd, s->texture, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_TRANSFER_DST);
	const crgpu_image_buffer_copy_desc copy_desc = {
	    .buffer_row_length   = (uint32_t) (row_pitch / 4),
	    .buffer_image_height = height,
	    .array_layer_count   = 1,
	    .width               = width,
	    .height              = height,
	    .depth               = 1,
	};
	result = crgpu_command_list_copy_buffer_to_image(cmd, staging, s->texture, &copy_desc);
	if (CR_FAILED(result))
		fprintf(stderr, "crgpu_command_list_copy_buffer_to_image: %s\n", cr_result_str(result));
	crgpu_command_list_image_barrier(cmd, s->texture, CRGPU_IMAGE_LAYOUT_TRANSFER_DST, CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY);
	// The staging buffer lives until the GPU has finished the copy: the
	// submission waits for it.
	const bool submitted = sample_one_time_submit(app, cmd);
	crgpu_buffer_destroy(staging);
	return submitted && (result == CR_SUCCESS);
}

static bool hello_init(sample_app *app, void *user) {
	HelloTexture *s           = (HelloTexture *) user;
	const crgpu_device device = sample_device(app);

	// The triangle, UPLOAD memory written again when the aspect changes.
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

	uint8_t *checkerboard = generate_checkerboard_texture(TEXTURE_WIDTH, TEXTURE_HEIGHT);
	if (!checkerboard)
		return false;
	const bool uploaded = upload_texture(app, s, checkerboard, TEXTURE_WIDTH, TEXTURE_HEIGHT);
	free(checkerboard);
	if (!uploaded)
		return false;

	const crgpu_image_view_desc texture_view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = s->texture,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = 1 /* COLOR */, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	result = crgpu_image_view_create(s->texture, &texture_view_desc, &s->texture_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_view_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_sampler_desc sampler_desc = {
	    .base           = {CR_STRUCT_TYPE_GPU_SAMPLER_DESC, NULL},
	    .mag_filter     = CRGPU_FILTER_NEAREST,
	    .min_filter     = CRGPU_FILTER_NEAREST,
	    .mipmap_filter  = CRGPU_FILTER_NEAREST,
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

	// The texture at binding 0 and its sampler at binding 1, read by the
	// fragment stage only. Written once: nothing in it changes a frame, so
	// one set serves every frame in flight.
	const crgpu_descriptor_set_layout_desc set_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_FRAGMENT},
	        },
	    .binding_count = 2,
	};
	result = crgpu_descriptor_set_layout_create(device, &set_layout_desc, &s->set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base     = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets = 1,
	    .pool_sizes =
	        {
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .count = 1},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_SAMPLER, .count = 1},
	        },
	    .pool_size_count = 2,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->descriptor_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_set_desc set_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
	    .pool        = s->descriptor_pool,
	    .set_layouts = {s->set_layout},
	    .set_count   = 1,
	};
	result = crgpu_descriptor_set_create(device, &set_desc, &s->texture_set);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_create: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_image_info texture_image_info = {
	    .image_view   = s->texture_view,
	    .image_layout = CRGPU_IMAGE_LAYOUT_SHADER_READ_ONLY,
	};
	const crgpu_write_descriptor_set texture_writes[2] = {
	    {
	        .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	        .dst_set          = s->texture_set,
	        .dst_binding      = 0,
	        .descriptor_count = 1,
	        .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
	        .image_info       = &texture_image_info,
	    },
	    {
	        .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	        .dst_set          = s->texture_set,
	        .dst_binding      = 1,
	        .descriptor_count = 1,
	        .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_SAMPLER,
	        .sampler          = s->sampler,
	    },
	};
	crgpu_device_update_descriptor_sets(device, texture_writes, 2);

	s->vertex_module   = sample_create_shader_module(app, &texture_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &texture_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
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
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->set_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// The triangle follows the window's aspect; no frame is in flight here.
static bool hello_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	(void) app;
	return write_vertices((HelloTexture *) user, (float) width / (float) height);
}

static bool hello_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	HelloTexture *s        = (HelloTexture *) user;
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
	                .clear_color = {0.0f, 0.2f, 0.4f, 1.0f},
	            },
	        },
	    .color_attachment_count = 1,
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->pipeline, 0, &s->texture_set, 1);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &s->vertex_buffer_view);
	crgpu_command_list_draw(cmd, 3, 0);
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void hello_destroy(sample_app *app, void *user) {
	(void) app;
	HelloTexture *s = (HelloTexture *) user;
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_descriptor_pool_destroy(s->descriptor_pool);
	crgpu_descriptor_set_layout_destroy(s->set_layout);
	crgpu_sampler_destroy(s->sampler);
	crgpu_image_view_destroy(s->texture_view);
	crgpu_image_destroy(s->texture);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the back buffers follow it, and
	// the triangle keeps its shape (hello_resize).
	static const sample_desc desc = {
	    .name               = "Carrottus GPU HelloTexture",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	};
	static const sample_callbacks callbacks = {
	    .init    = hello_init,
	    .resize  = hello_resize,
	    .render  = hello_render,
	    .destroy = hello_destroy,
	};
	HelloTexture state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
