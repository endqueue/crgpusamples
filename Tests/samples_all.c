//
// Every sample this build has, in one binary (card S122, SAMPLES_TODO.md
// M7a, the single-binary form): the framework's core built once, each
// sample's entry, each run head-less through the host-driven calls for a
// few frames, one at a time. A sample the head-less host can't run (it
// needs a window, or a feature the adapter lacks) is listed unavailable
// with its reason, never a failure.
//
// Usage: samples_all [--frames N] [--capture-dir DIR] [sample...]
// Exit: 0 every sample ran or was unavailable; 1 one failed; 2 bad usage.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "samples_all.h"

int main(int argc, char **argv) {
	const char *frames      = "3";
	const char *capture_dir = NULL;
	int first_name          = argc;
	for (int i = 1; i < argc; ++i) {
		if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
			frames = argv[++i];
		} else if (strcmp(argv[i], "--capture-dir") == 0 && i + 1 < argc) {
			capture_dir = argv[++i];
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "usage: samples_all [--frames N] [--capture-dir DIR] [sample...]\n");
			return 2;
		} else {
			first_name = i;
			break;
		}
	}
	int failed      = 0;
	int ran         = 0;
	int unavailable = 0;
	for (unsigned s = 0; s < samples_all_count; ++s) {
		const samples_all_sample *sample = &samples_all_list[s];
		if (first_name < argc) {
			bool named = false;
			for (int i = first_name; i < argc; ++i)
				named = named || strcmp(argv[i], sample->name) == 0;
			if (!named)
				continue;
		}
		char capture[1024];
		char *run_argv[6] = {(char *) sample->name, "--frames", (char *) frames, NULL, NULL, NULL};
		int run_argc      = 3;
		if (capture_dir) {
			snprintf(capture, sizeof(capture), "%s/%s.png", capture_dir, sample->name);
			run_argv[3] = "--capture";
			run_argv[4] = capture;
			run_argc    = 5;
		}
		const sample_host_desc host = {.file_folder = sample->file_folder};
		char reason[SAMPLE_REASON_SIZE];
		sample_app *app = NULL;
		const int code  = sample_host_create(sample->entry, &host, run_argc, run_argv, &app, reason, sizeof(reason));
		if (code == SAMPLE_EXIT_FEATURE_MISSING) {
			printf("UNAVAILABLE %s: %s\n", sample->name, reason);
			++unavailable;
			continue;
		}
		if (code != SAMPLE_EXIT_SUCCESS) {
			printf("FAIL        %s: %s\n", sample->name, reason);
			++failed;
			continue;
		}
		SAMPLE_FRAME_RESULT result = SAMPLE_FRAME_DONE;
		uint64_t frames_done       = 0;
		for (int i = 0; i < 1000000 && result != SAMPLE_FRAME_FINISHED && result != SAMPLE_FRAME_FAILED; ++i) {
			result = sample_host_frame(app, 0);
			if (result == SAMPLE_FRAME_DONE || result == SAMPLE_FRAME_FINISHED)
				++frames_done;
		}
		sample_host_destroy(app);
		if (result == SAMPLE_FRAME_FINISHED) {
			printf("PASS        %s: %llu frames head-less\n", sample->name, (unsigned long long) frames_done);
			++ran;
		} else {
			printf("FAIL        %s: frame %llu failed\n", sample->name, (unsigned long long) frames_done);
			++failed;
		}
	}
	printf("samples_all: %d ran, %d unavailable, %d failed\n", ran, unavailable, failed);
	return failed ? 1 : 0;
}
