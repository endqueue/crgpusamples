//
// Carrottus GPU port of D3D12HelloWorld/HelloWindow from Microsoft's
// DirectX-Graphics-Samples: a window cleared to the original's dark blue
// and presented, with nothing drawn, over the samples' framework
// (Framework/: the window, the device, the swap chain, frames in flight) -
// see ../../README.md.
//
// What it shows: the smallest correct frame. The back buffer is moved into
// a colour attachment, cleared by the pass that begins on it, and handed
// back to the swap chain, which the framework presents. D3D12's
// ClearRenderTargetView has no Carrottus GPU call of its own: a clear is a
// pass's load operation (CRGPU_LOAD_OP_CLEAR), as Vulkan's and Metal's are.
//

#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

static bool hello_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	(void) user;
	crgpu_command_list cmd = frame->cmd;

	// "Indicate that the back buffer will be used as a render target": its
	// old contents need not be kept, so from UNDEFINED.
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
	crgpu_command_list_end_rendering(cmd);
	// The framework moves it on to PRESENT_SRC.
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

SAMPLE_ENTRY(HelloWindow) {
	// Resizable, as Microsoft's window is: the back buffers follow it.
	static const sample_desc desc = {
	    .name               = "Carrottus GPU HelloWindow",
	    .width              = WINDOW_WIDTH,
	    .height             = WINDOW_HEIGHT,
	    .resizable          = true,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // No descriptor: the device's budget is the caller's to give, and
	    // this sample has nothing to bind.
	    .max_descriptors = 0,
	    .max_samplers    = 0,
	};
	static const sample_callbacks callbacks = {
	    .render = hello_render,
	};
	return sample_entry_set(sample_entry_out, &desc, &callbacks, NULL);
}
