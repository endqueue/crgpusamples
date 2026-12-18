//
// The desktop's host (sample_main, sample_framework.h): an SDL3 window over
// the host-driven calls, as Microsoft's Win32Application is over DXSample.
// It owns the window, its events and the loop; it translates SDL's keys and
// mouse to the framework's types, and runs --resize-test. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include <SDL3/SDL.h>
#include <crgpu_sdl3.h>
#include <stdio.h>
#include <string.h>

#include "sample_framework.h"

typedef struct sdl_host {
	SDL_Window *window;
	const sample_options *options;
	sample_app *app;
	// The event a scripted key is pushed as (SDL_RegisterEvents): its code
	// the key, data1 its modifiers, data2 non-NULL when down.
	Uint32 scripted_event;

	// The window's state, from its events.
	bool minimized;
	bool hidden;
	bool occluded;
	bool fullscreen;
	bool quit;
	uint64_t hidden_since_ns; // 0: visible
} sdl_host;

// ---------------------------------------------------------------------------
// The host's callbacks
// ---------------------------------------------------------------------------

static bool host_create_surface(void *user, crgpu_instance instance, crgpu_surface *out_surface) {
	sdl_host *host = (sdl_host *) user;
	*out_surface   = crgpu_create_surface_from_sdl3(instance, host->window);
	if (!*out_surface) {
		fprintf(stderr, "crgpu_create_surface_from_sdl3 failed\n");
		return false;
	}
	return true;
}

static void host_set_title(void *user, const char *title) { SDL_SetWindowTitle(((sdl_host *) user)->window, title); }

static void host_toggle_fullscreen(void *user, bool wait) {
	sdl_host *host = (sdl_host *) user;
	// Borderless fullscreen: SDL's desktop mode (a NULL display mode), which
	// keeps the desktop's resolution.
	host->fullscreen = !host->fullscreen;
	if (!SDL_SetWindowFullscreen(host->window, host->fullscreen)) {
		fprintf(stderr, "SDL_SetWindowFullscreen failed: %s\n", SDL_GetError());
		return;
	}
	if (wait && !SDL_SyncWindow(host->window))
		fprintf(stderr, "SDL_SyncWindow timed out after the fullscreen toggle\n");
}

static bool host_is_fullscreen(void *user) { return (SDL_GetWindowFlags(((sdl_host *) user)->window) & SDL_WINDOW_FULLSCREEN) != 0; }

static bool host_display_size(void *user, uint32_t *out_width, uint32_t *out_height) {
	sdl_host *host              = (sdl_host *) user;
	const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(host->window));
	if (!mode) {
		fprintf(stderr, "SDL_GetDesktopDisplayMode: %s\n", SDL_GetError());
		return false;
	}
	*out_width  = (uint32_t) ((float) mode->w * mode->pixel_density + 0.5f);
	*out_height = (uint32_t) ((float) mode->h * mode->pixel_density + 0.5f);
	return true;
}

static bool host_push_scripted_key(void *user, SAMPLE_KEY key, SAMPLE_MOD mod) {
	sdl_host *host = (sdl_host *) user;
	for (int down = 1; down >= 0; --down) {
		SDL_Event event;
		memset(&event, 0, sizeof(event));
		event.type           = host->scripted_event;
		event.user.timestamp = SDL_GetTicksNS();
		event.user.windowID  = SDL_GetWindowID(host->window);
		event.user.code      = (Sint32) key;
		event.user.data1     = (void *) (uintptr_t) mod;
		event.user.data2     = down ? (void *) host : NULL;
		if (!SDL_PushEvent(&event)) {
			fprintf(stderr, "SDL_PushEvent (a scripted key) failed: %s\n", SDL_GetError());
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// Events, translated
// ---------------------------------------------------------------------------

// SDL's key, by its meaning on the layout, as the framework's (Win32's
// virtual key); NONE for one no sample reads.
static SAMPLE_KEY translate_key(SDL_Keycode key) {
	if (key >= SDLK_A && key <= SDLK_Z)
		return SAMPLE_KEY_A + (SAMPLE_KEY) (key - SDLK_A);
	if (key >= SDLK_0 && key <= SDLK_9)
		return SAMPLE_KEY_0 + (SAMPLE_KEY) (key - SDLK_0);
	switch (key) {
	case SDLK_RETURN: return SAMPLE_KEY_RETURN;
	case SDLK_ESCAPE: return SAMPLE_KEY_ESCAPE;
	case SDLK_SPACE: return SAMPLE_KEY_SPACE;
	case SDLK_LEFT: return SAMPLE_KEY_LEFT;
	case SDLK_UP: return SAMPLE_KEY_UP;
	case SDLK_RIGHT: return SAMPLE_KEY_RIGHT;
	case SDLK_DOWN: return SAMPLE_KEY_DOWN;
	// The =/+ key, unshifted or shifted, as VK_OEM_PLUS; the keypad's as VK_ADD.
	case SDLK_EQUALS:
	case SDLK_PLUS: return SAMPLE_KEY_OEM_PLUS;
	case SDLK_MINUS: return SAMPLE_KEY_OEM_MINUS;
	case SDLK_KP_PLUS: return SAMPLE_KEY_ADD;
	case SDLK_KP_MINUS: return SAMPLE_KEY_SUBTRACT;
	default: return SAMPLE_KEY_NONE;
	}
}

static SAMPLE_MOD translate_mod(SDL_Keymod mod) {
	SAMPLE_MOD out = SAMPLE_MOD_NONE;
	if (mod & SDL_KMOD_SHIFT)
		out |= SAMPLE_MOD_SHIFT;
	if (mod & SDL_KMOD_CTRL)
		out |= SAMPLE_MOD_CONTROL;
	if (mod & SDL_KMOD_ALT)
		out |= SAMPLE_MOD_ALT;
	return out;
}

static SAMPLE_BUTTON translate_button(Uint8 button) {
	switch (button) {
	case SDL_BUTTON_LEFT: return SAMPLE_BUTTON_LEFT;
	case SDL_BUTTON_MIDDLE: return SAMPLE_BUTTON_MIDDLE;
	case SDL_BUTTON_RIGHT: return SAMPLE_BUTTON_RIGHT;
	default: return SAMPLE_BUTTON_NONE;
	}
}

// The window's size in pixels, for the framework.
static void send_size(sdl_host *host) {
	int width  = 0;
	int height = 0;
	if (!SDL_GetWindowSizeInPixels(host->window, &width, &height)) {
		fprintf(stderr, "SDL_GetWindowSizeInPixels failed: %s\n", SDL_GetError());
		return;
	}
	sample_host_resize(host->app, width > 0 ? (uint32_t) width : 0u, height > 0 ? (uint32_t) height : 0u);
}

static void handle_event(sdl_host *host, const SDL_Event *event) {
	if (event->type == host->scripted_event) {
		const sample_key_event key = {
		    .key      = (SAMPLE_KEY) event->user.code,
		    .mod      = (SAMPLE_MOD) (uintptr_t) event->user.data1,
		    .down     = event->user.data2 != NULL,
		    .scripted = true,
		};
		sample_host_key(host->app, &key);
		return;
	}
	switch (event->type) {
	case SDL_EVENT_QUIT:
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED: host->quit = true; break;
	case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: send_size(host); break;
	case SDL_EVENT_WINDOW_MINIMIZED: host->minimized = true; break;
	case SDL_EVENT_WINDOW_RESTORED:
	case SDL_EVENT_WINDOW_MAXIMIZED: host->minimized = false; break;
	case SDL_EVENT_WINDOW_HIDDEN: host->hidden = true; break;
	case SDL_EVENT_WINDOW_SHOWN: host->hidden = false; break;
	case SDL_EVENT_WINDOW_OCCLUDED: host->occluded = true; break;
	case SDL_EVENT_WINDOW_EXPOSED: host->occluded = false; break;
	case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: host->fullscreen = true; break;
	case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: host->fullscreen = false; break;
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP: {
		const sample_key_event key = {
		    .key    = translate_key(event->key.key),
		    .mod    = translate_mod(event->key.mod),
		    .down   = event->key.down,
		    .repeat = event->key.repeat,
		};
		sample_host_key(host->app, &key);
		break;
	}
	case SDL_EVENT_MOUSE_MOTION: {
		const sample_pointer_event pointer = {
		    .type = SAMPLE_POINTER_MOVE,
		    .x    = event->motion.x,
		    .y    = event->motion.y,
		    .dx   = event->motion.xrel,
		    .dy   = event->motion.yrel,
		};
		sample_host_pointer(host->app, &pointer);
		break;
	}
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP: {
		const sample_pointer_event pointer = {
		    .type   = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? SAMPLE_POINTER_DOWN : SAMPLE_POINTER_UP,
		    .button = translate_button(event->button.button),
		    .x      = event->button.x,
		    .y      = event->button.y,
		};
		sample_host_pointer(host->app, &pointer);
		break;
	}
	default: break;
	}
}

static void pump_events(sdl_host *host) {
	SDL_Event event;
	while (SDL_PollEvent(&event))
		handle_event(host, &event);
}

static bool window_shown(const sdl_host *host) { return !host->minimized && !host->hidden && !host->occluded; }

// ---------------------------------------------------------------------------
// --resize-test
// ---------------------------------------------------------------------------

// Renders frames until one is done, pumping events between: a resize may
// make the next frame wait for the swap chain.
static bool render_settled_frame(sdl_host *host, const char *capture_path) {
	for (int attempt = 0; attempt < 20; ++attempt) {
		pump_events(host);
		const SAMPLE_FRAME_RESULT status = sample_host_frame_captured(host->app, capture_path);
		if (status == SAMPLE_FRAME_FAILED)
			return false;
		if (status == SAMPLE_FRAME_DONE)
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

static int run_resize_test(sdl_host *host) {
	// Down to 64x48 and back up, odd sizes among them. The capture, if
	// asked for, is taken at 640x360.
	static const uint32_t sizes[][2] = {{1024, 600}, {640, 360}, {333, 77}, {64, 48}, {800, 450}, {1280, 720}};
	bool all_equal                    = true;
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
		if (!SDL_SetWindowSize(host->window, (int) sizes[i][0], (int) sizes[i][1]))
			fprintf(stderr, "SDL_SetWindowSize(%u, %u) failed: %s\n", sizes[i][0], sizes[i][1], SDL_GetError());
		if (!SDL_SyncWindow(host->window))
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
			pump_events(host);
			SDL_GetWindowSizeInPixels(host->window, &reached_width, &reached_height);
			if (((uint32_t) reached_width == sizes[i][0] && (uint32_t) reached_height == sizes[i][1]) || SDL_GetTicks() > asked_at + 2000)
				break;
			if (!asked_again && SDL_GetTicks() > asked_at + 500) {
				printf("resize test: %ux%u not applied after 500 ms; asked again\n", sizes[i][0], sizes[i][1]);
				SDL_SetWindowSize(host->window, (int) sizes[i][0], (int) sizes[i][1]);
				SDL_SyncWindow(host->window);
				asked_again = true;
			}
			SDL_Delay(10);
		}
		if ((uint32_t) reached_width != sizes[i][0] || (uint32_t) reached_height != sizes[i][1])
			printf("resize test: the window stayed %dx%d after asking for %ux%u for 2 s\n", reached_width, reached_height, sizes[i][0], sizes[i][1]);
		const char *capture = (host->options->capture_path && sizes[i][0] == 640) ? host->options->capture_path : NULL;
		for (int frame = 0; frame < 3; ++frame)
			if (!render_settled_frame(host, frame == 2 ? capture : NULL))
				return SAMPLE_EXIT_FAILURE;
		int pixel_width  = 0;
		int pixel_height = 0;
		SDL_GetWindowSizeInPixels(host->window, &pixel_width, &pixel_height);
		const uint32_t width  = sample_width(host->app);
		const uint32_t height = sample_height(host->app);
		const bool equal      = width == (uint32_t) pixel_width && height == (uint32_t) pixel_height;
		printf("resize test: asked %ux%u, window %dx%d pixels, swap chain %ux%u: %s\n", sizes[i][0], sizes[i][1], pixel_width, pixel_height, width,
		       height, equal ? "equal" : "DIFFERENT");
		all_equal = all_equal && equal;
	}
	// Last, with no frame rendered after it: minimise and restore, and what
	// SDL reports of them (Wayland's xdg-shell may report no minimised state
	// and refuse a programmatic restore).
	const bool minimized = SDL_MinimizeWindow(host->window);
	SDL_SyncWindow(host->window);
	const bool restored = SDL_RestoreWindow(host->window);
	SDL_SyncWindow(host->window);
	const Uint64 until = SDL_GetTicks() + 500;
	printf("resize test: SDL_MinimizeWindow %s, SDL_RestoreWindow %s; events:", minimized ? "accepted" : "refused", restored ? "accepted" : "refused");
	while (SDL_GetTicks() < until) {
		SDL_Event event;
		while (SDL_PollEvent(&event)) {
			const char *name = event_name(event.type);
			if (name)
				printf(" %s", name);
			handle_event(host, &event);
		}
		SDL_Delay(10);
	}
	printf("\n");
	return all_equal ? SAMPLE_EXIT_SUCCESS : SAMPLE_EXIT_FAILURE;
}

// ---------------------------------------------------------------------------
// The loop
// ---------------------------------------------------------------------------

static int run_loop(sdl_host *host) {
	const bool deterministic = sample_is_deterministic(host->app);
	for (;;) {
		pump_events(host);
		if (host->quit)
			return SAMPLE_EXIT_SUCCESS;
		const uint64_t now_ns = SDL_GetTicksNS();
		// Nothing is presented while the window isn't shown. A run that must
		// finish waits a while for it, then says so.
		if (!window_shown(host)) {
			if (deterministic) {
				if (host->hidden_since_ns == 0)
					host->hidden_since_ns = now_ns;
				else if (now_ns - host->hidden_since_ns > (uint64_t) SAMPLE_HIDDEN_WAIT_MS * 1000000ull) {
					fprintf(stderr, "The window stayed %s for %d ms: not run\n",
					        host->minimized ? "minimised" : host->hidden ? "hidden" : "occluded", SAMPLE_HIDDEN_WAIT_MS);
					return SAMPLE_EXIT_WINDOW_HIDDEN;
				}
			}
			SDL_WaitEventTimeout(NULL, 50);
			continue;
		}
		host->hidden_since_ns = 0;
		switch (sample_host_frame(host->app, now_ns)) {
		case SAMPLE_FRAME_DONE: break;
		case SAMPLE_FRAME_SKIPPED: SDL_WaitEventTimeout(NULL, 10); break;
		case SAMPLE_FRAME_FINISHED: return SAMPLE_EXIT_SUCCESS;
		default: return SAMPLE_EXIT_FAILURE;
		}
	}
}

int sample_main(sample_entry_fn entry, int argc, char **argv) {
	sample_options options;
	int exit_code = sample_host_parse(entry, argc, argv, &options, NULL, 0);
	if (exit_code != SAMPLE_EXIT_SUCCESS)
		return exit_code;
	sample_entry described;
	memset(&described, 0, sizeof(described));
	entry(&described);

	if (!SDL_Init(SDL_INIT_VIDEO)) {
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return SAMPLE_EXIT_FAILURE;
	}
	sdl_host host;
	memset(&host, 0, sizeof(host));
	host.options        = &options;
	host.scripted_event = SDL_RegisterEvents(1);
	if (host.scripted_event == 0) {
		fprintf(stderr, "SDL_RegisterEvents failed: %s\n", SDL_GetError());
		SDL_Quit();
		return SAMPLE_EXIT_FAILURE;
	}
	const SDL_WindowFlags flags = (described.desc->resizable && !options.scaling_given) ? SDL_WINDOW_RESIZABLE : 0;
	host.window = SDL_CreateWindow(described.desc->name, (int) options.window_width, (int) options.window_height, flags);
	if (!host.window) {
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		SDL_Quit();
		return SAMPLE_EXIT_FAILURE;
	}
	int pixel_width  = 0;
	int pixel_height = 0;
	SDL_GetWindowSizeInPixels(host.window, &pixel_width, &pixel_height);

	const sample_host_desc host_desc = {
	    .user              = &host,
	    .create_surface    = host_create_surface,
	    .width             = pixel_width > 0 ? (uint32_t) pixel_width : 0u,
	    .height            = pixel_height > 0 ? (uint32_t) pixel_height : 0u,
	    .file_folder       = SDL_GetBasePath(),
	    .has               = SAMPLE_HOST_NEEDS_FULLSCREEN,
	    .set_title         = host_set_title,
	    .toggle_fullscreen = host_toggle_fullscreen,
	    .is_fullscreen     = host_is_fullscreen,
	    .display_size      = host_display_size,
	    .push_scripted_key = host_push_scripted_key,
	};
	// --capture-selftest runs inside sample_host_create, with no app after.
	exit_code = sample_host_create(entry, &host_desc, argc, argv, &host.app, NULL, 0);
	if (exit_code == SAMPLE_EXIT_SUCCESS && host.app) {
		if (options.resize_test)
			exit_code = run_resize_test(&host);
		else
			exit_code = run_loop(&host);
	}
	sample_host_destroy(host.app);
	SDL_DestroyWindow(host.window);
	SDL_Quit();
	return exit_code;
}
