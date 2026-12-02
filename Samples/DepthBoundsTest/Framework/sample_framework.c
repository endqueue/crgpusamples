//
// The samples' framework: see sample_framework.h. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_framework.h"

#include <crgpu_sdl3.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_capture.h"
#include "sample_png.h"

// --frames' largest value: about 190 days at 60 frames a second.
#define SAMPLE_MAX_FRAMES 1000000000ul
// --window's largest side.
#define SAMPLE_MAX_WINDOW_SIDE 16384ul
// The keyboard a scripted key names (sample_push_scripted_key): SDL numbers
// real keyboards from 1 upwards, one each, so no keyboard has this id.
#define SAMPLE_SCRIPTED_KEYBOARD ((SDL_KeyboardID) 0x5C819EDu)

struct sample_app {
	const sample_desc *desc;
	const sample_callbacks *callbacks;
	void *user;

	// The arguments.
	uint32_t device_index; // UINT32_MAX: the first adapter with every feature
	uint64_t frame_limit;  // 0: until the window is closed
	const char *capture_path;
	const char *capture_selftest_path;
	bool resize_test;
	uint32_t frames_in_flight;
	uint32_t window_width;
	uint32_t window_height;
	CRGPU_PRESENT_SCALING present_scaling;
	bool scaling_given;

	// Back buffers that stay desc->width by desc->height whatever the window
	// (a sample whose original is fixed size, or --scaling given), shown by
	// the compositor through present_scaling.
	bool fixed_back_buffers;

	SDL_Window *window;
	crgpu_instance instance;
	crgpu_adapter adapter;
	CRGPU_ADAPTER_PROPERTIES adapter_properties;
	CRGPU_SHADER_FORMAT shader_format;
	CRGPU_FEATURES device_features;
	crgpu_device device;
	crgpu_command_queue direct_queue;
	crgpu_surface surface;
	crgpu_swap_chain swap_chain;
	uint32_t width;
	uint32_t height;
	// The size a swap chain was last asked for: what a capture must be.
	uint32_t requested_width;
	uint32_t requested_height;

	// sample_one_time_begin's allocator and list, between it and
	// sample_one_time_submit.
	crgpu_command_allocator one_time_allocator;
	crgpu_command_list one_time_list;

	// Frames in flight: a slot's allocator and list are reused only once the
	// fence has reached the value its last submission signals.
	crgpu_command_allocator allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list lists[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	uint64_t slot_values[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_fence fence;
	uint64_t fence_value; // the last value a submission was asked to signal
	uint64_t frame_number;

	// The window's state, from its events.
	bool minimized;
	bool hidden;
	bool occluded;
	bool size_changed;
	bool quit;
	bool fullscreen;
	uint64_t hidden_since_ns; // 0: visible

	// The step timer.
	uint64_t start_ns;
	uint64_t last_ns;
	uint64_t fps_window_start_ns;
	uint32_t fps_frames;
	uint32_t fps;
	char title_detail[128];
};

// ---------------------------------------------------------------------------
// Arguments
// ---------------------------------------------------------------------------

static void print_usage(const sample_desc *desc, const char *program) {
	fprintf(stderr,
	        "usage: %s [options]\n"
	        "  --device N              the Nth adapter crgpu_adapter_enumerate lists (default: the first with\n"
	        "                          every feature the sample needs)\n"
	        "  --frames N              render N frames, then exit (1 to %lu); time steps by 1/60 s a frame and\n"
	        "                          input is ignored\n"
	        "  --capture PATH          with --frames: write the last frame's back buffer to PATH as a PNG\n"
	        "  --frames-in-flight N    frames the CPU may record ahead of the GPU, 1 to %d (default 2)\n"
	        "  --window WxH            the window's size in pixels, each side 1 to %lu\n"
	        "  --scaling MODE          one-to-one, stretch or aspect-fit: keep the back buffers at the\n"
	        "                          sample's size and let the compositor show them in the window so\n"
	        "  --resize-test           resize the window through a series of sizes, checking the swap chain\n"
	        "                          follows each, then minimise and restore it, and exit\n"
	        "  --capture-selftest PATH write a known pattern through the GPU and the capture to PATH, check it\n"
	        "                          and exit\n"
	        "%s",
	        program, SAMPLE_MAX_FRAMES, SAMPLE_MAX_FRAMES_IN_FLIGHT, SAMPLE_MAX_WINDOW_SIDE, desc->usage ? desc->usage : "");
}

// A whole decimal number in [min, max], or false with a message.
static bool parse_number(const char *option, const char *text, unsigned long min, unsigned long max, unsigned long *out) {
	if (!text || text[0] < '0' || text[0] > '9') {
		fprintf(stderr, "%s %s: a whole number from %lu to %lu\n", option, text ? text : "(missing)", min, max);
		return false;
	}
	errno            = 0;
	char *end        = NULL;
	unsigned long value = strtoul(text, &end, 10);
	if (errno != 0 || !end || *end != '\0' || value < min || value > max) {
		fprintf(stderr, "%s %s: a whole number from %lu to %lu\n", option, text, min, max);
		return false;
	}
	*out = value;
	return true;
}

// "WxH", each side in [1, SAMPLE_MAX_WINDOW_SIDE].
static bool parse_size(const char *option, const char *text, uint32_t *out_width, uint32_t *out_height) {
	const char *x = text ? strchr(text, 'x') : NULL;
	if (!x || x == text || (size_t) (x - text) >= 16) {
		fprintf(stderr, "%s %s: WxH, each side 1 to %lu\n", option, text ? text : "(missing)", SAMPLE_MAX_WINDOW_SIDE);
		return false;
	}
	char width_text[16];
	memcpy(width_text, text, (size_t) (x - text));
	width_text[x - text] = '\0';
	unsigned long width  = 0;
	unsigned long height = 0;
	if (!parse_number(option, width_text, 1, SAMPLE_MAX_WINDOW_SIDE, &width) || !parse_number(option, x + 1, 1, SAMPLE_MAX_WINDOW_SIDE, &height))
		return false;
	*out_width  = (uint32_t) width;
	*out_height = (uint32_t) height;
	return true;
}

// SAMPLE_EXIT_SUCCESS, or SAMPLE_EXIT_USAGE with the reason printed.
static int parse_arguments(sample_app *app, int argc, char **argv) {
	for (int i = 1; i < argc; ++i) {
		const char *arg   = argv[i];
		const char *value = i + 1 < argc ? argv[i + 1] : NULL;
		unsigned long number = 0;
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
			print_usage(app->desc, argv[0]);
			return SAMPLE_EXIT_USAGE;
		} else if (strcmp(arg, "--device") == 0) {
			if (!parse_number(arg, value, 0, 63, &number))
				return SAMPLE_EXIT_USAGE;
			app->device_index = (uint32_t) number;
			++i;
		} else if (strcmp(arg, "--frames") == 0) {
			if (!parse_number(arg, value, 1, SAMPLE_MAX_FRAMES, &number))
				return SAMPLE_EXIT_USAGE;
			app->frame_limit = number;
			++i;
		} else if (strcmp(arg, "--frames-in-flight") == 0) {
			if (!parse_number(arg, value, 1, SAMPLE_MAX_FRAMES_IN_FLIGHT, &number))
				return SAMPLE_EXIT_USAGE;
			app->frames_in_flight = (uint32_t) number;
			++i;
		} else if (strcmp(arg, "--capture") == 0 || strcmp(arg, "--capture-selftest") == 0) {
			if (!value || value[0] == '\0') {
				fprintf(stderr, "%s: a path\n", arg);
				return SAMPLE_EXIT_USAGE;
			}
			if (strcmp(arg, "--capture") == 0)
				app->capture_path = value;
			else
				app->capture_selftest_path = value;
			++i;
		} else if (strcmp(arg, "--window") == 0) {
			if (!parse_size(arg, value, &app->window_width, &app->window_height))
				return SAMPLE_EXIT_USAGE;
			++i;
		} else if (strcmp(arg, "--scaling") == 0) {
			if (value && strcmp(value, "one-to-one") == 0)
				app->present_scaling = CRGPU_PRESENT_SCALING_ONE_TO_ONE;
			else if (value && strcmp(value, "stretch") == 0)
				app->present_scaling = CRGPU_PRESENT_SCALING_STRETCH;
			else if (value && strcmp(value, "aspect-fit") == 0)
				app->present_scaling = CRGPU_PRESENT_SCALING_ASPECT_FIT;
			else {
				fprintf(stderr, "--scaling %s: one-to-one, stretch or aspect-fit\n", value ? value : "(missing)");
				return SAMPLE_EXIT_USAGE;
			}
			app->scaling_given = true;
			++i;
		} else if (strcmp(arg, "--resize-test") == 0) {
			app->resize_test = true;
		} else if (app->callbacks->parse_argument && app->callbacks->parse_argument(app->user, argc, argv, &i)) {
			continue;
		} else {
			fprintf(stderr, "%s: not an argument this sample takes\n", arg);
			print_usage(app->desc, argv[0]);
			return SAMPLE_EXIT_USAGE;
		}
	}
	if (app->capture_path && app->frame_limit == 0 && !app->resize_test) {
		fprintf(stderr, "--capture needs --frames N: the last frame is the one captured\n");
		return SAMPLE_EXIT_USAGE;
	}
	if (app->resize_test && (!app->desc->resizable || app->scaling_given)) {
		fprintf(stderr, "--resize-test: this run's back buffers don't follow the window (a fixed-size sample, or --scaling)\n");
		return SAMPLE_EXIT_USAGE;
	}
	if (app->resize_test && app->frame_limit != 0) {
		fprintf(stderr, "--resize-test renders its own frames: no --frames\n");
		return SAMPLE_EXIT_USAGE;
	}
	return SAMPLE_EXIT_SUCCESS;
}

// ---------------------------------------------------------------------------
// Accessors
// ---------------------------------------------------------------------------

crgpu_instance sample_instance(const sample_app *app) { return app->instance; }
crgpu_adapter sample_adapter(const sample_app *app) { return app->adapter; }
crgpu_device sample_device(const sample_app *app) { return app->device; }
crgpu_command_queue sample_direct_queue(const sample_app *app) { return app->direct_queue; }
crgpu_fence sample_frame_fence(const sample_app *app) { return app->fence; }
const CRGPU_ADAPTER_PROPERTIES *sample_adapter_properties(const sample_app *app) { return &app->adapter_properties; }
CRGPU_SHADER_FORMAT sample_shader_format(const sample_app *app) { return app->shader_format; }
CRGPU_FEATURES sample_device_features(const sample_app *app) { return app->device_features; }
SDL_Window *sample_window(const sample_app *app) { return app->window; }
CRGPU_FORMAT sample_back_buffer_format(const sample_app *app) { return app->desc->back_buffer_format; }
uint32_t sample_width(const sample_app *app) { return app->width; }
uint32_t sample_height(const sample_app *app) { return app->height; }
uint32_t sample_frames_in_flight(const sample_app *app) { return app->frames_in_flight; }
bool sample_is_deterministic(const sample_app *app) { return app->frame_limit != 0 || app->capture_path || app->resize_test; }

void sample_set_title_detail(sample_app *app, const char *detail) {
	if (!detail)
		app->title_detail[0] = '\0';
	else
		snprintf(app->title_detail, sizeof(app->title_detail), "%s", detail);
}

void sample_toggle_fullscreen(sample_app *app) {
	// Borderless fullscreen: SDL's desktop mode (a NULL display mode), which
	// keeps the desktop's resolution. Exclusive fullscreen is DXGI's alone.
	app->fullscreen = !app->fullscreen;
	if (!SDL_SetWindowFullscreen(app->window, app->fullscreen)) {
		fprintf(stderr, "SDL_SetWindowFullscreen failed: %s\n", SDL_GetError());
		return;
	}
	// A deterministic run's next frames are drawn at the size the toggle
	// gives, not at whichever size the compositor reached by then.
	if (sample_is_deterministic(app) && !SDL_SyncWindow(app->window))
		fprintf(stderr, "SDL_SyncWindow timed out after the fullscreen toggle\n");
}

bool sample_push_scripted_key(sample_app *app, SDL_Keycode key, SDL_Keymod mod) {
	for (int down = 1; down >= 0; --down) {
		SDL_Event event;
		memset(&event, 0, sizeof(event));
		event.type          = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		event.key.timestamp = SDL_GetTicksNS();
		event.key.windowID  = SDL_GetWindowID(app->window);
		event.key.which     = SAMPLE_SCRIPTED_KEYBOARD;
		event.key.scancode  = SDL_GetScancodeFromKey(key, NULL);
		event.key.key       = key;
		event.key.mod       = mod;
		event.key.down      = down != 0;
		event.key.repeat    = false;
		if (!SDL_PushEvent(&event)) {
			fprintf(stderr, "SDL_PushEvent (a scripted key) failed: %s\n", SDL_GetError());
			return false;
		}
	}
	return true;
}

crgpu_shader_module sample_create_shader_module(sample_app *app, const sample_shader *shader, CRGPU_SHADER_STAGE stage, uint32_t workgroup_x,
                                                uint32_t workgroup_y, uint32_t workgroup_z) {
	return sample_shader_create_module(app->device, app->shader_format, shader, stage, workgroup_x, workgroup_y, workgroup_z);
}

// ---------------------------------------------------------------------------
// Frames in flight
// ---------------------------------------------------------------------------

bool sample_wait_idle(sample_app *app) {
	if (!app->fence || app->fence_value == 0)
		return true;
	crgpu_fence fences[1]  = {app->fence};
	const uint64_t values[1] = {app->fence_value};
	CR_RESULT result         = crgpu_fence_wait(app->device, fences, values, 1, true, UINT64_MAX);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_fence_wait failed: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool wait_slot(sample_app *app, uint32_t slot) {
	if (app->slot_values[slot] == 0)
		return true;
	crgpu_fence fences[1]  = {app->fence};
	const uint64_t values[1] = {app->slot_values[slot]};
	CR_RESULT result         = crgpu_fence_wait(app->device, fences, values, 1, true, UINT64_MAX);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_fence_wait failed for frame slot %u: %s\n", slot, cr_result_str(result));
		return false;
	}
	return true;
}

bool sample_per_frame_buffer_create(sample_app *app, CRGPU_BUFFER_USAGE usage, uint64_t size, const char *debug_name,
                                    sample_per_frame_buffer *out_buffer) {
	memset(out_buffer, 0, sizeof(*out_buffer));
	out_buffer->size  = size;
	out_buffer->count = app->frames_in_flight;
	for (uint32_t i = 0; i < app->frames_in_flight; ++i) {
		const crgpu_buffer_desc desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
		    .usage       = usage,
		    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
		    .size        = size,
		    .debug_name  = debug_name,
		};
		CR_RESULT result = crgpu_buffer_create(app->device, &desc, &out_buffer->buffers[i]);
		if ((result == CR_SUCCESS))
			result = crgpu_buffer_map(out_buffer->buffers[i], 0, 0, &out_buffer->mapped[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "%s: a per-frame buffer of %llu bytes: %s\n", debug_name ? debug_name : "buffer", (unsigned long long) size,
			        cr_result_str(result));
			sample_per_frame_buffer_destroy(out_buffer);
			return false;
		}
	}
	return true;
}

void sample_per_frame_buffer_write(sample_per_frame_buffer *buffer, const sample_frame *frame, uint64_t offset, const void *data,
                                   uint64_t size) {
	if (offset > buffer->size || size > buffer->size - offset) {
		fprintf(stderr, "sample_per_frame_buffer_write: %llu bytes at %llu past a %llu-byte buffer\n", (unsigned long long) size,
		        (unsigned long long) offset, (unsigned long long) buffer->size);
		return;
	}
	memcpy((uint8_t *) buffer->mapped[frame->index] + offset, data, (size_t) size);
	crgpu_buffer_flush(buffer->buffers[frame->index], offset, size);
}

crgpu_buffer sample_per_frame_buffer_get(const sample_per_frame_buffer *buffer, const sample_frame *frame) {
	return buffer->buffers[frame->index];
}

void sample_per_frame_buffer_destroy(sample_per_frame_buffer *buffer) {
	for (uint32_t i = 0; i < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++i) {
		if (buffer->mapped[i])
			crgpu_buffer_unmap(buffer->buffers[i]);
		crgpu_buffer_destroy(buffer->buffers[i]);
	}
	memset(buffer, 0, sizeof(*buffer));
}

// ---------------------------------------------------------------------------
// Work done once
// ---------------------------------------------------------------------------

static void destroy_one_time(sample_app *app) {
	crgpu_command_list_destroy(app->one_time_list);
	crgpu_command_allocator_destroy(app->one_time_allocator);
	app->one_time_list      = NULL;
	app->one_time_allocator = NULL;
}

bool sample_one_time_begin(sample_app *app, crgpu_command_list *out_cmd) {
	*out_cmd = NULL;
	if (app->one_time_list) {
		fprintf(stderr, "sample_one_time_begin: one is already open\n");
		return false;
	}
	const crgpu_command_allocator_desc allocator_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
	    .type = CRGPU_COMMAND_LIST_TYPE_DIRECT,
	};
	CR_RESULT result = crgpu_command_allocator_create(app->device, &allocator_desc, &app->one_time_allocator);
	if ((result == CR_SUCCESS))
		result = crgpu_command_list_create(app->one_time_allocator, &app->one_time_list);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the one-time command list: %s\n", cr_result_str(result));
		destroy_one_time(app);
		return false;
	}
	crgpu_command_list_begin(app->one_time_list);
	*out_cmd = app->one_time_list;
	return true;
}

bool sample_one_time_submit(sample_app *app, crgpu_command_list cmd) {
	if (!cmd || cmd != app->one_time_list) {
		fprintf(stderr, "sample_one_time_submit: not the list sample_one_time_begin opened\n");
		return false;
	}
	crgpu_command_list_end(cmd);
	const CR_RESULT result = crgpu_command_queue_submit_lists(app->direct_queue, &cmd, 1);
	if ((result == CR_SUCCESS))
		crgpu_command_queue_wait_idle(app->direct_queue);
	else
		fprintf(stderr, "the one-time command list's submission: %s\n", cr_result_str(result));
	destroy_one_time(app);
	return (result == CR_SUCCESS);
}

// ---------------------------------------------------------------------------
// The swap chain
// ---------------------------------------------------------------------------

static bool create_swap_chain(sample_app *app) {
	uint32_t width  = app->desc->width;
	uint32_t height = app->desc->height;
	if (!app->fixed_back_buffers) {
		int pixel_width  = 0;
		int pixel_height = 0;
		if (!SDL_GetWindowSizeInPixels(app->window, &pixel_width, &pixel_height)) {
			fprintf(stderr, "SDL_GetWindowSizeInPixels failed: %s\n", SDL_GetError());
			return false;
		}
		width  = (uint32_t) pixel_width;
		height = (uint32_t) pixel_height;
	}
	app->requested_width  = width;
	app->requested_height = height;

	// Under --frames or --capture, MAILBOX: the same pixels, without FIFO's
	// pacing on the compositor, which may stall a window that isn't shown.
	// Metal takes one drawable at a time and no MAILBOX
	// (crgpu_swap_chain_create's refusal), so FIFO and one buffer there.
#if CRGPU_COMPILE_METAL_API
	const uint32_t buffer_count            = 1;
	const CRGPU_PRESENT_MODE present_mode = CRGPU_PRESENT_MODE_FIFO;
#else
	const uint32_t buffer_count            = 3;
	const CRGPU_PRESENT_MODE present_mode = sample_is_deterministic(app) ? CRGPU_PRESENT_MODE_MAILBOX : CRGPU_PRESENT_MODE_FIFO;
#endif
	CRGPU_IMAGE_USAGE usage = app->desc->back_buffer_usage;
	if (app->capture_path)
		usage |= CRGPU_IMAGE_USAGE_TRANSFER_SRC;
	const crgpu_swap_chain_desc desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_SWAP_CHAIN_DESC, NULL},
	    .surface         = app->surface,
	    .queue           = app->direct_queue,
	    .width           = width,
	    .height          = height,
	    .buffer_count    = buffer_count,
	    .format          = app->desc->back_buffer_format,
	    .present_mode    = present_mode,
	    .present_scaling = app->present_scaling,
	    .fullscreen_mode = CRGPU_FULLSCREEN_MODE_WINDOWED,
	    .usage           = usage,
	};
	CR_RESULT result = crgpu_swap_chain_create(app->device, &desc, &app->swap_chain);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_swap_chain_create failed (%ux%u): %s\n", width, height, cr_result_str(result));
		return false;
	}
	// The back buffers' real size, which is what is drawn: on Vulkan a
	// surface may fix its own.
	crgpu_swap_chain_desc created = {.base = {CR_STRUCT_TYPE_GPU_SWAP_CHAIN_DESC, NULL}};
	result                        = crgpu_swap_chain_get_desc(app->swap_chain, &created);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_swap_chain_get_desc failed: %s\n", cr_result_str(result));
		return false;
	}
	app->width  = created.width;
	app->height = created.height;
	return true;
}

// Makes the swap chain again at the window's size, with nothing in flight.
static bool recreate_swap_chain(sample_app *app) {
	app->size_changed = false;
	if (app->fixed_back_buffers)
		return true;
	int pixel_width  = 0;
	int pixel_height = 0;
	if (!SDL_GetWindowSizeInPixels(app->window, &pixel_width, &pixel_height)) {
		fprintf(stderr, "SDL_GetWindowSizeInPixels failed: %s\n", SDL_GetError());
		return false;
	}
	// A window of no size (minimised on some systems) gets no swap chain
	// until it has one again.
	if (pixel_width <= 0 || pixel_height <= 0) {
		app->size_changed = true;
		return true;
	}
	if ((uint32_t) pixel_width == app->width && (uint32_t) pixel_height == app->height && app->swap_chain)
		return true;
	if (!sample_wait_idle(app))
		return false;
	// The presentation engine may still hold the last back buffer: the
	// queue's wait covers the present as well as the work.
	crgpu_command_queue_wait_idle(app->direct_queue);
	crgpu_swap_chain_destroy(app->swap_chain);
	app->swap_chain = NULL;
	if (!create_swap_chain(app))
		return false;
	if (app->callbacks->resize && !app->callbacks->resize(app, app->user, app->width, app->height))
		return false;
	return true;
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------

static void handle_event(sample_app *app, const SDL_Event *event) {
	switch (event->type) {
	case SDL_EVENT_QUIT:
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		app->quit = true;
		break;
	case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
		app->size_changed = true;
		break;
	case SDL_EVENT_WINDOW_MINIMIZED:
		app->minimized = true;
		break;
	case SDL_EVENT_WINDOW_RESTORED:
	case SDL_EVENT_WINDOW_MAXIMIZED:
		app->minimized = false;
		break;
	case SDL_EVENT_WINDOW_HIDDEN:
		app->hidden = true;
		break;
	case SDL_EVENT_WINDOW_SHOWN:
		app->hidden = false;
		break;
	case SDL_EVENT_WINDOW_OCCLUDED:
		app->occluded = true;
		break;
	case SDL_EVENT_WINDOW_EXPOSED:
		app->occluded = false;
		break;
	case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
		app->fullscreen = true;
		break;
	case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
		app->fullscreen = false;
		break;
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP:
		// Input is none in a deterministic run, but a sample's own scripted
		// keys (sample_push_scripted_key).
		if (sample_is_deterministic(app) && event->key.which != SAMPLE_SCRIPTED_KEYBOARD)
			break;
		if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat) {
			if (event->key.key == SDLK_ESCAPE) {
				app->quit = true;
				break;
			}
			if (event->key.key == SDLK_RETURN && (event->key.mod & SDL_KMOD_ALT)) {
				sample_toggle_fullscreen(app);
				break;
			}
		}
		if (app->callbacks->key)
			app->callbacks->key(app, app->user, &event->key);
		break;
	case SDL_EVENT_MOUSE_MOTION:
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		if (!sample_is_deterministic(app) && app->callbacks->mouse)
			app->callbacks->mouse(app, app->user, event);
		break;
	default:
		break;
	}
}

static void pump_events(sample_app *app) {
	SDL_Event event;
	while (SDL_PollEvent(&event))
		handle_event(app, &event);
}

static bool window_shown(const sample_app *app) { return !app->minimized && !app->hidden && !app->occluded; }

// ---------------------------------------------------------------------------
// The capture
// ---------------------------------------------------------------------------

// Records the back buffer's copy into `readback` (made here), from the
// layout the sample left it in to PRESENT_SRC.
static bool record_capture(sample_app *app, sample_frame *frame, crgpu_buffer *out_readback, uint64_t *out_row_pitch) {
	if (app->width != app->requested_width || app->height != app->requested_height) {
		fprintf(stderr, "--capture: the back buffers are %ux%u, not the %ux%u asked for\n", app->width, app->height, app->requested_width,
		        app->requested_height);
		return false;
	}
	crgpu_image_view_desc view_desc = {.base = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL}};
	CR_RESULT result                = crgpu_image_view_get_desc(frame->back_buffer, &view_desc);
	if (CR_FAILED(result) || !view_desc.parent_image) {
		fprintf(stderr, "--capture: the back buffer's image: %s\n", CR_FAILED(result) ? cr_result_str(result) : "none");
		return false;
	}
	crgpu_image image = view_desc.parent_image;
	uint64_t row_pitch  = 0;
	uint64_t total_size = 0;
	crgpu_image_get_buffer_copy_size(image, 0, &row_pitch, &total_size);
	if (row_pitch == 0 || total_size == 0) {
		fprintf(stderr, "--capture: the back buffer's format has no copy layout\n");
		return false;
	}
	const crgpu_buffer_desc buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_DST,
	    .memory_kind = CRGPU_MEMORY_KIND_READBACK,
	    .size        = total_size,
	    .debug_name  = "capture readback",
	};
	result = crgpu_buffer_create(app->device, &buffer_desc, out_readback);
	if (CR_FAILED(result)) {
		fprintf(stderr, "--capture: a readback buffer of %llu bytes: %s\n", (unsigned long long) total_size, cr_result_str(result));
		return false;
	}
	crgpu_command_list_image_barrier_view(frame->cmd, frame->back_buffer, frame->back_buffer_layout, CRGPU_IMAGE_LAYOUT_TRANSFER_SRC);
	const crgpu_image_buffer_copy_desc copy = {
	    .buffer_offset     = 0,
	    .buffer_row_length = (uint32_t) (row_pitch / 4),
	    .mip_level         = 0,
	    .base_array_layer  = 0,
	    .array_layer_count = 1,
	    .width             = app->width,
	    .height            = app->height,
	    .depth             = 1,
	};
	result = crgpu_command_list_copy_image_to_buffer(frame->cmd, image, *out_readback, &copy);
	if (CR_FAILED(result)) {
		fprintf(stderr, "--capture: crgpu_command_list_copy_image_to_buffer: %s\n", cr_result_str(result));
		return false;
	}
	crgpu_command_list_image_barrier_view(frame->cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_TRANSFER_SRC, CRGPU_IMAGE_LAYOUT_PRESENT_SRC);
	*out_row_pitch = row_pitch;
	return true;
}

// Waits for the frame, reads the readback buffer and writes the PNG.
static bool write_capture(sample_app *app, crgpu_buffer readback, uint64_t row_pitch, const char *path) {
	if (!sample_wait_idle(app))
		return false;
	const uint64_t size = row_pitch * app->height;
	void *mapped        = NULL;
	CR_RESULT result    = crgpu_buffer_map(readback, 0, 0, &mapped);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_invalidate(readback, 0, size);
	if (CR_FAILED(result)) {
		fprintf(stderr, "--capture: reading the readback buffer: %s\n", cr_result_str(result));
		if (mapped)
			crgpu_buffer_unmap(readback);
		return false;
	}
	const bool written = sample_capture_write_png(path, (const uint8_t *) mapped, row_pitch, app->width, app->height, app->desc->back_buffer_format);
	crgpu_buffer_unmap(readback);
	if (written)
		printf("Captured frame %llu (%ux%u) to %s\n", (unsigned long long) app->frame_number, app->width, app->height, path);
	return written;
}

// ---------------------------------------------------------------------------
// A frame
// ---------------------------------------------------------------------------

typedef enum frame_status { FRAME_DONE, FRAME_SKIPPED, FRAME_FAILED } frame_status;

static frame_status render_frame(sample_app *app, double time, double delta, const char *capture_path) {
	if (app->size_changed && !recreate_swap_chain(app))
		return FRAME_FAILED;
	if (app->size_changed || !app->swap_chain)
		return FRAME_SKIPPED;

	const uint32_t slot = (uint32_t) (app->frame_number % app->frames_in_flight);
	if (!wait_slot(app, slot))
		return FRAME_FAILED;

	const uint32_t image_index = crgpu_swap_chain_acquire_next_image(app->swap_chain);
	if (image_index == CR_UINT32_MAX) {
		// No back buffer: a surface that changed size under the swap chain
		// (made again at the next frame), or the device lost.
		pump_events(app);
		if (app->size_changed)
			return FRAME_SKIPPED;
		fprintf(stderr, "crgpu_swap_chain_acquire_next_image failed: no back buffer to render into\n");
		return FRAME_FAILED;
	}

	if (app->callbacks->update)
		app->callbacks->update(app, app->user, time, delta);

	CR_RESULT result = crgpu_command_allocator_reset(app->allocators[slot]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_allocator_reset failed: %s\n", cr_result_str(result));
		return FRAME_FAILED;
	}
	crgpu_command_list_begin(app->lists[slot]);
	sample_frame frame = {
	    .index              = slot,
	    .number             = app->frame_number,
	    .cmd                = app->lists[slot],
	    .back_buffer        = crgpu_swap_chain_get_image_view(app->swap_chain, image_index),
	    .width              = app->width,
	    .height             = app->height,
	    .back_buffer_layout = CRGPU_IMAGE_LAYOUT_UNDEFINED,
	    .fence_value        = app->fence_value + 1,
	};
	if (!app->callbacks->render(app, app->user, &frame)) {
		crgpu_command_list_end(frame.cmd);
		return FRAME_FAILED;
	}
	crgpu_buffer readback = NULL;
	uint64_t row_pitch    = 0;
	if (capture_path) {
		if (!record_capture(app, &frame, &readback, &row_pitch)) {
			crgpu_command_list_end(frame.cmd);
			crgpu_buffer_destroy(readback);
			return FRAME_FAILED;
		}
	} else if (frame.back_buffer_layout != CRGPU_IMAGE_LAYOUT_PRESENT_SRC) {
		crgpu_command_list_image_barrier_view(frame.cmd, frame.back_buffer, frame.back_buffer_layout, CRGPU_IMAGE_LAYOUT_PRESENT_SRC);
	}
	crgpu_command_list_end(frame.cmd);

	if (frame.wait_semaphore_count > SAMPLE_MAX_FRAME_SEMAPHORES || frame.signal_semaphore_count > SAMPLE_MAX_FRAME_SEMAPHORES ||
	    frame.list_before_count > SAMPLE_MAX_FRAME_LISTS) {
		fprintf(stderr, "render named more than %u semaphores to wait on or signal, or more than %u lists\n", SAMPLE_MAX_FRAME_SEMAPHORES,
		        SAMPLE_MAX_FRAME_LISTS);
		crgpu_buffer_destroy(readback);
		return FRAME_FAILED;
	}
	// The sample's own lists, then the frame's.
	crgpu_command_list lists[SAMPLE_MAX_FRAME_LISTS + 1];
	for (uint32_t i = 0; i < frame.list_before_count; ++i)
		lists[i] = frame.lists_before[i];
	lists[frame.list_before_count] = frame.cmd;
	const crgpu_submit_desc submit = {
	    .base                   = {CR_STRUCT_TYPE_GPU_SUBMIT_DESC, NULL},
	    .cmd_lists              = lists,
	    .cmd_list_count         = frame.list_before_count + 1,
	    .wait_semaphores        = frame.wait_semaphore_count ? frame.wait_semaphores : NULL,
	    .wait_semaphore_count   = frame.wait_semaphore_count,
	    .wait_stage_masks       = frame.wait_semaphore_count ? frame.wait_stage_masks : NULL,
	    .signal_semaphores      = frame.signal_semaphore_count ? frame.signal_semaphores : NULL,
	    .signal_semaphore_count = frame.signal_semaphore_count,
	    .signal_fence           = app->fence,
	    .signal_fence_value     = app->fence_value + 1,
	    .swap_chain             = app->swap_chain,
	};
	result = crgpu_command_queue_submit(app->direct_queue, &submit);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_queue_submit failed: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(readback);
		return FRAME_FAILED;
	}
	app->fence_value += 1;
	app->slot_values[slot] = app->fence_value;
	crgpu_swap_chain_present(app->swap_chain);

	if (capture_path) {
		const bool written = write_capture(app, readback, row_pitch, capture_path);
		crgpu_buffer_destroy(readback);
		if (!written)
			return FRAME_FAILED;
	}
	app->frame_number += 1;
	return FRAME_DONE;
}

static void update_title(sample_app *app, uint64_t now_ns) {
	++app->fps_frames;
	if (now_ns - app->fps_window_start_ns < 1000000000ull)
		return;
	app->fps                 = (uint32_t) ((uint64_t) app->fps_frames * 1000000000ull / (now_ns - app->fps_window_start_ns));
	app->fps_frames          = 0;
	app->fps_window_start_ns = now_ns;
	char title[256];
	snprintf(title, sizeof(title), "%s - %u fps%s%s", app->desc->name, app->fps, app->title_detail[0] ? " - " : "", app->title_detail);
	SDL_SetWindowTitle(app->window, title);
}

// ---------------------------------------------------------------------------
// --capture-selftest: a known pattern through the GPU and the capture
// ---------------------------------------------------------------------------

#define SELFTEST_WIDTH 333u
#define SELFTEST_HEIGHT 77u

// The pattern, as RGBA: red, green, blue and white quadrants over the top
// 64 rows (split at x 166 and y 32), then a grey ramp across the width.
// The back buffer's alpha is 64 (0x40): the capture writes 255.
static void selftest_pattern(uint32_t x, uint32_t y, uint8_t rgba[4]) {
	if (y < 64) {
		const bool right  = x >= 166;
		const bool bottom = y >= 32;
		if (!right && !bottom) {
			rgba[0] = 255, rgba[1] = 0, rgba[2] = 0;
		} else if (right && !bottom) {
			rgba[0] = 0, rgba[1] = 255, rgba[2] = 0;
		} else if (!right && bottom) {
			rgba[0] = 0, rgba[1] = 0, rgba[2] = 255;
		} else {
			rgba[0] = 255, rgba[1] = 255, rgba[2] = 255;
		}
	} else {
		const uint8_t grey = (uint8_t) (x * 255u / (SELFTEST_WIDTH - 1u));
		rgba[0] = grey, rgba[1] = grey, rgba[2] = grey;
	}
	rgba[3] = 0x40;
}

static int run_capture_selftest(sample_app *app) {
	const CRGPU_FORMAT format = app->desc->back_buffer_format;
	const bool bgra           = format == CRGPU_FORMAT_B8G8R8A8_UNORM || format == CRGPU_FORMAT_B8G8R8A8_UNORM_SRGB;
	int exit_code             = SAMPLE_EXIT_FAILURE;
	crgpu_image image         = NULL;
	crgpu_buffer upload       = NULL;
	crgpu_buffer readback     = NULL;
	uint8_t *expected         = NULL;
	void *mapped              = NULL;

	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_TRANSFER_SRC | CRGPU_IMAGE_USAGE_TRANSFER_DST,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = format,
	    .width        = SELFTEST_WIDTH,
	    .height       = SELFTEST_HEIGHT,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .debug_name   = "capture selftest",
	};
	CR_RESULT result = crgpu_image_create(app->device, &image_desc, &image);
	if (CR_FAILED(result)) {
		fprintf(stderr, "selftest: crgpu_image_create: %s\n", cr_result_str(result));
		goto done;
	}
	uint64_t row_pitch  = 0;
	uint64_t total_size = 0;
	crgpu_image_get_buffer_copy_size(image, 0, &row_pitch, &total_size);
	crgpu_buffer_desc buffer_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = total_size,
	    .debug_name  = "capture selftest upload",
	};
	result = crgpu_buffer_create(app->device, &buffer_desc, &upload);
	if ((result == CR_SUCCESS)) {
		buffer_desc.usage       = CRGPU_BUFFER_USAGE_TRANSFER_DST;
		buffer_desc.memory_kind = CRGPU_MEMORY_KIND_READBACK;
		buffer_desc.debug_name  = "capture selftest readback";
		result                  = crgpu_buffer_create(app->device, &buffer_desc, &readback);
	}
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(upload, 0, 0, &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "selftest: the buffers: %s\n", cr_result_str(result));
		goto done;
	}
	expected = (uint8_t *) malloc((size_t) SELFTEST_WIDTH * SELFTEST_HEIGHT * 4u);
	if (!expected) {
		fprintf(stderr, "selftest: out of memory\n");
		goto done;
	}
	// The pattern in the back buffer's own byte order, and as the PNG must
	// hold it.
	memset(mapped, 0, (size_t) total_size);
	for (uint32_t y = 0; y < SELFTEST_HEIGHT; ++y) {
		for (uint32_t x = 0; x < SELFTEST_WIDTH; ++x) {
			uint8_t rgba[4];
			selftest_pattern(x, y, rgba);
			uint8_t *texel = (uint8_t *) mapped + y * row_pitch + x * 4u;
			texel[0]       = bgra ? rgba[2] : rgba[0];
			texel[1]       = rgba[1];
			texel[2]       = bgra ? rgba[0] : rgba[2];
			texel[3]       = rgba[3];
			uint8_t *want  = expected + ((size_t) y * SELFTEST_WIDTH + x) * 4u;
			want[0] = rgba[0], want[1] = rgba[1], want[2] = rgba[2], want[3] = 255;
		}
	}
	crgpu_buffer_flush(upload, 0, total_size);
	crgpu_buffer_unmap(upload);
	mapped = NULL;

	const crgpu_image_buffer_copy_desc copy = {
	    .buffer_row_length = (uint32_t) (row_pitch / 4),
	    .array_layer_count = 1,
	    .width             = SELFTEST_WIDTH,
	    .height            = SELFTEST_HEIGHT,
	    .depth             = 1,
	};
	crgpu_command_list cmd = app->lists[0];
	crgpu_command_list_begin(cmd);
	crgpu_command_list_image_barrier(cmd, image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_TRANSFER_DST);
	result = crgpu_command_list_copy_buffer_to_image(cmd, upload, image, &copy);
	crgpu_command_list_image_barrier(cmd, image, CRGPU_IMAGE_LAYOUT_TRANSFER_DST, CRGPU_IMAGE_LAYOUT_TRANSFER_SRC);
	if ((result == CR_SUCCESS))
		result = crgpu_command_list_copy_image_to_buffer(cmd, image, readback, &copy);
	crgpu_command_list_end(cmd);
	if (CR_FAILED(result)) {
		fprintf(stderr, "selftest: the copies: %s\n", cr_result_str(result));
		goto done;
	}
	crgpu_command_list lists[1] = {cmd};
	const crgpu_submit_desc submit = {
	    .base               = {CR_STRUCT_TYPE_GPU_SUBMIT_DESC, NULL},
	    .cmd_lists          = lists,
	    .cmd_list_count     = 1,
	    .signal_fence       = app->fence,
	    .signal_fence_value = app->fence_value + 1,
	};
	result = crgpu_command_queue_submit(app->direct_queue, &submit);
	if (CR_FAILED(result)) {
		fprintf(stderr, "selftest: crgpu_command_queue_submit: %s\n", cr_result_str(result));
		goto done;
	}
	app->fence_value += 1;
	app->slot_values[0] = app->fence_value;
	if (!sample_wait_idle(app))
		goto done;

	result = crgpu_buffer_map(readback, 0, 0, &mapped);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_invalidate(readback, 0, total_size);
	if (CR_FAILED(result)) {
		fprintf(stderr, "selftest: reading back: %s\n", cr_result_str(result));
		goto done;
	}
	uint8_t *rgba = (uint8_t *) malloc((size_t) SELFTEST_WIDTH * SELFTEST_HEIGHT * 4u);
	if (!rgba) {
		fprintf(stderr, "selftest: out of memory\n");
		goto done;
	}
	if (!sample_capture_to_rgba((const uint8_t *) mapped, row_pitch, SELFTEST_WIDTH, SELFTEST_HEIGHT, format, rgba)) {
		free(rgba);
		goto done;
	}
	const bool same = memcmp(rgba, expected, (size_t) SELFTEST_WIDTH * SELFTEST_HEIGHT * 4u) == 0;
	const bool written = sample_png_write(app->capture_selftest_path, rgba, SELFTEST_WIDTH, SELFTEST_HEIGHT);
	free(rgba);
	if (!same) {
		fprintf(stderr, "selftest: the captured pattern differs from the one uploaded\n");
		goto done;
	}
	if (!written)
		goto done;
	printf("Capture selftest: %ux%u pattern read back and written to %s, identical to the one uploaded\n", SELFTEST_WIDTH, SELFTEST_HEIGHT,
	       app->capture_selftest_path);
	exit_code = SAMPLE_EXIT_SUCCESS;

done:
	if (mapped)
		crgpu_buffer_unmap(readback);
	free(expected);
	crgpu_buffer_destroy(readback);
	crgpu_buffer_destroy(upload);
	crgpu_image_destroy(image);
	return exit_code;
}

// ---------------------------------------------------------------------------
// --resize-test
// ---------------------------------------------------------------------------

// Renders frames until one is done, pumping events between: a resize may
// make the next frame wait for the swap chain.
static bool render_settled_frame(sample_app *app, const char *capture_path) {
	for (int attempt = 0; attempt < 20; ++attempt) {
		pump_events(app);
		const double time        = (double) app->frame_number * SAMPLE_FIXED_STEP;
		const frame_status status = render_frame(app, time, SAMPLE_FIXED_STEP, capture_path);
		if (status == FRAME_FAILED)
			return false;
		if (status == FRAME_DONE)
			return true;
		SDL_Delay(10);
	}
	fprintf(stderr, "resize test: no frame could be rendered\n");
	return false;
}

static const char *event_name(Uint32 type) {
	switch (type) {
	case SDL_EVENT_WINDOW_MINIMIZED: return "minimized";
	case SDL_EVENT_WINDOW_RESTORED: return "restored";
	case SDL_EVENT_WINDOW_HIDDEN: return "hidden";
	case SDL_EVENT_WINDOW_SHOWN: return "shown";
	case SDL_EVENT_WINDOW_OCCLUDED: return "occluded";
	case SDL_EVENT_WINDOW_EXPOSED: return "exposed";
	case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: return "pixel size changed";
	case SDL_EVENT_WINDOW_RESIZED: return "resized";
	default: return NULL;
	}
}

static int run_resize_test(sample_app *app) {
	// Down to 64x48 and back up, odd sizes among them. The capture, if
	// asked for, is taken at 640x360.
	static const uint32_t sizes[][2] = {{1024, 600}, {640, 360}, {333, 77}, {64, 48}, {800, 450}, {1280, 720}};
	bool all_equal                    = true;
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
		if (!SDL_SetWindowSize(app->window, (int) sizes[i][0], (int) sizes[i][1]))
			fprintf(stderr, "SDL_SetWindowSize(%u, %u) failed: %s\n", sizes[i][0], sizes[i][1], SDL_GetError());
		if (!SDL_SyncWindow(app->window))
			fprintf(stderr, "SDL_SyncWindow timed out after %ux%u\n", sizes[i][0], sizes[i][1]);
		// The compositor may not apply a size at once: on KWin over Wayland
		// (Plasma 6, SDL 3.4) the second request of a run was seen dropped,
		// whatever the sizes. Wait up to 2 s for the window to reach it,
		// pumping events, asking once more after 500 ms, and say so.
		const Uint64 asked_at = SDL_GetTicks();
		bool asked_again      = false;
		int reached_width     = 0;
		int reached_height    = 0;
		for (;;) {
			pump_events(app);
			SDL_GetWindowSizeInPixels(app->window, &reached_width, &reached_height);
			if (((uint32_t) reached_width == sizes[i][0] && (uint32_t) reached_height == sizes[i][1]) || SDL_GetTicks() > asked_at + 2000)
				break;
			if (!asked_again && SDL_GetTicks() > asked_at + 500) {
				printf("resize test: %ux%u not applied after 500 ms; asked again\n", sizes[i][0], sizes[i][1]);
				SDL_SetWindowSize(app->window, (int) sizes[i][0], (int) sizes[i][1]);
				SDL_SyncWindow(app->window);
				asked_again = true;
			}
			SDL_Delay(10);
		}
		if ((uint32_t) reached_width != sizes[i][0] || (uint32_t) reached_height != sizes[i][1])
			printf("resize test: the window stayed %dx%d after asking for %ux%u for 2 s\n", reached_width, reached_height, sizes[i][0], sizes[i][1]);
		const char *capture = (app->capture_path && sizes[i][0] == 640) ? app->capture_path : NULL;
		for (int frame = 0; frame < 3; ++frame)
			if (!render_settled_frame(app, frame == 2 ? capture : NULL))
				return SAMPLE_EXIT_FAILURE;
		int pixel_width  = 0;
		int pixel_height = 0;
		SDL_GetWindowSizeInPixels(app->window, &pixel_width, &pixel_height);
		crgpu_swap_chain_desc desc = {.base = {CR_STRUCT_TYPE_GPU_SWAP_CHAIN_DESC, NULL}};
		const CR_RESULT result     = crgpu_swap_chain_get_desc(app->swap_chain, &desc);
		const bool equal           = (result == CR_SUCCESS) && desc.width == (uint32_t) pixel_width && desc.height == (uint32_t) pixel_height;
		printf("resize test: asked %ux%u, window %dx%d pixels, swap chain %ux%u: %s\n", sizes[i][0], sizes[i][1], pixel_width, pixel_height,
		       desc.width, desc.height, equal ? "equal" : "DIFFERENT");
		all_equal = all_equal && equal;
	}
	// Last, with no frame rendered after it: minimise and restore, and what
	// SDL reports of them (Wayland's xdg-shell may report no minimised state
	// and refuse a programmatic restore).
	const bool minimized = SDL_MinimizeWindow(app->window);
	SDL_SyncWindow(app->window);
	const bool restored = SDL_RestoreWindow(app->window);
	SDL_SyncWindow(app->window);
	const Uint64 until = SDL_GetTicks() + 500;
	printf("resize test: SDL_MinimizeWindow %s, SDL_RestoreWindow %s; events:", minimized ? "accepted" : "refused", restored ? "accepted" : "refused");
	while (SDL_GetTicks() < until) {
		SDL_Event event;
		while (SDL_PollEvent(&event)) {
			const char *name = event_name(event.type);
			if (name)
				printf(" %s", name);
			handle_event(app, &event);
		}
		SDL_Delay(10);
	}
	printf("\n");
	return all_equal ? SAMPLE_EXIT_SUCCESS : SAMPLE_EXIT_FAILURE;
}

// ---------------------------------------------------------------------------
// The run
// ---------------------------------------------------------------------------

// Chooses the adapter: --device's, or the first with every feature.
static int choose_adapter(sample_app *app, CRGPU_FEATURES required) {
	const crgpu_adapter *adapters = NULL;
	uint32_t adapter_count        = 0;
	CR_RESULT result              = crgpu_adapter_enumerate(app->instance, &adapters, &adapter_count);
	if (CR_FAILED(result) || adapter_count == 0) {
		fprintf(stderr, "crgpu_adapter_enumerate: %s\n", CR_FAILED(result) ? cr_result_str(result) : "no adapter");
		return SAMPLE_EXIT_FAILURE;
	}
	if (app->device_index != UINT32_MAX && app->device_index >= adapter_count) {
		fprintf(stderr, "--device %u: there are %u adapters\n", app->device_index, adapter_count);
		return SAMPLE_EXIT_USAGE;
	}
	for (uint32_t i = 0; i < adapter_count; ++i) {
		if (app->device_index != UINT32_MAX && i != app->device_index)
			continue;
		CRGPU_ADAPTER_PROPERTIES properties = {.base = {CR_STRUCT_TYPE_GPU_ADAPTER_PROPERTIES, NULL}};
		result                              = crgpu_adapter_get_properties(adapters[i], &properties);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_adapter_get_properties(%u): %s\n", i, cr_result_str(result));
			return SAMPLE_EXIT_FAILURE;
		}
		if ((properties.supported_features & required) == required) {
			app->adapter            = adapters[i];
			app->adapter_properties = properties;
			return SAMPLE_EXIT_SUCCESS;
		}
		if (app->device_index != UINT32_MAX) {
			fprintf(stderr, "--device %u (%s) lacks features this sample needs: 0x%llx\n", i, properties.description,
			        (unsigned long long) (required & ~properties.supported_features));
			return SAMPLE_EXIT_FEATURE_MISSING;
		}
	}
	fprintf(stderr, "None of the %u adapters has every feature this sample needs (0x%llx)\n", adapter_count, (unsigned long long) required);
	return SAMPLE_EXIT_FEATURE_MISSING;
}

static int create_everything(sample_app *app) {
	const sample_desc *desc = app->desc;
	const SDL_WindowFlags flags = (desc->resizable && !app->scaling_given) ? SDL_WINDOW_RESIZABLE : 0;
	app->window = SDL_CreateWindow(desc->name, (int) app->window_width, (int) app->window_height, flags);
	if (!app->window) {
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		return SAMPLE_EXIT_FAILURE;
	}

	const CR_ALLOCATOR gpu_allocator           = cr_allocator_system();
	const crgpu_instance_desc instance_desc = {
	    .base                = {CR_STRUCT_TYPE_GPU_INSTANCE_DESC, NULL},
	    .allocator           = &gpu_allocator,
	    .application_name    = desc->name,
	    .application_version = 1,
	    .engine_name         = "CrGPUSamples",
	    .engine_version      = 1,
	};
	CR_RESULT result = crgpu_instance_create(&instance_desc, &app->instance);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_instance_create failed: %s\n", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	const CRGPU_FEATURES required = desc->required_features | CRGPU_FEATURE_PRESENT;
	const int chosen              = choose_adapter(app, required);
	if (chosen != SAMPLE_EXIT_SUCCESS)
		return chosen;
	app->device_features = required | (desc->optional_features & app->adapter_properties.supported_features);
	uint32_t max_descriptors = desc->max_descriptors;
	if (desc->budget_bindless_table) {
#if CRGPU_EXT_BINDLESS
		CRGPU_BINDLESS_LIMITS bindless_limits = {.base = {CR_STRUCT_TYPE_GPU_BINDLESS_LIMITS, NULL}};
		CRGPU_ADAPTER_PROPERTIES properties   = {.base = {CR_STRUCT_TYPE_GPU_ADAPTER_PROPERTIES, &bindless_limits.base}};
		CR_RESULT limits_result               = crgpu_adapter_get_properties(app->adapter, &properties);
		if (CR_FAILED(limits_result)) {
			fprintf(stderr, "crgpu_adapter_get_properties (bindless limits): %s\n", cr_result_str(limits_result));
			return SAMPLE_EXIT_FAILURE;
		}
		max_descriptors += bindless_limits.max_sampled_images + bindless_limits.max_storage_images + bindless_limits.max_storage_buffers;
#else
		fprintf(stderr, "budget_bindless_table: this build has no bindless (CRGPU_EXT_BINDLESS is 0)\n");
		return SAMPLE_EXIT_FAILURE;
#endif
	}
	app->shader_format = sample_shader_format_of(app->adapter_properties.shader_formats);
	printf("Using device: %s\n", app->adapter_properties.description);

	// Exactly the features the sample uses: a device has only what it is
	// created with.
	const crgpu_device_desc device_desc = {
	    .base                = {CR_STRUCT_TYPE_GPU_DEVICE_DESC, NULL},
	    .required_features   = app->device_features,
	    .direct_queue_count  = 1,
	    .compute_queue_count = desc->compute_queue_count,
	    .copy_queue_count    = desc->copy_queue_count,
	    .max_descriptors     = max_descriptors,
	    .max_samplers        = desc->max_samplers,
	    .debug_name          = desc->name,
	};
	result = crgpu_device_create(app->adapter, &device_desc, &app->device);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_device_create failed: %s\n", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	result = crgpu_command_queue_get(app->device, CRGPU_COMMAND_LIST_TYPE_DIRECT, 0, &app->direct_queue);
	if ((result == CR_SUCCESS))
		result = crgpu_fence_create(app->device, CRGPU_FENCE_FLAG_NONE, 0, &app->fence);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the direct queue and the frames' fence: %s\n", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	for (uint32_t i = 0; i < app->frames_in_flight; ++i) {
		const crgpu_command_allocator_desc allocator_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
		    .type = CRGPU_COMMAND_LIST_TYPE_DIRECT,
		};
		result = crgpu_command_allocator_create(app->device, &allocator_desc, &app->allocators[i]);
		if ((result == CR_SUCCESS))
			result = crgpu_command_list_create(app->allocators[i], &app->lists[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "frame %u's allocator and command list: %s\n", i, cr_result_str(result));
			return SAMPLE_EXIT_FAILURE;
		}
	}
	if (app->capture_selftest_path)
		return SAMPLE_EXIT_SUCCESS;

	app->surface = crgpu_create_surface_from_sdl3(app->instance, app->window);
	if (!app->surface) {
		fprintf(stderr, "crgpu_create_surface_from_sdl3 failed\n");
		return SAMPLE_EXIT_FAILURE;
	}
	uint32_t scalings = 0;
	result            = crgpu_surface_get_present_scalings(app->device, app->surface, &scalings);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_surface_get_present_scalings failed: %s\n", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	if (!(scalings & app->present_scaling)) {
		fprintf(stderr, "The surface doesn't take the --scaling asked for (it takes:%s%s%s)\n",
		        (scalings & CRGPU_PRESENT_SCALING_ONE_TO_ONE) ? " one-to-one" : "", (scalings & CRGPU_PRESENT_SCALING_STRETCH) ? " stretch" : "",
		        (scalings & CRGPU_PRESENT_SCALING_ASPECT_FIT) ? " aspect-fit" : "");
		return SAMPLE_EXIT_FEATURE_MISSING;
	}
	if (!create_swap_chain(app))
		return SAMPLE_EXIT_FAILURE;
	printf("Back buffers: %ux%u, window %ux%u\n", app->width, app->height, app->window_width, app->window_height);
	return SAMPLE_EXIT_SUCCESS;
}

static void destroy_everything(sample_app *app) {
	if (app->direct_queue) {
		sample_wait_idle(app);
		crgpu_command_queue_wait_idle(app->direct_queue);
	}
	if (app->callbacks->destroy)
		app->callbacks->destroy(app, app->user);
	destroy_one_time(app);
	for (uint32_t i = 0; i < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++i) {
		crgpu_command_list_destroy(app->lists[i]);
		crgpu_command_allocator_destroy(app->allocators[i]);
	}
	crgpu_fence_destroy(app->fence);
	crgpu_swap_chain_destroy(app->swap_chain);
	crgpu_surface_destroy(app->surface);
	crgpu_device_destroy(app->device);
	crgpu_instance_destroy(app->instance);
	if (app->window)
		SDL_DestroyWindow(app->window);
}

static int run_loop(sample_app *app) {
	const bool deterministic = sample_is_deterministic(app);
	app->start_ns            = SDL_GetTicksNS();
	app->last_ns             = app->start_ns;
	app->fps_window_start_ns = app->start_ns;
	while (!app->quit) {
		if (app->frame_limit != 0 && app->frame_number >= app->frame_limit)
			break;
		pump_events(app);
		if (app->quit)
			break;
		const uint64_t now_ns = SDL_GetTicksNS();
		// Nothing is presented while the window isn't shown. A run that must
		// finish waits a while for it, then says so.
		if (!window_shown(app)) {
			if (deterministic) {
				if (app->hidden_since_ns == 0)
					app->hidden_since_ns = now_ns;
				else if (now_ns - app->hidden_since_ns > (uint64_t) SAMPLE_HIDDEN_WAIT_MS * 1000000ull) {
					fprintf(stderr, "The window stayed %s for %d ms: not run\n", app->minimized ? "minimised" : app->hidden ? "hidden" : "occluded",
					        SAMPLE_HIDDEN_WAIT_MS);
					return SAMPLE_EXIT_WINDOW_HIDDEN;
				}
			}
			SDL_WaitEventTimeout(NULL, 50);
			app->last_ns = SDL_GetTicksNS();
			continue;
		}
		app->hidden_since_ns = 0;

		double time  = 0.0;
		double delta = 0.0;
		if (deterministic) {
			time  = (double) app->frame_number * SAMPLE_FIXED_STEP;
			delta = SAMPLE_FIXED_STEP;
		} else {
			time         = (double) (now_ns - app->start_ns) / 1e9;
			delta        = (double) (now_ns - app->last_ns) / 1e9;
			app->last_ns = now_ns;
		}
		const bool last           = app->frame_limit != 0 && app->frame_number + 1 == app->frame_limit;
		const frame_status status = render_frame(app, time, delta, last ? app->capture_path : NULL);
		if (status == FRAME_FAILED)
			return SAMPLE_EXIT_FAILURE;
		if (status == FRAME_SKIPPED) {
			SDL_WaitEventTimeout(NULL, 10);
			continue;
		}
		update_title(app, SDL_GetTicksNS());
	}
	return SAMPLE_EXIT_SUCCESS;
}

int sample_run(const sample_desc *desc, const sample_callbacks *callbacks, void *user, int argc, char **argv) {
	sample_app app_storage;
	memset(&app_storage, 0, sizeof(app_storage));
	sample_app *app        = &app_storage;
	app->desc              = desc;
	app->callbacks         = callbacks;
	app->user              = user;
	app->device_index      = UINT32_MAX;
	app->frames_in_flight  = 2;
	app->window_width      = desc->width;
	app->window_height     = desc->height;
	app->present_scaling   = CRGPU_PRESENT_SCALING_ONE_TO_ONE;

	int exit_code = parse_arguments(app, argc, argv);
	if (exit_code != SAMPLE_EXIT_SUCCESS)
		return exit_code;
	app->fixed_back_buffers = !desc->resizable || app->scaling_given;

	if (!SDL_Init(SDL_INIT_VIDEO)) {
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return SAMPLE_EXIT_FAILURE;
	}
	exit_code = create_everything(app);
	if (exit_code == SAMPLE_EXIT_SUCCESS && app->capture_selftest_path) {
		exit_code = run_capture_selftest(app);
	} else if (exit_code == SAMPLE_EXIT_SUCCESS) {
		if (callbacks->init && !callbacks->init(app, user))
			exit_code = SAMPLE_EXIT_FAILURE;
		else if (app->resize_test)
			exit_code = run_resize_test(app);
		else
			exit_code = run_loop(app);
	}
	destroy_everything(app);
	SDL_Quit();
	return exit_code;
}
