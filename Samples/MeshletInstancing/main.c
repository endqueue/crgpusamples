//
// Carrottus GPU port of D3D12MeshShaders/MeshletInstancing from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight, the camera) - see
// ../../README.md. A mesh shader pipeline has no input assembler, so no
// instancing of its own: the sample draws a cube of instances of one
// meshlet model (ToyRobot.bin, copied unchanged from the original) by
// launching a threadgroup per meshlet per instance, and packs as many
// instances of each subset's last, under-filled meshlet as fit into one
// threadgroup (shaders/meshlet_mesh.slang says how).
//
// + and - grow and shrink the cube (the "instance level": (2 * level + 1)^3
// instances, 0 to 16), Space switches the meshlet colours off and on; WASD,
// the arrow keys and the mouse move the camera. --level N starts at level N.
//
// The dispatches: crgpu.h allows a mesh dispatch at most 1024 groups in all
// (every Metal 3 GPU's mesh grid), where the original batches up to 65536,
// so each dispatch takes as many whole instances as fit in 1024 groups.
//
// Per frame in flight: the globals' uniform buffer and the set naming it.
// The instances are uploaded when the level changes, with no frame in
// flight (sample_wait_idle), into one storage buffer every frame reads.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_camera.h"
#include "sample_file.h"
#include "sample_framework.h"

// The shaders, Slang built into each format and embedded at build time
// (../../cmake/crgpusamples_shader.cmake).
#include "meshlet_mesh.shader.h"
#include "scene_frag.shader.h"

#define SAMPLE_PI 3.14159265358979323846f

// The meshlet generator's limits (shaders/meshlet_mesh.slang).
#define MAX_VERTICES 64u
#define MAX_PRIMITIVES 126u
// crgpu_command_list_dispatch_mesh's rule on every backend: the group
// counts' product at most 1024.
#define MAX_GROUPS_PER_DISPATCH 1024u
// The largest --level and + reach: 33^3 = 35,937 instances.
#define MAX_INSTANCE_LEVEL 16u

// ToyRobot.bin's format, Microsoft's Model.h and Model.cpp (MeshletRender's
// too): a FileHeader, then mesh_count FileMeshHeaders, accessor_count
// FileAccessors, buffer_view_count FileBufferViews and buffer_size bytes of
// data. A mesh header's fields are accessor indices; each accessor names a
// buffer view.
#define MESHLET_FILE_PROLOG 0x4D53484Cu // 'MSHL'
#define MESHLET_ATTRIBUTE_POSITION 0u
#define MESHLET_INVALID_ACCESSOR 0xFFFFFFFFu

typedef struct FileHeader {
	uint32_t prolog;
	uint32_t version;
	uint32_t mesh_count;
	uint32_t accessor_count;
	uint32_t buffer_view_count;
	uint32_t buffer_size;
} FileHeader;

typedef struct FileMeshHeader {
	uint32_t indices;
	uint32_t index_subsets;
	uint32_t attributes[5]; // Position, Normal, TexCoord, Tangent, Bitangent
	uint32_t meshlets;
	uint32_t meshlet_subsets;
	uint32_t unique_vertex_indices;
	uint32_t primitive_indices;
	uint32_t cull_data;
} FileMeshHeader;

typedef struct FileAccessor {
	uint32_t buffer_view;
	uint32_t offset;
	uint32_t size;
	uint32_t stride;
	uint32_t count;
} FileAccessor;

typedef struct FileBufferView {
	uint32_t offset;
	uint32_t size;
} FileBufferView;

// GPU-side structs, matching shaders/meshlet_mesh.slang's reads.
typedef struct Meshlet {
	uint32_t vert_count;
	uint32_t vert_offset;
	uint32_t prim_count;
	uint32_t prim_offset;
} Meshlet;

typedef struct Subset {
	uint32_t offset;
	uint32_t count;
} Subset;

typedef struct PushConstants {
	uint32_t index_bytes;
	uint32_t meshlet_count;
	uint32_t meshlet_offset;
	uint32_t instance_count;
	uint32_t instance_offset;
} PushConstants;

typedef struct Globals {
	float view[16];
	float view_proj[16];
	uint32_t draw_meshlets;
	float _pad[3]; // a multiple of 16 bytes, for std140 and a CBV.
} Globals;

// Column major, as the shader's load_matrix reads them.
typedef struct Instance {
	float world[16];
	float world_inv_transpose[16];
} Instance;

#define ROBOT "ToyRobot.bin"
#define VERTEX_STRIDE 24u // Position and Normal, interleaved in one view

// A subset, and how it is dispatched: how many instances of its last
// meshlet share a group, and how many instances one dispatch takes.
typedef struct SubsetDraw {
	Subset subset;
	uint32_t pack_count;
	uint32_t instances_per_dispatch;
} SubsetDraw;

// The mesh's data, as the file holds it.
typedef struct MeshData {
	const uint8_t *blob;
	uint64_t blob_size;
	uint32_t index_bytes;
	uint64_t offsets[4]; // vertices, meshlets, unique vertex indices, primitive indices
	uint64_t sizes[4];
	SubsetDraw *subsets;
	uint32_t subset_count;
	float bounding_radius;
} MeshData;

// A mesh header's accessor resolved to its buffer view's byte range in the
// data, every index and range checked against the file.
static bool resolve_buffer_view(const FileHeader *header, const FileAccessor *accessors, const FileBufferView *views, uint64_t blob_size,
                                uint32_t accessor_index, const char *what, uint64_t *out_offset, uint64_t *out_size) {
	if (accessor_index == MESHLET_INVALID_ACCESSOR || accessor_index >= header->accessor_count) {
		fprintf(stderr, ROBOT ": %s: accessor %u of %u\n", what, accessor_index, header->accessor_count);
		return false;
	}
	const uint32_t view = accessors[accessor_index].buffer_view;
	if (view >= header->buffer_view_count) {
		fprintf(stderr, ROBOT ": %s: buffer view %u of %u\n", what, view, header->buffer_view_count);
		return false;
	}
	if (views[view].size == 0 || !sample_file_range(ROBOT, blob_size, views[view].offset, views[view].size, what))
		return false;
	*out_offset = views[view].offset;
	*out_size   = views[view].size;
	return true;
}

static uint32_t read_u32(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}

// The bounding sphere's radius, as DirectXMath's BoundingSphere::
// CreateFromPoints makes it (the original's spacing): the farthest apart of
// the extreme points along x, y and z as a first sphere, grown to take in
// every point outside it.
static float bounding_radius(const uint8_t *vertices, uint32_t count) {
	float p[3];
	float min_p[3][3], max_p[3][3];
	memcpy(p, vertices, sizeof(p));
	for (int a = 0; a < 3; ++a) {
		memcpy(min_p[a], p, sizeof(p));
		memcpy(max_p[a], p, sizeof(p));
	}
	for (uint32_t i = 0; i < count; ++i) {
		memcpy(p, vertices + (uint64_t) i * VERTEX_STRIDE, sizeof(p));
		for (int a = 0; a < 3; ++a) {
			if (p[a] < min_p[a][a])
				memcpy(min_p[a], p, sizeof(p));
			if (p[a] > max_p[a][a])
				memcpy(max_p[a], p, sizeof(p));
		}
	}
	float dist[3];
	for (int a = 0; a < 3; ++a) {
		const float dx = max_p[a][0] - min_p[a][0], dy = max_p[a][1] - min_p[a][1], dz = max_p[a][2] - min_p[a][2];
		dist[a]        = sqrtf(dx * dx + dy * dy + dz * dz);
	}
	const int axis = dist[0] > dist[1] ? (dist[0] > dist[2] ? 0 : 2) : (dist[1] > dist[2] ? 1 : 2);
	float center[3];
	for (int c = 0; c < 3; ++c)
		center[c] = (max_p[axis][c] + min_p[axis][c]) * 0.5f;
	float radius = dist[axis] * 0.5f;
	for (uint32_t i = 0; i < count; ++i) {
		memcpy(p, vertices + (uint64_t) i * VERTEX_STRIDE, sizeof(p));
		const float d[3] = {p[0] - center[0], p[1] - center[1], p[2] - center[2]};
		const float len  = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (len > radius) {
			radius        = (radius + len) * 0.5f;
			const float t = 1.0f - radius / len;
			for (int c = 0; c < 3; ++c)
				center[c] += t * d[c];
		}
	}
	return radius;
}

// Reads the file's one mesh, checking every count, index and range against
// the file's size, and every meshlet against the buffers it reads, since the
// mesh shader reads them unchecked: its vertex and primitive ranges, its
// counts within the generator's limits, each unique vertex index within the
// vertices and each triangle's corners within its meshlet. The subsets are
// copied out; the rest points into `file`.
static bool parse_robot(const uint8_t *file, uint64_t file_size, MeshData *out) {
	if (!sample_file_range(ROBOT, file_size, 0, sizeof(FileHeader), "the file header"))
		return false;
	FileHeader header;
	memcpy(&header, file, sizeof(header));
	if (header.prolog != MESHLET_FILE_PROLOG || header.mesh_count == 0) {
		fprintf(stderr, ROBOT ": not a meshlet file (prolog 0x%08x, %u meshes)\n", header.prolog, header.mesh_count);
		return false;
	}
	// The original draws every mesh of its file; ToyRobot.bin has one, and
	// this port draws one.
	if (header.mesh_count != 1) {
		fprintf(stderr, ROBOT ": %u meshes; this sample draws a file of one\n", header.mesh_count);
		return false;
	}
	const uint64_t meshes_offset    = sizeof(FileHeader);
	const uint64_t accessors_offset = meshes_offset + (uint64_t) header.mesh_count * sizeof(FileMeshHeader);
	const uint64_t views_offset     = accessors_offset + (uint64_t) header.accessor_count * sizeof(FileAccessor);
	const uint64_t blob_offset      = views_offset + (uint64_t) header.buffer_view_count * sizeof(FileBufferView);
	if (!sample_file_range(ROBOT, file_size, meshes_offset, blob_offset - meshes_offset, "the mesh, accessor and buffer view tables") ||
	    !sample_file_range(ROBOT, file_size, blob_offset, header.buffer_size, "the data"))
		return false;
	// 4-byte fields after a 24-byte header: aligned for their structs wherever
	// the file's own buffer is (malloc's).
	const FileMeshHeader *mesh       = (const FileMeshHeader *) (file + meshes_offset);
	const FileAccessor *accessors    = (const FileAccessor *) (file + accessors_offset);
	const FileBufferView *views      = (const FileBufferView *) (file + views_offset);
	out->blob                        = file + blob_offset;
	out->blob_size                   = header.buffer_size;
	const uint32_t fields[4]         = {mesh->attributes[MESHLET_ATTRIBUTE_POSITION], mesh->meshlets, mesh->unique_vertex_indices, mesh->primitive_indices};
	static const char *const what[4] = {"the vertices", "the meshlets", "the unique vertex indices", "the primitive indices"};
	for (int i = 0; i < 4; ++i)
		if (!resolve_buffer_view(&header, accessors, views, out->blob_size, fields[i], what[i], &out->offsets[i], &out->sizes[i]))
			return false;
	if (mesh->indices >= header.accessor_count || (accessors[mesh->indices].size != 2 && accessors[mesh->indices].size != 4)) {
		fprintf(stderr, ROBOT ": the indices' accessor (%u of %u) gives no index size of 2 or 4\n", mesh->indices, header.accessor_count);
		return false;
	}
	out->index_bytes = accessors[mesh->indices].size;
	// Position and Normal, interleaved at 24 bytes, as the shader reads them.
	const FileAccessor *position = &accessors[mesh->attributes[MESHLET_ATTRIBUTE_POSITION]];
	if (position->stride != VERTEX_STRIDE || position->offset != 0 || out->sizes[0] % VERTEX_STRIDE != 0) {
		fprintf(stderr, ROBOT ": the positions are at stride %u, offset %u; the shader reads Position and Normal interleaved at 24 bytes\n",
		        position->stride, position->offset);
		return false;
	}
	const uint64_t vertex_count  = out->sizes[0] / VERTEX_STRIDE;
	const uint64_t meshlet_count = out->sizes[1] / sizeof(Meshlet);
	const uint64_t unique_count  = out->sizes[2] / out->index_bytes;
	const uint64_t prim_count    = out->sizes[3] / 4u;
	if (vertex_count == 0 || vertex_count > UINT32_MAX) {
		fprintf(stderr, ROBOT ": %llu vertices\n", (unsigned long long) vertex_count);
		return false;
	}
	out->bounding_radius = bounding_radius(out->blob + out->offsets[0], (uint32_t) vertex_count);

	const uint8_t *meshlets = out->blob + out->offsets[1];
	const uint8_t *uniques  = out->blob + out->offsets[2];
	const uint8_t *prims    = out->blob + out->offsets[3];
	for (uint64_t i = 0; i < meshlet_count; ++i) {
		Meshlet m;
		memcpy(&m, meshlets + i * sizeof(Meshlet), sizeof(m));
		if (m.vert_count == 0 || m.vert_count > MAX_VERTICES || m.prim_count == 0 || m.prim_count > MAX_PRIMITIVES ||
		    (uint64_t) m.vert_offset + m.vert_count > unique_count || (uint64_t) m.prim_offset + m.prim_count > prim_count) {
			fprintf(stderr, ROBOT ": meshlet %llu (%u vertices from %u, %u triangles from %u) outside the limits (%u, %u) or the buffers (%llu, %llu)\n",
			        (unsigned long long) i, m.vert_count, m.vert_offset, m.prim_count, m.prim_offset, MAX_VERTICES, MAX_PRIMITIVES,
			        (unsigned long long) unique_count, (unsigned long long) prim_count);
			return false;
		}
		for (uint32_t v = 0; v < m.vert_count; ++v) {
			const uint64_t at    = (uint64_t) m.vert_offset + v;
			const uint32_t index = out->index_bytes == 4 ? read_u32(uniques + at * 4u)
			                                             : (uint32_t) (uniques[at * 2u] | ((uint32_t) uniques[at * 2u + 1u] << 8));
			if (index >= vertex_count) {
				fprintf(stderr, ROBOT ": meshlet %llu's vertex %u is %u, past the %llu vertices\n", (unsigned long long) i, v, index,
				        (unsigned long long) vertex_count);
				return false;
			}
		}
		for (uint32_t t = 0; t < m.prim_count; ++t) {
			const uint32_t packed = read_u32(prims + ((uint64_t) m.prim_offset + t) * 4u);
			if ((packed & 0x3FFu) >= m.vert_count || ((packed >> 10) & 0x3FFu) >= m.vert_count || ((packed >> 20) & 0x3FFu) >= m.vert_count) {
				fprintf(stderr, ROBOT ": meshlet %llu's triangle %u names a vertex past its %u\n", (unsigned long long) i, t, m.vert_count);
				return false;
			}
		}
	}

	uint64_t subsets_offset = 0;
	uint64_t subsets_size   = 0;
	if (!resolve_buffer_view(&header, accessors, views, out->blob_size, mesh->meshlet_subsets, "the meshlet subsets", &subsets_offset, &subsets_size))
		return false;
	out->subset_count = (uint32_t) (subsets_size / sizeof(Subset));
	out->subsets      = (SubsetDraw *) calloc(out->subset_count ? out->subset_count : 1u, sizeof(SubsetDraw));
	if (!out->subsets) {
		fprintf(stderr, ROBOT ": no memory for %u subsets\n", out->subset_count);
		return false;
	}
	for (uint32_t i = 0; i < out->subset_count; ++i) {
		SubsetDraw *draw = &out->subsets[i];
		memcpy(&draw->subset, out->blob + subsets_offset + (uint64_t) i * sizeof(Subset), sizeof(Subset));
		if (draw->subset.count == 0 || (uint64_t) draw->subset.offset + draw->subset.count > meshlet_count) {
			fprintf(stderr, ROBOT ": subset %u (%u meshlets from %u) empty or past the %llu meshlets\n", i, draw->subset.count, draw->subset.offset,
			        (unsigned long long) meshlet_count);
			return false;
		}
		// The original's GetLastMeshletPackCount.
		Meshlet last;
		memcpy(&last, meshlets + ((uint64_t) draw->subset.offset + draw->subset.count - 1u) * sizeof(Meshlet), sizeof(last));
		const uint32_t by_vertices = MAX_VERTICES / last.vert_count, by_primitives = MAX_PRIMITIVES / last.prim_count;
		draw->pack_count           = by_vertices < by_primitives ? by_vertices : by_primitives;
		// The most instances whose groups, (count - 1) a whole meshlet each
		// and the packed last meshlets', fit in one dispatch: integers, where
		// the original divides in floats.
		for (uint32_t n = 1; n <= MAX_GROUPS_PER_DISPATCH; ++n) {
			const uint64_t groups = (uint64_t) (draw->subset.count - 1u) * n + (n + draw->pack_count - 1u) / draw->pack_count;
			if (groups > MAX_GROUPS_PER_DISPATCH)
				break;
			draw->instances_per_dispatch = n;
		}
		if (draw->instances_per_dispatch == 0) {
			fprintf(stderr, ROBOT ": subset %u's %u meshlets need more than %u groups for one instance, a mesh dispatch's most\n", i, draw->subset.count,
			        MAX_GROUPS_PER_DISPATCH);
			return false;
		}
	}
	return true;
}

typedef struct MeshletInstancing {
	sample_camera camera;
	MeshData mesh;
	uint32_t instance_level;
	uint32_t instance_level_wanted;
	uint32_t instance_count;
	bool draw_meshlets;
	bool failed;
	crgpu_buffer storage_buffers[4];
	crgpu_buffer instance_buffer;
	uint64_t instance_buffer_size;
	CRGPU_RESOURCE_STATE instance_state;
	crgpu_descriptor_set_layout mesh_data_layout;
	crgpu_descriptor_pool mesh_data_pool;
	crgpu_descriptor_set mesh_data_set;
	crgpu_descriptor_set_layout globals_layout;
	crgpu_descriptor_pool globals_pool;
	sample_per_frame_buffer globals_buffers;
	crgpu_descriptor_set globals_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_shader_module mesh_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline pipeline;
	crgpu_image depth_image;
	crgpu_image_view depth_view;
} MeshletInstancing;

// Copies `size` bytes into `dst` (DEVICE memory, a storage buffer) through a
// staging buffer, and leaves it ready for the mesh shader's reads. `*state`
// is the buffer's state before, and after.
static bool upload_to(sample_app *app, const void *data, uint64_t size, crgpu_buffer dst, CRGPU_RESOURCE_STATE *state) {
	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = size,
	    .debug_name  = "staging",
	};
	crgpu_buffer staging = NULL;
	void *mapped         = NULL;
	CR_RESULT result     = crgpu_buffer_create(sample_device(app), &staging_desc, &staging);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(staging, 0, 0, &mapped);
	if ((result == CR_SUCCESS)) {
		memcpy(mapped, data, (size_t) size);
		result = crgpu_buffer_flush(staging, 0, 0);
		crgpu_buffer_unmap(staging);
	}
	crgpu_command_list cmd = NULL;
	if (CR_FAILED(result) || !sample_one_time_begin(app, &cmd)) {
		if (CR_FAILED(result))
			fprintf(stderr, "a staging buffer: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(staging);
		return false;
	}
	const crgpu_buffer_barrier to_copy = {
	    .base = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL}, .buffer = dst, .state_before = *state, .state_after = CRGPU_RESOURCE_STATE_COPY_DEST};
	crgpu_command_list_pipeline_barrier(cmd, &to_copy, 1, NULL, 0);
	crgpu_command_list_copy_buffer(cmd, staging, dst, 0, 0, size);
	const crgpu_buffer_barrier to_read = {.base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
	                                      .buffer       = dst,
	                                      .state_before = CRGPU_RESOURCE_STATE_COPY_DEST,
	                                      .state_after  = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS};
	crgpu_command_list_pipeline_barrier(cmd, &to_read, 1, NULL, 0);
	*state               = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS;
	const bool submitted = sample_one_time_submit(app, cmd);
	crgpu_buffer_destroy(staging);
	return submitted;
}

static bool create_storage_buffer(sample_app *app, uint64_t size, const char *name, crgpu_buffer *out) {
	const crgpu_buffer_desc desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_STORAGE | CRGPU_BUFFER_USAGE_TRANSFER_DST,
	    .memory_kind = CRGPU_MEMORY_KIND_DEVICE,
	    .size        = size,
	    .debug_name  = name,
	};
	const CR_RESULT result = crgpu_buffer_create(sample_device(app), &desc, out);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_buffer_create (%s): %s\n", name, cr_result_str(result));
		return false;
	}
	return true;
}

// The four meshlet buffers, in DEVICE memory: UPLOAD memory refuses STORAGE
// on every backend.
static bool upload_mesh(sample_app *app, MeshletInstancing *s) {
	static const char *const names[4] = {"vertices", "meshlets", "unique vertex indices", "primitive indices"};
	for (int i = 0; i < 4; ++i) {
		CRGPU_RESOURCE_STATE state = CRGPU_RESOURCE_STATE_COMMON;
		if (!create_storage_buffer(app, s->mesh.sizes[i], names[i], &s->storage_buffers[i]) ||
		    !upload_to(app, s->mesh.blob + s->mesh.offsets[i], s->mesh.sizes[i], s->storage_buffers[i], &state))
			return false;
	}
	return true;
}

static void write_instance_binding(sample_app *app, MeshletInstancing *s) {
	const crgpu_descriptor_buffer_info info = {.buffer = s->instance_buffer, .range = s->instance_buffer_size};
	const crgpu_write_descriptor_set write  = {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
	                                           .dst_set          = s->mesh_data_set,
	                                           .dst_binding      = 4,
	                                           .descriptor_count = 1,
	                                           .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER,
	                                           .buffer_info      = &info};
	crgpu_device_update_descriptor_sets(sample_device(app), &write, 1);
}

// The original's RegenerateInstances: a cube of (2 * level + 1)^3 instances,
// a bounding sphere's diameter apart, centred on the origin. With no frame in
// flight, since every frame reads the one instance buffer; a larger buffer
// made only when the count outgrows it, as the original.
static bool regenerate_instances(sample_app *app, MeshletInstancing *s) {
	if (!sample_wait_idle(app))
		return false;
	const float spacing  = s->mesh.bounding_radius * 2.0f;
	const uint32_t width = s->instance_level * 2u + 1u;
	const float extents  = spacing * (float) s->instance_level;
	const uint32_t count = width * width * width;
	const uint64_t size  = (uint64_t) count * sizeof(Instance);
	Instance *instances  = (Instance *) malloc((size_t) size);
	if (!instances) {
		fprintf(stderr, "no memory for %u instances\n", count);
		return false;
	}
	for (uint32_t i = 0; i < count; ++i) {
		const float x = (float) (i % width) * spacing - extents;
		const float y = (float) ((i / width) % width) * spacing - extents;
		const float z = (float) (i / (width * width)) * spacing - extents;
		sample_mat4_translation(x, y, z, instances[i].world);
		// The inverse of a translation, transposed: the identity with -t in
		// the bottom row (element [column * 4 + 3]).
		sample_mat4_identity(instances[i].world_inv_transpose);
		instances[i].world_inv_transpose[3]  = -x;
		instances[i].world_inv_transpose[7]  = -y;
		instances[i].world_inv_transpose[11] = -z;
	}
	bool ok = true;
	if (!s->instance_buffer || s->instance_buffer_size < size) {
		crgpu_buffer_destroy(s->instance_buffer);
		s->instance_buffer      = NULL;
		s->instance_buffer_size = size;
		s->instance_state       = CRGPU_RESOURCE_STATE_COMMON;
		ok                      = create_storage_buffer(app, size, "instances", &s->instance_buffer);
		if (ok)
			write_instance_binding(app, s);
	}
	ok             = ok && upload_to(app, instances, size, s->instance_buffer, &s->instance_state);
	s->instance_count = count;
	free(instances);
	char detail[64];
	snprintf(detail, sizeof(detail), "level %u, %u instances", s->instance_level, count);
	sample_set_title_detail(app, detail);
	return ok;
}

// The depth buffer at the back buffers' size, moved once into the layout it
// keeps. Made again on a resize.
static bool create_depth(sample_app *app, MeshletInstancing *s, uint32_t width, uint32_t height) {
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	s->depth_view                     = NULL;
	s->depth_image                    = NULL;
	const crgpu_image_desc image_desc = {
	    .base         = {CR_STRUCT_TYPE_GPU_IMAGE_DESC, NULL},
	    .usage        = CRGPU_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT,
	    .type         = CRGPU_IMAGE_TYPE_2D,
	    .format       = CRGPU_FORMAT_D32_FLOAT,
	    .width        = width,
	    .height       = height,
	    .depth        = 1,
	    .array_layers = 1,
	    .mip_levels   = 1,
	    .clear_value  = {.format = CRGPU_FORMAT_D32_FLOAT, .depth_stencil = {.depth = 1.0f, .stencil = 0}},
	    .debug_name   = "depth",
	};
	CR_RESULT result = crgpu_image_create(sample_device(app), &image_desc, &s->depth_image);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_create (depth): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_image_view_desc view_desc = {
	    .base              = {CR_STRUCT_TYPE_GPU_IMAGE_VIEW_DESC, NULL},
	    .parent_image      = s->depth_image,
	    .type              = CRGPU_IMAGE_VIEW_TYPE_2D,
	    .subresource_range = {.aspect_mask = 0x2 /* DEPTH, Vulkan's bit: see crgpu.h */, .base_mip_level = 0, .mip_level_count = 1, .base_array_layer = 0, .array_layer_count = 1},
	};
	result = crgpu_image_view_create(s->depth_image, &view_desc, &s->depth_view);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_image_view_create (depth): %s\n", cr_result_str(result));
		return false;
	}
	crgpu_command_list cmd = NULL;
	if (!sample_one_time_begin(app, &cmd))
		return false;
	crgpu_command_list_image_barrier(cmd, s->depth_image, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	return sample_one_time_submit(app, cmd);
}

static bool instancing_init(sample_app *app, void *user) {
	MeshletInstancing *s      = (MeshletInstancing *) user;
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);
	sample_camera_init(&s->camera, 0.0f, 5.0f, 35.0f);
	s->camera.move_speed = 60.0f;

	void *file         = NULL;
	uint64_t file_size = 0;
	if (!sample_file_read(ROBOT, &file, &file_size))
		return false;
	const bool ok = parse_robot((const uint8_t *) file, file_size, &s->mesh) && upload_mesh(app, s);
	sample_file_free(file);
	s->mesh.blob = NULL;
	if (!ok)
		return false;

	// Set 0: the four meshlet buffers and the instances, read by the mesh
	// shader.
	crgpu_descriptor_set_layout_desc mesh_data_layout_desc = {.base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL}, .binding_count = 5};
	for (uint32_t i = 0; i < 5; ++i)
		mesh_data_layout_desc.bindings[i] = (crgpu_descriptor_binding_desc) {
		    .binding = i, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_MESH};
	const crgpu_descriptor_pool_desc mesh_data_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = 1,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 5}},
	    .pool_size_count = 1,
	};
	CR_RESULT result = crgpu_descriptor_set_layout_create(device, &mesh_data_layout_desc, &s->mesh_data_layout);
	if ((result == CR_SUCCESS))
		result = crgpu_descriptor_pool_create(device, &mesh_data_pool_desc, &s->mesh_data_pool);
	if ((result == CR_SUCCESS)) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL}, .pool = s->mesh_data_pool, .set_layouts = {s->mesh_data_layout}, .set_count = 1};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->mesh_data_set);
	}
	if (CR_FAILED(result)) {
		fprintf(stderr, "the mesh data's set: %s\n", cr_result_str(result));
		return false;
	}
	crgpu_descriptor_buffer_info infos[4];
	crgpu_write_descriptor_set writes[4];
	for (uint32_t i = 0; i < 4; ++i) {
		infos[i]  = (crgpu_descriptor_buffer_info) {.buffer = s->storage_buffers[i], .range = s->mesh.sizes[i]};
		writes[i] = (crgpu_write_descriptor_set) {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
		                                          .dst_set          = s->mesh_data_set,
		                                          .dst_binding      = i,
		                                          .descriptor_count = 1,
		                                          .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		                                          .buffer_info      = &infos[i]};
	}
	crgpu_device_update_descriptor_sets(device, writes, 4);
	// Binding 4, the instances, is written with their buffer.
	if (!regenerate_instances(app, s))
		return false;

	// Set 1: the globals, rewritten every frame, so one a frame slot.
	const crgpu_descriptor_set_layout_desc globals_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_MESH | CRGPU_SHADER_STAGE_FRAGMENT}},
	    .binding_count = 1,
	};
	const crgpu_descriptor_pool_desc globals_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = frames,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = frames}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_set_layout_create(device, &globals_layout_desc, &s->globals_layout);
	if ((result == CR_SUCCESS))
		result = crgpu_descriptor_pool_create(device, &globals_pool_desc, &s->globals_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the globals' layout and pool: %s\n", cr_result_str(result));
		return false;
	}
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, sizeof(Globals), "globals", &s->globals_buffers))
		return false;
	for (uint32_t f = 0; f < frames; ++f) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL}, .pool = s->globals_pool, .set_layouts = {s->globals_layout}, .set_count = 1};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->globals_sets[f]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (globals): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info info = {.buffer = s->globals_buffers.buffers[f], .range = sizeof(Globals)};
		const crgpu_write_descriptor_set write  = {
            .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
            .dst_set          = s->globals_sets[f],
            .dst_binding      = 0,
            .descriptor_count = 1,
            .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .buffer_info      = &info,
        };
		crgpu_device_update_descriptor_sets(device, &write, 1);
	}

	s->mesh_module     = sample_create_shader_module(app, &meshlet_mesh_shader, CRGPU_SHADER_STAGE_MESH, 128, 1, 1);
	s->fragment_module = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->mesh_module || !s->fragment_module)
		return false;
	const crgpu_graphics_pipeline_desc pipeline_desc = {
	    .base               = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .mesh_module        = s->mesh_module,
	    .fragment_module    = s->fragment_module,
	    .primitive_topology = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    // D3D12_DEFAULT's rasterizer state, as the original's: back faces
	    // culled, clockwise fronts.
	    .cull_mode                   = CRGPU_CULL_MODE_BACK,
	    .front_face_ccw              = false,
	    .depth_test_enable           = true,
	    .depth_write_enable          = true,
	    .depth_compare_op            = CRGPU_COMPARE_OP_LESS,
	    .color_attachment_formats    = {sample_back_buffer_format(app)},
	    .color_attachment_count      = 1,
	    .depth_format                = CRGPU_FORMAT_D32_FLOAT,
	    .descriptor_set_layouts      = {s->mesh_data_layout, s->globals_layout},
	    .descriptor_set_layout_count = 2,
	    .push_constant_ranges        = {{.offset = 0, .size = sizeof(PushConstants), .stage_flags = CRGPU_SHADER_STAGE_MESH}},
	    .push_constant_range_count   = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return create_depth(app, s, sample_width(app), sample_height(app));
}

static bool instancing_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return create_depth(app, (MeshletInstancing *) user, width, height);
}

// --level N: the instance level to start at, 0 to 16 (0 by default, as the
// original).
static bool instancing_parse_argument(void *user, int argc, char **argv, int *i) {
	MeshletInstancing *s = (MeshletInstancing *) user;
	if (strcmp(argv[*i], "--level") != 0)
		return false;
	const char *value = *i + 1 < argc ? argv[*i + 1] : "";
	char *end         = NULL;
	const unsigned long level = strtoul(value, &end, 10);
	if (value[0] < '0' || value[0] > '9' || *end != '\0' || level > MAX_INSTANCE_LEVEL) {
		fprintf(stderr, "--level %s: 0 to %u\n", value, MAX_INSTANCE_LEVEL);
		return false;
	}
	s->instance_level = s->instance_level_wanted = (uint32_t) level;
	*i += 1;
	return true;
}

static void instancing_update(sample_app *app, void *user, double time, double delta) {
	(void) time;
	MeshletInstancing *s = (MeshletInstancing *) user;
	if (s->instance_level_wanted != s->instance_level) {
		s->instance_level = s->instance_level_wanted;
		s->failed |= !regenerate_instances(app, s);
	}
	sample_camera_update(&s->camera, (float) delta);
}

static void instancing_key(sample_app *app, void *user, const sample_key_event *event) {
	(void) app;
	MeshletInstancing *s = (MeshletInstancing *) user;
	if (event->down && !event->repeat) {
		switch (event->key) {
		case SAMPLE_KEY_OEM_PLUS: // the =/+ key, shifted or not, as the original's VK_OEM_PLUS
		case SAMPLE_KEY_ADD:
			if (s->instance_level_wanted < MAX_INSTANCE_LEVEL)
				++s->instance_level_wanted;
			break;
		case SAMPLE_KEY_OEM_MINUS:
		case SAMPLE_KEY_SUBTRACT:
			if (s->instance_level_wanted > 0)
				--s->instance_level_wanted;
			break;
		case SAMPLE_KEY_SPACE: s->draw_meshlets = !s->draw_meshlets; break;
		default: break;
		}
	}
	sample_camera_on_key(&s->camera, event);
}

static void instancing_mouse(sample_app *app, void *user, const sample_pointer_event *event) {
	(void) app;
	sample_camera_on_mouse(&((MeshletInstancing *) user)->camera, event);
}

static bool instancing_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	MeshletInstancing *s = (MeshletInstancing *) user;
	if (s->failed)
		return false;
	crgpu_command_list cmd = frame->cmd;

	Globals globals;
	memset(&globals, 0, sizeof(globals));
	float proj[16];
	sample_camera_view(&s->camera, globals.view);
	sample_mat4_perspective_rh(SAMPLE_PI / 3.0f, (float) frame->width / (float) frame->height, 1.0f, 1e4f, proj);
	sample_mat4_multiply(proj, globals.view, globals.view_proj);
	globals.draw_meshlets = s->draw_meshlets ? 1u : 0u;
	sample_per_frame_buffer_write(&s->globals_buffers, frame, 0, &globals, sizeof(globals));

	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {{.image_view = frame->back_buffer, .load_op = CRGPU_LOAD_OP_CLEAR, .store_op = CRGPU_STORE_OP_STORE, .clear_color = {0.0f, 0.2f, 0.4f, 1.0f}}},
	    .color_attachment_count = 1,
	    .depth_attachment = {.image_view = s->depth_view, .depth_load_op = CRGPU_LOAD_OP_CLEAR, .depth_store_op = CRGPU_STORE_OP_STORE, .clear_depth = 1.0f},
	    .width            = frame->width,
	    .height           = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->pipeline, 0, &s->mesh_data_set, 1);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->pipeline, 1, &s->globals_sets[frame->index], 1);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height};
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	for (uint32_t i = 0; i < s->mesh.subset_count; ++i) {
		const SubsetDraw *draw = &s->mesh.subsets[i];
		for (uint32_t first = 0; first < s->instance_count; first += draw->instances_per_dispatch) {
			const uint32_t left  = s->instance_count - first;
			const uint32_t count = left < draw->instances_per_dispatch ? left : draw->instances_per_dispatch;
			const PushConstants pc = {.index_bytes     = s->mesh.index_bytes,
			                          .meshlet_count   = draw->subset.count,
			                          .meshlet_offset  = draw->subset.offset,
			                          .instance_count  = count,
			                          .instance_offset = first};
			crgpu_command_list_push_graphics_constants(cmd, s->pipeline, 0, sizeof(pc), &pc);
			// A whole group per meshlet per instance, but the last meshlet's,
			// pack_count instances to a group.
			const uint32_t groups = (draw->subset.count - 1u) * count + (count + draw->pack_count - 1u) / draw->pack_count;
			if (!sample_recorded(crgpu_command_list_dispatch_mesh(cmd, groups, 1, 1), "crgpu_command_list_dispatch_mesh"))
				return false;
		}
	}
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void instancing_destroy(sample_app *app, void *user) {
	(void) app;
	MeshletInstancing *s = (MeshletInstancing *) user;
	crgpu_image_view_destroy(s->depth_view);
	crgpu_image_destroy(s->depth_image);
	crgpu_graphics_pipeline_destroy(s->pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->mesh_module);
	sample_per_frame_buffer_destroy(&s->globals_buffers);
	crgpu_descriptor_pool_destroy(s->globals_pool);
	crgpu_descriptor_set_layout_destroy(s->globals_layout);
	crgpu_descriptor_pool_destroy(s->mesh_data_pool);
	crgpu_descriptor_set_layout_destroy(s->mesh_data_layout);
	crgpu_buffer_destroy(s->instance_buffer);
	for (int i = 0; i < 4; ++i)
		crgpu_buffer_destroy(s->storage_buffers[i]);
	free(s->mesh.subsets);
}

SAMPLE_ENTRY(MeshletInstancing) {
	// Resizable, as Microsoft's window is: the projection follows the aspect.
	static const sample_key_binding keys[] = {
	    {SAMPLE_KEY_OEM_PLUS, SAMPLE_MOD_NONE, "More instances"},
	    {SAMPLE_KEY_OEM_MINUS, SAMPLE_MOD_NONE, "Fewer instances"},
	    {SAMPLE_KEY_SPACE, SAMPLE_MOD_NONE, "Meshlet colours on or off"},
	    SAMPLE_CAMERA_KEY_BINDINGS,
	};
	static const sample_desc desc = {
	    .name               = "Carrottus GPU MeshletInstancing",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .required_features  = CRGPU_FEATURE_MESH_SHADING,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	    .usage           = "  --level N  the instance level to start at, 0 to 16: (2N + 1)^3 instances (default 0, as the original)\n",
	    .keys            = keys,
	    .key_count       = (uint32_t) (sizeof(keys) / sizeof(keys[0])),
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = instancing_parse_argument,
	    .init           = instancing_init,
	    .resize         = instancing_resize,
	    .update         = instancing_update,
	    .render         = instancing_render,
	    .key            = instancing_key,
	    .mouse          = instancing_mouse,
	    .destroy        = instancing_destroy,
	};
	static MeshletInstancing state;
	memset(&state, 0, sizeof(state));
	state.draw_meshlets = true;
	return sample_entry_set(sample_entry_out, &desc, &callbacks, &state);
}
