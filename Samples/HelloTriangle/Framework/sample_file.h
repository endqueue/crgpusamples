//
// Files next to the executable: what a sample loads (meshes, textures) is
// copied beside it by its build.
//
// Part of the framework: one source in crgpusamples/Framework/, copied into
// each sample; never edit a copy.
//

#ifndef SAMPLE_FILE_H
#define SAMPLE_FILE_H

#include <stdbool.h>
#include <stdint.h>

// Reads the whole of `name`, a file next to the executable, into memory the
// caller frees with sample_file_free. Its size is written to *out_size.
// False, printed with the file's path, if it can't be opened, its size
// can't be read, or a read comes up short.
bool sample_file_read(const char *name, void **out_data, uint64_t *out_size);

void sample_file_free(void *data);

// Whether `size` bytes at `offset` lie within a file of `file_size` bytes,
// computed so nothing wraps; prints the file's name and what was asked when
// they don't. Every parser checks each count, index and offset with it.
bool sample_file_range(const char *name, uint64_t file_size, uint64_t offset, uint64_t size, const char *what);

#endif
