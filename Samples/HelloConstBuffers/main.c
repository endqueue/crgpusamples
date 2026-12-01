//
// Carrottus GPU port of D3D12HelloWorld/HelloConstBuffers from Microsoft's
// DirectX-Graphics-Samples. Same triangle as ../HelloTriangle, but the
// vertex shader offsets it by a value read from a uniform buffer bound
// through a crgpu_descriptor_set, over the samples' framework (Framework/:
// the window, the device, the swap chain, frames in flight) - see
// ../../README.md.
//
// What it shows: a uniform buffer rewritten every frame. With frames in
// flight the GPU may still be reading last frame's while this one is
// written, so there is one buffer, and one descriptor set naming it, a
// frame slot (Microsoft's original keeps one buffer and waits for the GPU
// every frame instead).
//

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "scene_frag.shader.h"
#include "scene_vert.shader.h"

// The window's size, and the aspect the original's vertices are scaled by
// (its m_aspectRatio, taken once at start: the triangle stretches with a
// resized window, as there).
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720
#define ASPECT_RATIO  ((float) WINDOW_WIDTH / (float) WINDOW_HEIGHT)

typedef struct Vertex {
	float position[2];
	float color[3];
} Vertex;

// Matches shaders/scene_vert.slang's SceneConstantBuffer exactly (a single
// float4 needs no padding; the D3D12 original's 256-byte size is D3D12's
// constant buffer alignment, not Vulkan's or Metal's).
typedef struct SceneConstantBuffer {
	float offset[4];
} SceneConstantBuffer;

typedef struct HelloConstBuffers {
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	sample_per_frame_buffer scene_buffers;
	crgpu_descriptor_set_layout set_layout;
	crgpu_descriptor_pool descriptor_pool;
	crgpu_descriptor_set scene_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
	SceneConstantBuffer scene;
} HelloConstBuffers;

static bool hello_init(sample_app *app, void *user) {
	HelloConstBuffers *s      = (HelloConstBuffers *) user;
	const crgpu_device device = sample_device(app);

	// One hardcoded triangle, UPLOAD memory written once, as HelloTriangle.
	// Carrottus GPU's clip space is +Y up on every backend: the apex is at
	// the top.
	static const Vertex vertices[3] = {
	    {{0.0f, 0.25f * ASPECT_RATIO}, {1.0f, 0.0f, 0.0f}},
	    {{0.25f, -0.25f * ASPECT_RATIO}, {0.0f, 1.0f, 0.0f}},
	    {{-0.25f, -0.25f * ASPECT_RATIO}, {0.0f, 0.0f, 1.0f}},
	};
	const crgpu_buffer_desc vertex_buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_VERTEX,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = sizeof(vertices),
	    .debug_name  = "triangle vertices",
	};
	CR_RESULT result = crgpu_buffer_create(device, &vertex_buffer_desc, &s->vertex_buffer);
	void *mapped     = NULL;
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(s->vertex_buffer, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the vertex buffer: %s\n", cr_result_str(result));
		return false;
	}
	memcpy(mapped, vertices, sizeof(vertices));
	result = crgpu_buffer_flush(s->vertex_buffer, 0, 0);
	crgpu_buffer_unmap(s->vertex_buffer);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_flush: %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_buffer_view_desc vertex_buffer_view_desc = {
	    .base                      = {CR_STRUCT_TYPE_GPU_BUFFER_VIEW_DESC, NULL},
	    .parent_buffer             = s->vertex_buffer,
	    .offset_from_parent_buffer = 0,
	    .stride                    = sizeof(Vertex),
	    .size                      = sizeof(vertices),
	};
	result = crgpu_buffer_view_create(s->vertex_buffer, &vertex_buffer_view_desc, &s->vertex_buffer_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_view_create: %s\n", cr_result_str(result));
		return false;
	}

	// The scene's uniform buffer, one a frame slot, each kept mapped for its
	// life (the original maps its one buffer once and never unmaps it).
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, sizeof(SceneConstantBuffer), "scene constants", &s->scene_buffers))
		return false;

	// One uniform buffer at binding 0, read by the vertex stage only.
	const crgpu_descriptor_set_layout_desc set_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX},
	        },
	    .binding_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &set_layout_desc, &s->set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create: %s\n", cr_result_str(result));
		return false;
	}
	const uint32_t frames                    = sample_frames_in_flight(app);
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = frames,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = frames}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->descriptor_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create: %s\n", cr_result_str(result));
		return false;
	}
	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->descriptor_pool,
		    .set_layouts = {s->set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->scene_sets[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create: %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info buffer_info = {
		    .buffer = s->scene_buffers.buffers[i],
		    .offset = 0,
		    .range  = sizeof(SceneConstantBuffer),
		};
		const crgpu_write_descriptor_set write = {
		    .base              = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
		    .dst_set           = s->scene_sets[i],
		    .dst_binding       = 0,
		    .dst_array_element = 0,
		    .descriptor_count  = 1,
		    .descriptor_type   = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		    .buffer_info       = &buffer_info,
		};
		crgpu_device_update_descriptor_sets(device, &write, 1);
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
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32_FLOAT, .offset = offsetof(Vertex, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32_FLOAT, .offset = offsetof(Vertex, color)},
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

static void hello_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	(void) delta;
	HelloConstBuffers *s = (HelloConstBuffers *) user;
	// The original's step: a fixed distance a frame, not a speed, wrapping
	// round when the triangle leaves the window.
	const float translation_speed = 0.005f;
	const float offset_bounds     = 1.25f;
	s->scene.offset[0] += translation_speed;
	if (s->scene.offset[0] > offset_bounds)
		s->scene.offset[0] = -offset_bounds;
}

static bool hello_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	HelloConstBuffers *s   = (HelloConstBuffers *) user;
	crgpu_command_list cmd = frame->cmd;

	// This frame slot's buffer: the GPU has finished the frame that read it.
	sample_per_frame_buffer_write(&s->scene_buffers, frame, 0, &s->scene, sizeof(s->scene));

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
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->pipeline, 0, &s->scene_sets[frame->index], 1);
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
	HelloConstBuffers *s = (HelloConstBuffers *) user;
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	// The sets go with their pool.
	crgpu_descriptor_pool_destroy(s->descriptor_pool);
	crgpu_descriptor_set_layout_destroy(s->set_layout);
	sample_per_frame_buffer_destroy(&s->scene_buffers);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the back buffers follow it, and
	// the triangle keeps its place in clip space.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU HelloConstBuffers",
	    .width              = WINDOW_WIDTH,
	    .height             = WINDOW_HEIGHT,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	};
	static const sample_callbacks callbacks = {
	    .init    = hello_init,
	    .update  = hello_update,
	    .render  = hello_render,
	    .destroy = hello_destroy,
	};
	HelloConstBuffers state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
