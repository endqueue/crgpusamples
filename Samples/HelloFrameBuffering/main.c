//
// Carrottus GPU port of D3D12HelloWorld/HelloFrameBuffering from
// Microsoft's DirectX-Graphics-Samples: HelloTriangle's triangle with
// frames in flight, over the samples' framework - see ../../README.md.
//
// What it shows: the CPU recording one frame while the GPU still runs the
// one before. Microsoft's sample keeps a command allocator and a fence
// value a frame (FrameCount, 2) and, in MoveToNextFrame, waits only until
// the frame whose allocator it is about to reuse is done. Here that loop is
// the framework's, because every sample in this repository keeps frames in
// flight (Framework/sample_framework.c: wait_slot and render_frame): a
// command allocator and list a frame slot, one crgpu_fence signalled to a
// higher value by each submission (crgpu_submit_desc::signal_fence_value),
// and crgpu_fence_wait for the value the slot's last submission signalled
// before crgpu_command_allocator_reset. --frames-in-flight 1 is
// HelloTriangle's wait for each frame in Microsoft's original; 2 is this
// sample's FrameCount; 3 one more. The rule a frame slot sets for the
// sample's own resources: a frame rewrites only what is indexed by
// sample_frame::index, since the GPU may still read the other slots'. This
// triangle rewrites nothing, so its resources are shared by every slot, as
// the original's are.
//

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "triangle_frag.shader.h"
#include "triangle_vert.shader.h"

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

typedef struct HelloFrameBuffering {
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
} HelloFrameBuffering;

static bool hello_init(sample_app *app, void *user) {
	HelloFrameBuffering *s          = (HelloFrameBuffering *) user;
	const crgpu_device device = sample_device(app);

	// One hardcoded triangle, UPLOAD memory written once - the D3D12
	// sample's "just enough to draw a triangle" scope. Carrottus GPU's clip
	// space is +Y up on every backend: the apex is at the top.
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

	s->vertex_module   = sample_create_shader_module(app, &triangle_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &triangle_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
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
	    .vertex_attribute_count   = 2,
	    .vertex_bindings          = {{.binding = 0, .stride = sizeof(Vertex), .per_instance = false}},
	    .vertex_binding_count     = 1,
	    .primitive_topology       = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw           = true,
	    .color_attachment_formats = {sample_back_buffer_format(app)},
	    .color_attachment_count   = 1,
	    .depth_format             = CRGPU_FORMAT_UNKNOWN,
	};
	result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool hello_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	HelloFrameBuffering *s       = (HelloFrameBuffering *) user;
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
	HelloFrameBuffering *s = (HelloFrameBuffering *) user;
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the back buffers follow it, and
	// the triangle keeps its place in clip space.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU HelloFrameBuffering",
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
	    .render  = hello_render,
	    .destroy = hello_destroy,
	};
	HelloFrameBuffering state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
