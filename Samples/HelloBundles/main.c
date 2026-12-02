//
// Carrottus GPU port of D3D12HelloWorld/HelloBundles from Microsoft's
// DirectX-Graphics-Samples: HelloBundles's triangle, its draw recorded
// once into a bundle and replayed every frame, over the samples' framework
// - see ../../README.md.
//
// What it shows: a bundle (CRGPU_EXT_BUNDLES): a command list of an
// allocator of CRGPU_COMMAND_LIST_TYPE_BUNDLE, begun with
// crgpu_command_list_begin_bundle, holding the pipeline bind, the vertex
// buffer and the draw, and replayed inside the frame's pass by
// crgpu_command_list_execute_bundle. One bundle serves every frame in
// flight, as the original's one bundle does: executing a bundle never
// changes it, so frames may execute it while the GPU still runs another
// that did (Vulkan records it with SIMULTANEOUS_USE).
//
// Where it differs, by Carrottus GPU's bundle rules (crgpu.h,
// CRGPU_EXT_BUNDLES): a bundle is recorded for one viewport and scissor
// (crgpu_bundle_inheritance_desc), which the frame's list sets too before
// executing it, so it is recorded again when the window is resized; the
// original's bundle inherits them from the list and is recorded once. And
// the bundle binds the pipeline itself, where the original's takes it as
// its initial state (CreateCommandList's pInitialState). CRGPU_EXT_BUNDLES
// is 0 on Metal, which has nothing to record once and replay: the sample
// builds on Vulkan and D3D12.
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

typedef struct HelloBundles {
	crgpu_buffer vertex_buffer;
	crgpu_buffer_view vertex_buffer_view;
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
	crgpu_command_allocator bundle_allocator;
	crgpu_command_list bundle;
} HelloBundles;

static CRGPU_VIEWPORT full_viewport(uint32_t width, uint32_t height) {
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) width, .height = (float) height, .minDepth = 0.0f, .maxDepth = 1.0f};
	return viewport;
}

static CRGPU_SCISSOR_RECT full_scissor(uint32_t width, uint32_t height) {
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) width, .height = (float) height};
	return scissor;
}

// Records the bundle: at init, and again on a resize, since a bundle is
// recorded for one viewport and scissor. Nothing in flight uses it then
// (the framework waits for the GPU before a resize).
static bool record_bundle(sample_app *app, HelloBundles *s, uint32_t width, uint32_t height) {
	CR_RESULT result = CR_SUCCESS;
	if (!s->bundle_allocator) {
		const crgpu_command_allocator_desc allocator_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
		    .type = CRGPU_COMMAND_LIST_TYPE_BUNDLE,
		};
		result = crgpu_command_allocator_create(sample_device(app), &allocator_desc, &s->bundle_allocator);
		if ((result == CR_SUCCESS))
			result = crgpu_command_list_create(s->bundle_allocator, &s->bundle);
		if (CR_FAILED(result)) {
			fprintf(stderr, "the bundle's allocator and list: %s\n", cr_result_str(result));
			return false;
		}
	} else {
		result = crgpu_command_allocator_reset(s->bundle_allocator);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_command_allocator_reset (bundle): %s\n", cr_result_str(result));
			return false;
		}
	}
	const crgpu_bundle_inheritance_desc inheritance = {
	    .base                     = {CR_STRUCT_TYPE_GPU_BUNDLE_INHERITANCE_DESC, NULL},
	    .color_attachment_formats = {sample_back_buffer_format(app)},
	    .color_attachment_count   = 1,
	    .depth_format             = CRGPU_FORMAT_UNKNOWN,
	    .viewport                 = full_viewport(width, height),
	    .scissor_rect             = full_scissor(width, height),
	};
	// The original's bundle: the topology (the pipeline's here), the vertex
	// buffer and the draw.
	crgpu_command_list_begin_bundle(s->bundle, &inheritance);
	crgpu_command_list_bind_graphics_pipeline(s->bundle, s->pipeline);
	crgpu_command_list_set_vertex_buffers(s->bundle, 0, 1, &s->vertex_buffer_view);
	crgpu_command_list_draw(s->bundle, 3, 0);
	crgpu_command_list_end(s->bundle);
	return true;
}

static bool hello_init(sample_app *app, void *user) {
	HelloBundles *s          = (HelloBundles *) user;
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
	return record_bundle(app, s, sample_width(app), sample_height(app));
}

static bool hello_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return record_bundle(app, (HelloBundles *) user, width, height);
}

static bool hello_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	HelloBundles *s       = (HelloBundles *) user;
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
	    .will_execute_bundles   = true,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	// The viewport and scissor the bundle was recorded for, at index 0: a
	// bundle never sets its own.
	const CRGPU_VIEWPORT viewport    = full_viewport(frame->width, frame->height);
	const CRGPU_SCISSOR_RECT scissor = full_scissor(frame->width, frame->height);
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	// "Execute the commands stored in the bundle."
	crgpu_command_list_execute_bundle(cmd, s->bundle);
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void hello_destroy(sample_app *app, void *user) {
	(void) app;
	HelloBundles *s = (HelloBundles *) user;
	crgpu_command_list_destroy(s->bundle);
	crgpu_command_allocator_destroy(s->bundle_allocator);
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_buffer_view_destroy(s->vertex_buffer_view);
	crgpu_buffer_destroy(s->vertex_buffer);
}

int main(int argc, char **argv) {
	// Resizable, as Microsoft's window is: the back buffers follow it, the
	// triangle keeps its place in clip space, and the bundle is recorded
	// again for the new viewport.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU HelloBundles",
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
	    .resize  = hello_resize,
	    .render  = hello_render,
	    .destroy = hello_destroy,
	};
	HelloBundles state;
	memset(&state, 0, sizeof(state));
	return sample_run(&desc, &callbacks, &state, argc, argv);
}
