//
// The samples' framework, its core: see sample_framework.h. No SDL and no
// platform here: the desktop's host is sample_sdl.c. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_framework.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_capture.h"
#include "sample_file.h"
#include "sample_png.h"

// --frames' largest value: about 190 days at 60 frames a second.
#define SAMPLE_MAX_FRAMES 1000000000ul
// --window's largest side.
#define SAMPLE_MAX_WINDOW_SIDE 16384ul
// Scripted keys the framework queues itself for a host that doesn't
// (sample_host_desc::push_scripted_key NULL): a frame's worth and more.
#define SAMPLE_MAX_QUEUED_KEYS 16
// The most keys a desc lists that a host can be told are active.
#define SAMPLE_MAX_KEYS 64
// The longest --capture or --capture-selftest path the app keeps, with its NUL.
#define SAMPLE_MAX_PATH 4096
// Acquires with no back buffer in a row before a frame fails.
#define SAMPLE_MAX_FAILED_ACQUIRES 100

struct sample_app {
	const sample_desc *desc;
	const sample_callbacks *callbacks;
	void *user;
	sample_host_desc host;
	sample_options options;
	// The paths options names, copied: argv is borrowed for
	// sample_host_create alone.
	char capture_path[SAMPLE_MAX_PATH];
	char capture_selftest_path[SAMPLE_MAX_PATH];
	// Bit i: the desc's key i acts in this run (its key_only_with met). Keys past
	// SAMPLE_MAX_KEYS are never active.
	uint64_t active_keys;

	crgpu_instance instance;
	crgpu_adapter adapter;
	CRGPU_ADAPTER_PROPERTIES adapter_properties;
	CRGPU_SHADER_FORMAT shader_format;
	CRGPU_FEATURES device_features;
	crgpu_device device;
	crgpu_command_queue direct_queue;
	// With a surface: the swap chain. Without: the image every frame is
	// drawn into, and its view (head-less).
	crgpu_surface surface;
	crgpu_swap_chain swap_chain;
	crgpu_image headless_image;
	crgpu_image_view headless_view;
	bool headless;
	uint32_t width;
	uint32_t height;
	// The size a swap chain was last asked for: what a capture must be.
	uint32_t requested_width;
	uint32_t requested_height;
	// The host's drawable size, from creation and sample_host_resize.
	uint32_t host_width;
	uint32_t host_height;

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

	bool size_changed;
	// Acquires that gave no back buffer in a row: a surface resized under
	// the swap chain gives a few, until the host's resize arrives; past
	// SAMPLE_MAX_FAILED_ACQUIRES the device is taken as lost.
	uint32_t failed_acquires;
	bool quit;
	bool initialized; // init returned true: destroy is called

	// Scripted keys queued by the framework (no host queue).
	sample_key_event queued_keys[SAMPLE_MAX_QUEUED_KEYS];
	uint32_t queued_key_count;

	// The step timer.
	bool timer_started;
	uint64_t start_ns;
	uint64_t last_ns;
	uint64_t fps_window_start_ns;
	uint32_t fps_frames;
	uint32_t fps;
	char title_detail[128];
};

// sample_host_create's reason, where it goes besides standard error.
typedef struct report_target {
	char *reason;
	size_t reason_size;
} report_target;

// Prints a line to standard error and, for the first line, writes it (cut
// to fit, without its newline) to the reason, where one was given.
static void report(report_target *target, const char *format, ...) {
	char line[SAMPLE_REASON_SIZE];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	fprintf(stderr, "%s\n", line);
	if (target && target->reason && target->reason_size > 0 && target->reason[0] == '\0')
		snprintf(target->reason, target->reason_size, "%s", line);
}

// ---------------------------------------------------------------------------
// The entry
// ---------------------------------------------------------------------------

int sample_entry_set(sample_entry *out, const sample_desc *desc, const sample_callbacks *callbacks, void *user) {
	out->desc      = desc;
	out->callbacks = callbacks;
	out->user      = user;
	return SAMPLE_EXIT_SUCCESS;
}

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
	if (desc->key_count > 0) {
		fprintf(stderr, "keys:\n");
		for (uint32_t i = 0; i < desc->key_count; ++i) {
			const sample_key_binding *binding = &desc->keys[i];
			char name[16];
			const SAMPLE_KEY key = binding->key;
			if ((key >= SAMPLE_KEY_A && key <= SAMPLE_KEY_Z) || (key >= SAMPLE_KEY_0 && key <= SAMPLE_KEY_0 + 9))
				snprintf(name, sizeof(name), "%c", (char) key);
			else if (key == SAMPLE_KEY_SPACE)
				snprintf(name, sizeof(name), "Space");
			else if (key == SAMPLE_KEY_LEFT)
				snprintf(name, sizeof(name), "Left");
			else if (key == SAMPLE_KEY_RIGHT)
				snprintf(name, sizeof(name), "Right");
			else if (key == SAMPLE_KEY_UP)
				snprintf(name, sizeof(name), "Up");
			else if (key == SAMPLE_KEY_DOWN)
				snprintf(name, sizeof(name), "Down");
			else if (key == SAMPLE_KEY_OEM_PLUS || key == SAMPLE_KEY_ADD)
				snprintf(name, sizeof(name), "+");
			else if (key == SAMPLE_KEY_OEM_MINUS || key == SAMPLE_KEY_SUBTRACT)
				snprintf(name, sizeof(name), "-");
			else
				snprintf(name, sizeof(name), "0x%02X", (unsigned) key);
			const char *only_with = desc->key_only_with ? desc->key_only_with[i] : NULL;
			fprintf(stderr, "  %s%-18s %s%s%s%s\n", (binding->mod & SAMPLE_MOD_ALT) ? "Alt+" : "", name, binding->label ? binding->label : "",
			        only_with ? " (with " : "", only_with ? only_with : "", only_with ? ")" : "");
		}
	}
}

// A whole decimal number in [min, max], or false with a message.
static bool parse_number(report_target *target, const char *option, const char *text, unsigned long min, unsigned long max,
                         unsigned long *out) {
	if (!text || text[0] < '0' || text[0] > '9') {
		report(target, "%s %s: a whole number from %lu to %lu", option, text ? text : "(missing)", min, max);
		return false;
	}
	errno               = 0;
	char *end           = NULL;
	unsigned long value = strtoul(text, &end, 10);
	if (errno != 0 || !end || *end != '\0' || value < min || value > max) {
		report(target, "%s %s: a whole number from %lu to %lu", option, text, min, max);
		return false;
	}
	*out = value;
	return true;
}

// "WxH", each side in [1, SAMPLE_MAX_WINDOW_SIDE].
static bool parse_size(report_target *target, const char *option, const char *text, uint32_t *out_width, uint32_t *out_height) {
	const char *x = text ? strchr(text, 'x') : NULL;
	if (!x || x == text || (size_t) (x - text) >= 16) {
		report(target, "%s %s: WxH, each side 1 to %lu", option, text ? text : "(missing)", SAMPLE_MAX_WINDOW_SIDE);
		return false;
	}
	char width_text[16];
	memcpy(width_text, text, (size_t) (x - text));
	width_text[x - text] = '\0';
	unsigned long width  = 0;
	unsigned long height = 0;
	if (!parse_number(target, option, width_text, 1, SAMPLE_MAX_WINDOW_SIDE, &width) ||
	    !parse_number(target, option, x + 1, 1, SAMPLE_MAX_WINDOW_SIDE, &height))
		return false;
	*out_width  = (uint32_t) width;
	*out_height = (uint32_t) height;
	return true;
}

// SAMPLE_EXIT_SUCCESS, or SAMPLE_EXIT_USAGE with the reason printed.
static int parse_arguments(sample_app *app, report_target *target, int argc, char **argv) {
	sample_options *options = &app->options;
	const char *program     = argc > 0 && argv[0] ? argv[0] : "sample";
	for (int i = 1; i < argc; ++i) {
		const char *arg      = argv[i];
		const char *value    = i + 1 < argc ? argv[i + 1] : NULL;
		unsigned long number = 0;
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
			print_usage(app->desc, program);
			// The reason for a host, not printed: the usage is the answer.
			if (target && target->reason && target->reason_size > 0)
				snprintf(target->reason, target->reason_size, "the usage was asked for");
			return SAMPLE_EXIT_USAGE;
		} else if (strcmp(arg, "--device") == 0) {
			if (!parse_number(target, arg, value, 0, 63, &number))
				return SAMPLE_EXIT_USAGE;
			options->device_index = (uint32_t) number;
			++i;
		} else if (strcmp(arg, "--frames") == 0) {
			if (!parse_number(target, arg, value, 1, SAMPLE_MAX_FRAMES, &number))
				return SAMPLE_EXIT_USAGE;
			options->frame_limit = number;
			++i;
		} else if (strcmp(arg, "--frames-in-flight") == 0) {
			if (!parse_number(target, arg, value, 1, SAMPLE_MAX_FRAMES_IN_FLIGHT, &number))
				return SAMPLE_EXIT_USAGE;
			options->frames_in_flight = (uint32_t) number;
			++i;
		} else if (strcmp(arg, "--capture") == 0 || strcmp(arg, "--capture-selftest") == 0) {
			if (!value || value[0] == '\0') {
				report(target, "%s: a path", arg);
				return SAMPLE_EXIT_USAGE;
			}
			if (strcmp(arg, "--capture") == 0)
				options->capture_path = value;
			else
				options->capture_selftest_path = value;
			++i;
		} else if (strcmp(arg, "--window") == 0) {
			if (!parse_size(target, arg, value, &options->window_width, &options->window_height))
				return SAMPLE_EXIT_USAGE;
			++i;
		} else if (strcmp(arg, "--scaling") == 0) {
			if (value && strcmp(value, "one-to-one") == 0)
				options->present_scaling = CRGPU_PRESENT_SCALING_ONE_TO_ONE;
			else if (value && strcmp(value, "stretch") == 0)
				options->present_scaling = CRGPU_PRESENT_SCALING_STRETCH;
			else if (value && strcmp(value, "aspect-fit") == 0)
				options->present_scaling = CRGPU_PRESENT_SCALING_ASPECT_FIT;
			else {
				report(target, "--scaling %s: one-to-one, stretch or aspect-fit", value ? value : "(missing)");
				return SAMPLE_EXIT_USAGE;
			}
			options->scaling_given = true;
			++i;
		} else if (strcmp(arg, "--resize-test") == 0) {
			options->resize_test = true;
		} else if (app->callbacks->parse_argument && app->callbacks->parse_argument(app->user, argc, argv, &i)) {
			continue;
		} else {
			report(target, "%s: not an argument this sample takes", arg);
			print_usage(app->desc, program);
			return SAMPLE_EXIT_USAGE;
		}
	}
	if (options->capture_path && options->frame_limit == 0 && !options->resize_test) {
		report(target, "--capture needs --frames N: the last frame is the one captured");
		return SAMPLE_EXIT_USAGE;
	}
	if (options->resize_test && (!app->desc->resizable || options->scaling_given)) {
		report(target, "--resize-test: this run's back buffers don't follow the window (a fixed-size sample, or --scaling)");
		return SAMPLE_EXIT_USAGE;
	}
	if (options->resize_test && options->frame_limit != 0) {
		report(target, "--resize-test renders its own frames: no --frames");
		return SAMPLE_EXIT_USAGE;
	}
	options->fixed_back_buffers = !app->desc->resizable || options->scaling_given;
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
CRGPU_FORMAT sample_back_buffer_format(const sample_app *app) { return app->desc->back_buffer_format; }
uint32_t sample_width(const sample_app *app) { return app->width; }
uint32_t sample_height(const sample_app *app) { return app->height; }
uint32_t sample_frames_in_flight(const sample_app *app) { return app->options.frames_in_flight; }
bool sample_recorded(CR_RESULT result, const char *call) {
	if (!CR_FAILED(result))
		return true;
	fprintf(stderr, "%s: %s\n", call, cr_result_str(result));
	return false;
}

bool sample_is_deterministic(const sample_app *app) {
	return app->options.frame_limit != 0 || app->options.capture_path || app->options.resize_test;
}
const sample_options *sample_host_options(const sample_app *app) { return &app->options; }

bool sample_host_key_active(const sample_app *app, uint32_t index) {
	return index < app->desc->key_count && index < SAMPLE_MAX_KEYS && (app->active_keys >> index) & 1u;
}

// Whether argv (after argv[0]) holds `words`, space-separated, in a row.
static bool arguments_hold(int argc, char **argv, const char *words) {
	char word[64];
	for (int start = 1; start < argc; ++start) {
		const char *rest = words;
		int i            = start;
		bool all         = true;
		while (*rest) {
			while (*rest == ' ')
				++rest;
			if (!*rest)
				break;
			size_t length = 0;
			while (rest[length] && rest[length] != ' ' && length + 1 < sizeof(word)) {
				word[length] = rest[length];
				++length;
			}
			word[length] = '\0';
			rest += length;
			if (i >= argc || strcmp(argv[i], word) != 0) {
				all = false;
				break;
			}
			++i;
		}
		if (all)
			return true;
	}
	return false;
}

// The keys active with these arguments, a bit each.
static uint64_t active_keys(const sample_desc *desc, int argc, char **argv) {
	uint64_t active = 0;
	for (uint32_t i = 0; i < desc->key_count && i < SAMPLE_MAX_KEYS; ++i)
		if (!desc->key_only_with || !desc->key_only_with[i] || arguments_hold(argc, argv, desc->key_only_with[i]))
			active |= (uint64_t) 1 << i;
	return active;
}
const sample_desc *sample_host_sample_desc(const sample_app *app) { return app->desc; }

void sample_set_title_detail(sample_app *app, const char *detail) {
	if (!detail)
		app->title_detail[0] = '\0';
	else
		snprintf(app->title_detail, sizeof(app->title_detail), "%s", detail);
}

void sample_toggle_fullscreen(sample_app *app) {
	if (!(app->host.has & SAMPLE_HOST_NEEDS_FULLSCREEN) || !app->host.toggle_fullscreen)
		return;
	// Borderless fullscreen; exclusive fullscreen is DXGI's alone. A
	// deterministic run's next frames are drawn at the size the toggle
	// gives, not at whichever size the compositor reached by then.
	app->host.toggle_fullscreen(app->host.user, sample_is_deterministic(app));
}

bool sample_is_fullscreen(sample_app *app) {
	if (!(app->host.has & SAMPLE_HOST_NEEDS_FULLSCREEN) || !app->host.is_fullscreen)
		return false;
	return app->host.is_fullscreen(app->host.user);
}

bool sample_display_size(sample_app *app, uint32_t *out_width, uint32_t *out_height) {
	*out_width  = 0;
	*out_height = 0;
	if (!(app->host.has & SAMPLE_HOST_NEEDS_FULLSCREEN) || !app->host.display_size) {
		fprintf(stderr, "sample_display_size: the host has no display to ask\n");
		return false;
	}
	return app->host.display_size(app->host.user, out_width, out_height);
}

bool sample_push_scripted_key(sample_app *app, SAMPLE_KEY key, SAMPLE_MOD mod) {
	if (app->host.push_scripted_key) {
		if (!app->host.push_scripted_key(app->host.user, key, mod)) {
			fprintf(stderr, "sample_push_scripted_key: the host refused the key\n");
			return false;
		}
		return true;
	}
	if (app->queued_key_count + 2 > SAMPLE_MAX_QUEUED_KEYS) {
		fprintf(stderr, "sample_push_scripted_key: more than %d keys queued in a frame\n", SAMPLE_MAX_QUEUED_KEYS / 2);
		return false;
	}
	for (int down = 1; down >= 0; --down) {
		sample_key_event *event = &app->queued_keys[app->queued_key_count++];
		memset(event, 0, sizeof(*event));
		event->key      = key;
		event->mod      = mod;
		event->down     = down != 0;
		event->scripted = true;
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
	crgpu_fence fences[1]    = {app->fence};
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
	crgpu_fence fences[1]    = {app->fence};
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
	out_buffer->count = app->options.frames_in_flight;
	for (uint32_t i = 0; i < app->options.frames_in_flight; ++i) {
		const crgpu_buffer_desc desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
		    .usage       = usage,
		    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
		    .size        = size,
		    .debug_name  = debug_name,
		};
		CR_RESULT result = crgpu_buffer_create(app->device, &desc, &out_buffer->buffers[i]);
		if (result == CR_SUCCESS)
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
	if (result == CR_SUCCESS)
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
	if (result == CR_SUCCESS)
		crgpu_command_queue_wait_idle(app->direct_queue);
	else
		fprintf(stderr, "the one-time command list's submission: %s\n", cr_result_str(result));
	destroy_one_time(app);
	return result == CR_SUCCESS;
}

// ---------------------------------------------------------------------------
// The swap chain
// ---------------------------------------------------------------------------

// The back buffers' size to ask for: the desc's for fixed back buffers, else
// the host's drawable (head-less: --window's, else the desc's).
static void back_buffer_size(const sample_app *app, uint32_t *out_width, uint32_t *out_height) {
	if (app->options.fixed_back_buffers) {
		*out_width  = app->desc->width;
		*out_height = app->desc->height;
	} else if (app->headless) {
		*out_width  = app->options.window_width;
		*out_height = app->options.window_height;
	} else {
		*out_width  = app->host_width;
		*out_height = app->host_height;
	}
}

static void destroy_swap_chain(sample_app *app) {
	crgpu_swap_chain_destroy(app->swap_chain);
	crgpu_image_view_destroy(app->headless_view);
	crgpu_image_destroy(app->headless_image);
	app->swap_chain     = NULL;
	app->headless_view  = NULL;
	app->headless_image = NULL;
}

// The one place the back buffers are made (card S95's frames in flight and
// present modes change here): the swap chain on the host's surface, or,
// head-less, one image of the same format and usage.
static bool create_swap_chain(sample_app *app) {
	uint32_t width  = 0;
	uint32_t height = 0;
	back_buffer_size(app, &width, &height);
	app->requested_width  = width;
	app->requested_height = height;

	CRGPU_IMAGE_USAGE usage = app->desc->back_buffer_usage;
	if (app->options.capture_path)
		usage |= CRGPU_IMAGE_USAGE_TRANSFER_SRC;

	if (app->headless) {
		const crgpu_image_desc image_desc = {
		    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
		    .usage        = usage | CRGPU_IMAGE_USAGE_COLOR_ATTACHMENT | CRGPU_IMAGE_USAGE_TRANSFER_SRC,
		    .type         = CRGPU_IMAGE_TYPE_2D,
		    .format       = app->desc->back_buffer_format,
		    .width        = width,
		    .height       = height,
		    .depth        = 1,
		    .array_layers = 1,
		    .mip_levels   = 1,
		    .debug_name   = "head-less back buffer",
		};
		CR_RESULT result = crgpu_image_create(app->device, &image_desc, &app->headless_image);
		if (result == CR_SUCCESS) {
			const crgpu_image_view_desc view_desc = {
			    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
			    .parent_image      = app->headless_image,
			    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
			    .subresource_range = {.aspect_mask       = CRGPU_IMAGE_ASPECT_COLOR,
			                          .base_mip_level    = 0,
			                          .mip_level_count   = 1,
			                          .base_array_layer  = 0,
			                          .array_layer_count = 1},
			};
			result = crgpu_image_view_create(app->headless_image, &view_desc, &app->headless_view);
		}
		if (CR_FAILED(result)) {
			fprintf(stderr, "the head-less back buffer (%ux%u): %s\n", width, height, cr_result_str(result));
			return false;
		}
		app->width  = width;
		app->height = height;
		return true;
	}

	// What the surface offers (card S95): under --frames or --capture,
	// MAILBOX where the surface has it (the same pixels, without FIFO's
	// pacing on the compositor, which may stall a window that isn't shown),
	// else FIFO, which every surface has (Metal has no MAILBOX). Three back
	// buffers, brought into the surface's range (Metal's one drawable at a
	// time; a Vulkan surface may ask more).
	CRGPU_PRESENT_MODES modes = 0;
	CR_RESULT asked           = crgpu_surface_get_present_modes(app->device, app->surface, &modes);
	if (CR_FAILED(asked)) {
		fprintf(stderr, "crgpu_surface_get_present_modes failed: %s\n", cr_result_str(asked));
		return false;
	}
	uint32_t least = 0, most = 0;
	asked = crgpu_surface_get_image_count_range(app->device, app->surface, &least, &most);
	if (CR_FAILED(asked)) {
		fprintf(stderr, "crgpu_surface_get_image_count_range failed: %s\n", cr_result_str(asked));
		return false;
	}
	const CRGPU_PRESENT_MODE present_mode =
	    sample_is_deterministic(app) && (modes & CRGPU_PRESENT_MODES_MAILBOX) ? CRGPU_PRESENT_MODE_MAILBOX : CRGPU_PRESENT_MODE_FIFO;
	const uint32_t buffer_count = 3 < least ? least : 3 > most ? most : 3;
	const crgpu_swap_chain_desc desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_SWAP_CHAIN_DESC, NULL},
	    .surface         = app->surface,
	    .queue           = app->direct_queue,
	    .width           = width,
	    .height          = height,
	    .buffer_count    = buffer_count,
	    .format          = app->desc->back_buffer_format,
	    // Every sample writes encoded values into a UNORM back buffer, or
	    // has the GPU encode them into an _SRGB one: sRGB either way.
	    .color_space     = CRGPU_COLOR_SPACE_SRGB_NONLINEAR,
	    .present_mode    = present_mode,
	    .present_scaling = app->options.present_scaling,
	    .fullscreen_mode = CRGPU_FULLSCREEN_MODE_WINDOWED,
	    .usage           = usage,
	    // The framework's own frame slots (wait_slot): acquire waits for no
	    // fewer, so the two keep the same number of frames in flight.
	    .max_frames_in_flight = app->options.frames_in_flight,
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

// Makes the swap chain again at the host's size, with nothing in flight.
static bool recreate_swap_chain(sample_app *app) {
	app->size_changed = false;
	if (app->options.fixed_back_buffers || app->headless)
		return true;
	// A drawable of no size (minimised on some systems) gets no swap chain
	// until it has one again.
	if (app->host_width == 0 || app->host_height == 0) {
		app->size_changed = true;
		return true;
	}
	if (app->host_width == app->width && app->host_height == app->height && app->swap_chain)
		return true;
	if (!sample_wait_idle(app))
		return false;
	// The presentation engine may still hold the last back buffer: the
	// queue's wait covers the present as well as the work.
	crgpu_command_queue_wait_idle(app->direct_queue);
	destroy_swap_chain(app);
	if (!create_swap_chain(app))
		return false;
	if (app->callbacks->resize && !app->callbacks->resize(app, app->user, app->width, app->height))
		return false;
	return true;
}

void sample_host_resize(sample_app *app, uint32_t width, uint32_t height) {
	app->host_width   = width;
	app->host_height  = height;
	app->size_changed = true;
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void sample_host_key(sample_app *app, const sample_key_event *event) {
	// Input is none in a deterministic run, but a sample's own scripted keys
	// (sample_push_scripted_key).
	if (sample_is_deterministic(app) && !event->scripted)
		return;
	if (event->down && !event->repeat) {
		if (event->key == SAMPLE_KEY_ESCAPE) {
			app->quit = true;
			return;
		}
		if (event->key == SAMPLE_KEY_RETURN && (event->mod & SAMPLE_MOD_ALT)) {
			sample_toggle_fullscreen(app);
			return;
		}
	}
	if (app->callbacks->key)
		app->callbacks->key(app, app->user, event);
}

void sample_host_pointer(sample_app *app, const sample_pointer_event *event) {
	if (!sample_is_deterministic(app) && app->callbacks->mouse)
		app->callbacks->mouse(app, app->user, event);
}

void sample_host_look(sample_app *app, float yaw, float pitch) {
	if (sample_is_deterministic(app) || !app->callbacks->mouse || (yaw == 0.0f && pitch == 0.0f))
		return;
	const sample_pointer_event look = {.type = SAMPLE_POINTER_LOOK, .dx = yaw, .dy = pitch};
	app->callbacks->mouse(app, app->user, &look);
}

// ---------------------------------------------------------------------------
// The capture
// ---------------------------------------------------------------------------

// Records the back buffer's copy into `readback` (made here), from the
// layout the sample left it in to PRESENT_SRC (TRANSFER_SRC head-less).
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
	crgpu_image image   = view_desc.parent_image;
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
	if (!app->headless)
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
	if (result == CR_SUCCESS)
		result = crgpu_buffer_invalidate(readback, 0, size);
	if (CR_FAILED(result)) {
		fprintf(stderr, "--capture: reading the readback buffer: %s\n", cr_result_str(result));
		if (mapped)
			crgpu_buffer_unmap(readback);
		return false;
	}
	const bool written =
	    sample_capture_write_png(path, (const uint8_t *) mapped, row_pitch, app->width, app->height, app->desc->back_buffer_format);
	crgpu_buffer_unmap(readback);
	if (written)
		printf("Captured frame %llu (%ux%u) to %s\n", (unsigned long long) app->frame_number, app->width, app->height, path);
	return written;
}

// ---------------------------------------------------------------------------
// A frame
// ---------------------------------------------------------------------------

static SAMPLE_FRAME_RESULT render_frame(sample_app *app, double time, double delta, const char *capture_path) {
	if (app->size_changed && !recreate_swap_chain(app))
		return SAMPLE_FRAME_FAILED;
	if (app->size_changed || (!app->swap_chain && !app->headless))
		return SAMPLE_FRAME_SKIPPED;

	const uint32_t slot = (uint32_t) (app->frame_number % app->options.frames_in_flight);
	if (!wait_slot(app, slot))
		return SAMPLE_FRAME_FAILED;

	crgpu_image_view back_buffer = app->headless_view;
	if (!app->headless) {
		const uint32_t image_index = crgpu_swap_chain_acquire_next_image(app->swap_chain);
		if (image_index == CR_UINT32_MAX) {
			// No back buffer: a surface that changed size under the swap chain
			// (the host's next resize makes it again), or the device lost.
			if (app->size_changed || ++app->failed_acquires < SAMPLE_MAX_FAILED_ACQUIRES)
				return SAMPLE_FRAME_SKIPPED;
			fprintf(stderr, "crgpu_swap_chain_acquire_next_image failed: no back buffer to render into\n");
			return SAMPLE_FRAME_FAILED;
		}
		app->failed_acquires = 0;
		back_buffer = crgpu_swap_chain_get_image_view(app->swap_chain, image_index);
	}

	if (app->callbacks->update)
		app->callbacks->update(app, app->user, time, delta);

	CR_RESULT result = crgpu_command_allocator_reset(app->allocators[slot]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_allocator_reset failed: %s\n", cr_result_str(result));
		return SAMPLE_FRAME_FAILED;
	}
	crgpu_command_list_begin(app->lists[slot]);
	sample_frame frame = {
	    .index              = slot,
	    .number             = app->frame_number,
	    .cmd                = app->lists[slot],
	    .back_buffer        = back_buffer,
	    .width              = app->width,
	    .height             = app->height,
	    .back_buffer_layout = CRGPU_IMAGE_LAYOUT_UNDEFINED,
	    .fence_value        = app->fence_value + 1,
	};
	if (!app->callbacks->render(app, app->user, &frame)) {
		crgpu_command_list_end(frame.cmd);
		return SAMPLE_FRAME_FAILED;
	}
	crgpu_buffer readback = NULL;
	uint64_t row_pitch    = 0;
	if (capture_path) {
		if (!record_capture(app, &frame, &readback, &row_pitch)) {
			crgpu_command_list_end(frame.cmd);
			crgpu_buffer_destroy(readback);
			return SAMPLE_FRAME_FAILED;
		}
	} else if (!app->headless && frame.back_buffer_layout != CRGPU_IMAGE_LAYOUT_PRESENT_SRC) {
		crgpu_command_list_image_barrier_view(frame.cmd, frame.back_buffer, frame.back_buffer_layout, CRGPU_IMAGE_LAYOUT_PRESENT_SRC);
	}
	crgpu_command_list_end(frame.cmd);

	if (frame.wait_fence_count > SAMPLE_MAX_FRAME_WAITS || frame.list_before_count > SAMPLE_MAX_FRAME_LISTS) {
		fprintf(stderr, "render named more than %u fence values to wait on, or more than %u lists\n", SAMPLE_MAX_FRAME_WAITS,
		        SAMPLE_MAX_FRAME_LISTS);
		crgpu_buffer_destroy(readback);
		return SAMPLE_FRAME_FAILED;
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
	    .wait_fences            = frame.wait_fence_count ? frame.wait_fences : NULL,
	    .wait_fence_values      = frame.wait_fence_count ? frame.wait_fence_values : NULL,
	    .wait_fence_count       = frame.wait_fence_count,
	    .signal_fence           = app->fence,
	    .signal_fence_value     = app->fence_value + 1,
	    .swap_chain             = app->swap_chain,
	};
	result = crgpu_command_queue_submit(app->direct_queue, &submit);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_queue_submit failed: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(readback);
		return SAMPLE_FRAME_FAILED;
	}
	app->fence_value += 1;
	app->slot_values[slot] = app->fence_value;
	if (app->swap_chain) {
		const crgpu_present_desc present = {.base = {CR_STRUCT_TYPE_GPU_PRESENT_DESC, NULL}};
		result                           = crgpu_swap_chain_present(app->swap_chain, &present);
		if (result == CR_RESULT_GPU_SWAP_CHAIN_OUT_OF_DATE) {
			// The surface changed under it: made again before the next frame.
			app->size_changed = true;
		} else if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_swap_chain_present failed: %s\n", cr_result_str(result));
			crgpu_buffer_destroy(readback);
			return SAMPLE_FRAME_FAILED;
		}
	}

	if (capture_path) {
		const bool written = write_capture(app, readback, row_pitch, capture_path);
		crgpu_buffer_destroy(readback);
		if (!written)
			return SAMPLE_FRAME_FAILED;
	}
	app->frame_number += 1;
	return SAMPLE_FRAME_DONE;
}

static void update_title(sample_app *app, uint64_t now_ns) {
	++app->fps_frames;
	if (now_ns - app->fps_window_start_ns < 1000000000ull)
		return;
	app->fps                 = (uint32_t) ((uint64_t) app->fps_frames * 1000000000ull / (now_ns - app->fps_window_start_ns));
	app->fps_frames          = 0;
	app->fps_window_start_ns = now_ns;
	if (!app->host.set_title)
		return;
	char title[256];
	snprintf(title, sizeof(title), "%s - %u fps%s%s", app->desc->name, app->fps, app->title_detail[0] ? " - " : "", app->title_detail);
	app->host.set_title(app->host.user, title);
}

SAMPLE_FRAME_RESULT sample_host_frame(sample_app *app, uint64_t now_ns) {
	// The scripted keys the framework queued, as the host's events would
	// have brought them.
	const uint32_t queued = app->queued_key_count;
	sample_key_event keys[SAMPLE_MAX_QUEUED_KEYS];
	memcpy(keys, app->queued_keys, sizeof(keys[0]) * queued);
	app->queued_key_count = 0;
	for (uint32_t i = 0; i < queued; ++i)
		sample_host_key(app, &keys[i]);

	if (app->quit)
		return SAMPLE_FRAME_FINISHED;
	if (app->options.frame_limit != 0 && app->frame_number >= app->options.frame_limit)
		return SAMPLE_FRAME_FINISHED;

	if (!app->timer_started) {
		app->timer_started       = true;
		app->start_ns            = now_ns;
		app->last_ns             = now_ns;
		app->fps_window_start_ns = now_ns;
	}
	double time  = 0.0;
	double delta = 0.0;
	if (sample_is_deterministic(app)) {
		time  = (double) app->frame_number * SAMPLE_FIXED_STEP;
		delta = SAMPLE_FIXED_STEP;
	} else {
		time         = (double) (now_ns - app->start_ns) / 1e9;
		delta        = (double) (now_ns - app->last_ns) / 1e9;
		app->last_ns = now_ns;
	}
	const bool last                  = app->options.frame_limit != 0 && app->frame_number + 1 == app->options.frame_limit;
	const SAMPLE_FRAME_RESULT result = render_frame(app, time, delta, last ? app->options.capture_path : NULL);
	if (result != SAMPLE_FRAME_DONE)
		return result;
	update_title(app, now_ns);
	if (last)
		return SAMPLE_FRAME_FINISHED;
	return SAMPLE_FRAME_DONE;
}

SAMPLE_FRAME_RESULT sample_host_frame_captured(sample_app *app, const char *capture_path) {
	const double time = (double) app->frame_number * SAMPLE_FIXED_STEP;
	return render_frame(app, time, SAMPLE_FIXED_STEP, capture_path);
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
	if (result == CR_SUCCESS) {
		buffer_desc.usage       = CRGPU_BUFFER_USAGE_TRANSFER_DST;
		buffer_desc.memory_kind = CRGPU_MEMORY_KIND_READBACK;
		buffer_desc.debug_name  = "capture selftest readback";
		result                  = crgpu_buffer_create(app->device, &buffer_desc, &readback);
	}
	if (result == CR_SUCCESS)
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
	if (result == CR_SUCCESS)
		result = crgpu_command_list_copy_image_to_buffer(cmd, image, readback, &copy);
	crgpu_command_list_end(cmd);
	if (CR_FAILED(result)) {
		fprintf(stderr, "selftest: the copies: %s\n", cr_result_str(result));
		goto done;
	}
	crgpu_command_list lists[1]    = {cmd};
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
	if (result == CR_SUCCESS)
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
	const bool same    = memcmp(rgba, expected, (size_t) SELFTEST_WIDTH * SELFTEST_HEIGHT * 4u) == 0;
	const bool written = sample_png_write(app->options.capture_selftest_path, rgba, SELFTEST_WIDTH, SELFTEST_HEIGHT);
	free(rgba);
	if (!same) {
		fprintf(stderr, "selftest: the captured pattern differs from the one uploaded\n");
		goto done;
	}
	if (!written)
		goto done;
	printf("Capture selftest: %ux%u pattern read back and written to %s, identical to the one uploaded\n", SELFTEST_WIDTH, SELFTEST_HEIGHT,
	       app->options.capture_selftest_path);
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
// Creation and destruction
// ---------------------------------------------------------------------------

// Chooses the adapter: --device's, or the first with every feature.
static int choose_adapter(sample_app *app, report_target *target, CRGPU_FEATURES required) {
	const crgpu_adapter *adapters = NULL;
	uint32_t adapter_count        = 0;
	CR_RESULT result              = crgpu_adapter_enumerate(app->instance, &adapters, &adapter_count);
	if (CR_FAILED(result)) {
		report(target, "crgpu_adapter_enumerate: %s", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	// No GPU this build of Carrottus can use (on Metal, none in Metal 3's
	// family: the iOS simulator's): refused, as a missing feature is.
	if (adapter_count == 0) {
		report(target, "no GPU here that Carrottus can use (crgpu_adapter_enumerate lists none)");
		return SAMPLE_EXIT_FEATURE_MISSING;
	}
	const uint32_t device_index = app->options.device_index;
	if (device_index != UINT32_MAX && device_index >= adapter_count) {
		report(target, "--device %u: there are %u adapters", device_index, adapter_count);
		return SAMPLE_EXIT_USAGE;
	}
	CRGPU_FEATURES missing_first = 0;
	char first_name[128]         = "";
	for (uint32_t i = 0; i < adapter_count; ++i) {
		if (device_index != UINT32_MAX && i != device_index)
			continue;
		CRGPU_ADAPTER_PROPERTIES properties = {.base = {CR_STRUCT_TYPE_GPU_ADAPTER_PROPERTIES, NULL}};
		result                              = crgpu_adapter_get_properties(adapters[i], &properties);
		if (CR_FAILED(result)) {
			report(target, "crgpu_adapter_get_properties(%u): %s", i, cr_result_str(result));
			return SAMPLE_EXIT_FAILURE;
		}
		if ((properties.supported_features & required) == required) {
			app->adapter            = adapters[i];
			app->adapter_properties = properties;
			return SAMPLE_EXIT_SUCCESS;
		}
		if (device_index != UINT32_MAX) {
			report(target, "--device %u (%s) lacks features this sample needs: 0x%llx", i, properties.description,
			       (unsigned long long) (required & ~properties.supported_features));
			return SAMPLE_EXIT_FEATURE_MISSING;
		}
		if (first_name[0] == '\0') {
			missing_first = required & ~properties.supported_features;
			snprintf(first_name, sizeof(first_name), "%s", properties.description);
		}
	}
	report(target, "None of the %u adapters has every feature this sample needs (0x%llx; %s lacks 0x%llx)", adapter_count,
	       (unsigned long long) required, first_name, (unsigned long long) missing_first);
	return SAMPLE_EXIT_FEATURE_MISSING;
}

// The surface the host gives, or none (head-less).
static int create_surface(sample_app *app, report_target *target) {
	if (app->host.create_surface) {
		if (!app->host.create_surface(app->host.user, app->instance, &app->surface) || !app->surface) {
			report(target, "the host couldn't make a surface");
			return SAMPLE_EXIT_FAILURE;
		}
		return SAMPLE_EXIT_SUCCESS;
	}
	const CR_RESULT result = crgpu_surface_create(app->instance, app->host.window_handle, app->host.display_handle, &app->surface);
	if (CR_FAILED(result)) {
		report(target, "crgpu_surface_create failed: %s", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	return SAMPLE_EXIT_SUCCESS;
}

static int create_everything(sample_app *app, report_target *target) {
	const sample_desc *desc = app->desc;
	if ((desc->needs & ~app->host.has) & SAMPLE_HOST_NEEDS_FULLSCREEN) {
		report(target, "the sample needs a window that goes full screen, which this host hasn't");
		return SAMPLE_EXIT_FEATURE_MISSING;
	}
	const CR_ALLOCATOR gpu_allocator        = cr_allocator_system();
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
		report(target, "crgpu_instance_create failed: %s", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	const CRGPU_FEATURES required = desc->required_features | (app->headless ? 0 : CRGPU_FEATURE_PRESENT);
	const int chosen              = choose_adapter(app, target, required);
	if (chosen != SAMPLE_EXIT_SUCCESS)
		return chosen;
	app->device_features     = required | (desc->optional_features & app->adapter_properties.supported_features);
	uint32_t max_descriptors = desc->max_descriptors;
	if (desc->budget_bindless_table) {
#if CRGPU_EXT_BINDLESS
		CRGPU_BINDLESS_LIMITS bindless_limits = {.base = {CR_STRUCT_TYPE_GPU_BINDLESS_LIMITS, NULL}};
		CRGPU_ADAPTER_PROPERTIES properties   = {.base = {CR_STRUCT_TYPE_GPU_ADAPTER_PROPERTIES, &bindless_limits.base}};
		CR_RESULT limits_result               = crgpu_adapter_get_properties(app->adapter, &properties);
		if (CR_FAILED(limits_result)) {
			report(target, "crgpu_adapter_get_properties (bindless limits): %s", cr_result_str(limits_result));
			return SAMPLE_EXIT_FAILURE;
		}
		max_descriptors += bindless_limits.max_sampled_images + bindless_limits.max_storage_images + bindless_limits.max_storage_buffers;
#else
		report(target, "budget_bindless_table: this build has no bindless (CRGPU_EXT_BINDLESS is 0)");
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
		report(target, "crgpu_device_create failed: %s", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	result = crgpu_command_queue_get(app->device, CRGPU_COMMAND_LIST_TYPE_DIRECT, 0, &app->direct_queue);
	if (result == CR_SUCCESS)
		result = crgpu_fence_create(app->device, CRGPU_FENCE_FLAG_NONE, 0, &app->fence);
	if (CR_FAILED(result)) {
		report(target, "the direct queue and the frames' fence: %s", cr_result_str(result));
		return SAMPLE_EXIT_FAILURE;
	}
	for (uint32_t i = 0; i < app->options.frames_in_flight; ++i) {
		const crgpu_command_allocator_desc allocator_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
		    .type = CRGPU_COMMAND_LIST_TYPE_DIRECT,
		};
		result = crgpu_command_allocator_create(app->device, &allocator_desc, &app->allocators[i]);
		if (result == CR_SUCCESS)
			result = crgpu_command_list_create(app->allocators[i], &app->lists[i]);
		if (CR_FAILED(result)) {
			report(target, "frame %u's allocator and command list: %s", i, cr_result_str(result));
			return SAMPLE_EXIT_FAILURE;
		}
	}
	if (app->options.capture_selftest_path)
		return SAMPLE_EXIT_SUCCESS;

	if (!app->headless) {
		const int surface = create_surface(app, target);
		if (surface != SAMPLE_EXIT_SUCCESS)
			return surface;
		uint32_t scalings = 0;
		result            = crgpu_surface_get_present_scalings(app->device, app->surface, &scalings);
		if (CR_FAILED(result)) {
			report(target, "crgpu_surface_get_present_scalings failed: %s", cr_result_str(result));
			return SAMPLE_EXIT_FAILURE;
		}
		if (!(scalings & app->options.present_scaling)) {
			report(target, "The surface doesn't take the --scaling asked for (it takes:%s%s%s)",
			       (scalings & CRGPU_PRESENT_SCALING_ONE_TO_ONE) ? " one-to-one" : "", (scalings & CRGPU_PRESENT_SCALING_STRETCH) ? " stretch" : "",
			       (scalings & CRGPU_PRESENT_SCALING_ASPECT_FIT) ? " aspect-fit" : "");
			return SAMPLE_EXIT_FEATURE_MISSING;
		}
	}
	if (!create_swap_chain(app)) {
		report(target, "the back buffers couldn't be made");
		return SAMPLE_EXIT_FAILURE;
	}
	printf("Back buffers: %ux%u, window %ux%u\n", app->width, app->height, app->options.window_width, app->options.window_height);
	return SAMPLE_EXIT_SUCCESS;
}

static void destroy_everything(sample_app *app) {
	if (app->direct_queue) {
		sample_wait_idle(app);
		crgpu_command_queue_wait_idle(app->direct_queue);
	}
	if (app->initialized && app->callbacks->destroy)
		app->callbacks->destroy(app, app->user);
	destroy_one_time(app);
	for (uint32_t i = 0; i < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++i) {
		crgpu_command_list_destroy(app->lists[i]);
		crgpu_command_allocator_destroy(app->allocators[i]);
	}
	crgpu_fence_destroy(app->fence);
	destroy_swap_chain(app);
	crgpu_surface_destroy(app->surface);
	crgpu_device_destroy(app->device);
	crgpu_instance_destroy(app->instance);
}

// Calls the entry, makes the app and parses the arguments into it. On
// failure *out_app is NULL.
static int start_app(sample_entry_fn entry_fn, report_target *target, int argc, char **argv, sample_app **out_app) {
	*out_app = NULL;
	sample_entry entry;
	memset(&entry, 0, sizeof(entry));
	if (!entry_fn || entry_fn(&entry) != SAMPLE_EXIT_SUCCESS || !entry.desc || !entry.callbacks || !entry.callbacks->render) {
		report(target, "the sample's entry gave no sample");
		return SAMPLE_EXIT_FAILURE;
	}
	sample_app *app = (sample_app *) calloc(1, sizeof(sample_app));
	if (!app) {
		report(target, "out of memory for the sample");
		return SAMPLE_EXIT_FAILURE;
	}
	app->desc                     = entry.desc;
	app->callbacks                = entry.callbacks;
	app->user                     = entry.user;
	app->options.device_index     = UINT32_MAX;
	app->options.frames_in_flight = 2;
	app->options.window_width     = entry.desc->width;
	app->options.window_height    = entry.desc->height;
	app->options.present_scaling  = CRGPU_PRESENT_SCALING_ONE_TO_ONE;
	const int exit_code           = parse_arguments(app, target, argc, argv);
	if (exit_code != SAMPLE_EXIT_SUCCESS) {
		free(app);
		return exit_code;
	}
	app->active_keys = active_keys(entry.desc, argc, argv);
	*out_app = app;
	return SAMPLE_EXIT_SUCCESS;
}

int sample_host_parse(sample_entry_fn entry_fn, int argc, char **argv, sample_options *out_options, char *reason, size_t reason_size) {
	memset(out_options, 0, sizeof(*out_options));
	report_target target = {reason, reason_size};
	if (reason && reason_size > 0)
		reason[0] = '\0';
	sample_app *app     = NULL;
	const int exit_code = start_app(entry_fn, &target, argc, argv, &app);
	if (exit_code != SAMPLE_EXIT_SUCCESS)
		return exit_code;
	*out_options = app->options;
	free(app);
	return SAMPLE_EXIT_SUCCESS;
}

int sample_host_check(sample_entry_fn entry_fn, const sample_host_desc *host, char *reason, size_t reason_size) {
	report_target target = {reason, reason_size};
	if (reason && reason_size > 0)
		reason[0] = '\0';
	char *argv[1]       = {"sample"};
	sample_app *app     = NULL;
	int exit_code       = start_app(entry_fn, &target, 1, argv, &app);
	if (exit_code != SAMPLE_EXIT_SUCCESS)
		return exit_code;
	app->host     = *host;
	app->headless = !host->create_surface && !host->window_handle;
	if ((app->desc->needs & ~host->has) & SAMPLE_HOST_NEEDS_FULLSCREEN) {
		report(&target, "the sample needs a window that goes full screen, which this host hasn't");
		exit_code = SAMPLE_EXIT_FEATURE_MISSING;
	}
	const CR_ALLOCATOR gpu_allocator = cr_allocator_system();
	if (exit_code == SAMPLE_EXIT_SUCCESS) {
		const crgpu_instance_desc instance_desc = {
		    .base             = {CR_STRUCT_TYPE_GPU_INSTANCE_DESC, NULL},
		    .allocator        = &gpu_allocator,
		    .application_name    = app->desc->name,
		    .application_version = 1,
		    .engine_name         = "CrGPUSamples",
		    .engine_version      = 1,
		};
		const CR_RESULT result = crgpu_instance_create(&instance_desc, &app->instance);
		if (CR_FAILED(result)) {
			report(&target, "crgpu_instance_create failed: %s", cr_result_str(result));
			exit_code = SAMPLE_EXIT_FAILURE;
		}
	}
	if (exit_code == SAMPLE_EXIT_SUCCESS)
		exit_code = choose_adapter(app, &target, app->desc->required_features | (app->headless ? 0 : CRGPU_FEATURE_PRESENT));
	crgpu_instance_destroy(app->instance);
	free(app);
	return exit_code;
}

int sample_host_create(sample_entry_fn entry_fn, const sample_host_desc *host, int argc, char **argv, sample_app **out_app, char *reason,
                       size_t reason_size) {
	*out_app = NULL;
	report_target target_storage = {reason, reason_size};
	report_target *target        = &target_storage;
	if (reason && reason_size > 0)
		reason[0] = '\0';

	sample_app *app = NULL;
	int exit_code   = start_app(entry_fn, target, argc, argv, &app);
	if (exit_code != SAMPLE_EXIT_SUCCESS)
		return exit_code;
	// The paths the options name, copied out of argv.
	const char *paths[2]  = {app->options.capture_path, app->options.capture_selftest_path};
	char *copies[2]       = {app->capture_path, app->capture_selftest_path};
	const char **kept[2]  = {&app->options.capture_path, &app->options.capture_selftest_path};
	for (int i = 0; i < 2; ++i) {
		if (!paths[i])
			continue;
		if (strlen(paths[i]) >= SAMPLE_MAX_PATH) {
			report(target, "%s: a path of %d bytes at most", i == 0 ? "--capture" : "--capture-selftest", SAMPLE_MAX_PATH - 1);
			free(app);
			return SAMPLE_EXIT_USAGE;
		}
		strcpy(copies[i], paths[i]);
		*kept[i] = copies[i];
	}
	app->host             = *host;
	app->host.file_folder = NULL; // copied below, not kept
	app->headless         = !host->create_surface && !host->window_handle;
	app->host_width       = host->width ? host->width : app->desc->width;
	app->host_height      = host->height ? host->height : app->desc->height;
	if (!sample_file_set_folder(host->file_folder)) {
		report(target, "the files' folder's path is too long");
		exit_code = SAMPLE_EXIT_FAILURE;
	}
	if (exit_code == SAMPLE_EXIT_SUCCESS)
		exit_code = create_everything(app, target);
	if (exit_code == SAMPLE_EXIT_SUCCESS && app->options.capture_selftest_path) {
		exit_code = run_capture_selftest(app);
		if (exit_code != SAMPLE_EXIT_SUCCESS)
			report(target, "the capture selftest failed");
		destroy_everything(app);
		free(app);
		return exit_code;
	}
	if (exit_code == SAMPLE_EXIT_SUCCESS) {
		app->initialized = true;
		if (app->callbacks->init && !app->callbacks->init(app, app->user)) {
			report(target, "%s: its init failed", app->desc->name);
			exit_code = SAMPLE_EXIT_FAILURE;
		}
	}
	if (exit_code != SAMPLE_EXIT_SUCCESS) {
		destroy_everything(app);
		free(app);
		return exit_code;
	}
	*out_app = app;
	return SAMPLE_EXIT_SUCCESS;
}

void sample_host_destroy(sample_app *app) {
	if (!app)
		return;
	destroy_everything(app);
	free(app);
}
