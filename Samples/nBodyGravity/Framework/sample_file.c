//
// Files next to the executable: see sample_file.h. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The folder's path, with its separator: the process's one (set by the
// host's sample_host_create, one sample at a time).
static char file_folder[4096];

bool sample_file_set_folder(const char *folder) {
	if (!folder)
		folder = "";
	const size_t length = strlen(folder);
	if (length >= sizeof(file_folder)) {
		fprintf(stderr, "sample_file_set_folder: the folder's path is too long (%zu bytes)\n", length);
		return false;
	}
	memcpy(file_folder, folder, length + 1);
	return true;
}

bool sample_file_read(const char *name, void **out_data, uint64_t *out_size) {
	*out_data = NULL;
	*out_size = 0;
	char path[4096 + 256];
	const int length = snprintf(path, sizeof(path), "%s%s", file_folder, name);
	if (length < 0 || (size_t) length >= sizeof(path)) {
		fprintf(stderr, "%s: the path is too long\n", name);
		return false;
	}
	FILE *file = fopen(path, "rb");
	if (!file) {
		fprintf(stderr, "%s: can't be opened\n", path);
		return false;
	}
	long size = -1;
	if (fseek(file, 0, SEEK_END) == 0)
		size = ftell(file);
	if (size < 0 || fseek(file, 0, SEEK_SET) != 0 || (unsigned long) size > (unsigned long) (SIZE_MAX - 1u)) {
		fprintf(stderr, "%s: its size can't be read\n", path);
		fclose(file);
		return false;
	}
	// One byte more than the file, so an empty file is still a block.
	void *data = malloc((size_t) size + 1u);
	if (!data) {
		fprintf(stderr, "%s: out of memory for %ld bytes\n", path, size);
		fclose(file);
		return false;
	}
	const size_t read = fread(data, 1, (size_t) size, file);
	fclose(file);
	if (read != (size_t) size) {
		fprintf(stderr, "%s: read %zu of its %ld bytes\n", path, read, size);
		free(data);
		return false;
	}
	*out_data = data;
	*out_size = (uint64_t) size;
	return true;
}

void sample_file_free(void *data) { free(data); }

bool sample_file_range(const char *name, uint64_t file_size, uint64_t offset, uint64_t size, const char *what) {
	if (offset > file_size || size > file_size - offset) {
		fprintf(stderr, "%s: %s (%llu bytes at %llu) runs past the file's %llu bytes\n", name, what, (unsigned long long) size,
		        (unsigned long long) offset, (unsigned long long) file_size);
		return false;
	}
	return true;
}
