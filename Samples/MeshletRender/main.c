//
// Carrottus GPU port of D3D12MeshShaders/MeshletRender from Microsoft's
// DirectX-Graphics-Samples, the simplest of that family (no amplification
// shader, no meshlet culling, no textures), over the samples' framework
// (Framework/: the window, the device, the swap chain, frames in flight,
// the camera) - see ../../README.md. It draws a meshlet file built offline
// (Dragon_LOD0.bin, copied unchanged from the original) through a mesh
// shader pipeline: each meshlet subset in dispatches of at most 1024 groups.
// WASD, the arrow keys and the mouse move the camera.
//
// The model is the Stanford Dragon (Stanford Computer Graphics Laboratory;
// Curless and Levoy, SIGGRAPH 1996), under Stanford's terms, not this
// repository's MIT licence: non-commercial use only
// (../../THIRD_PARTY_ASSETS.md).
//
// Back faces are culled with clockwise fronts, as the original's
// D3D12_DEFAULT rasterizer state: Carrottus GPU's clip space is +Y up on
// every backend, as D3D12's is, so the original's winding holds unchanged.
// --cull none|back|front changes it, to see that it does.
//
// Per frame in flight: the globals' uniform buffer and the set naming it.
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
#include "mesh_mesh.shader.h"
#include "scene_frag.shader.h"

#define SAMPLE_PI 3.14159265358979323846f

// Dragon_LOD0.bin's format, Microsoft's Model.h and Model.cpp: a FileHeader,
// then mesh_count FileMeshHeaders, accessor_count FileAccessors,
// buffer_view_count FileBufferViews and buffer_size bytes of data. A mesh
// header's fields are accessor indices; each accessor names a buffer view.
#define MESHLET_FILE_PROLOG 0x4D53484Cu // 'MSHL'
#define MESHLET_ATTRIBUTE_POSITION 0u
#define MESHLET_ATTRIBUTE_NORMAL 1u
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

// GPU-side structs -- must match the byte offsets shaders/mesh_mesh.slang
// reads its buffers at and its Meshlet/PushConstants/Globals exactly
// (all-uint32/float members, naturally 4-byte-aligned, no manual padding
// needed but Globals' below).
typedef struct Vertex {
	float position[3];
	float normal[3];
} Vertex; // stride 24, matches the file's interleaved Position+Normal buffer view.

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
	uint32_t meshlet_offset; // the subset's first meshlet
	uint32_t first_meshlet;  // this dispatch's first, within the subset
} PushConstants;

// crgpu_command_list_dispatch_mesh's rule on every backend: the group
// counts' product at most 1024 (every Metal 3 GPU's mesh grid).
#define MAX_GROUPS_PER_DISPATCH 1024u

typedef struct Globals {
	float world[16];
	float world_view[16];
	float world_view_proj[16];
	uint32_t draw_meshlets;
	float _pad[3]; // round up to a multiple of 16 bytes for std140/CBV alignment.
} Globals;

#define DRAGON "Dragon_LOD0.bin"

// The mesh's data, as the file holds it.
typedef struct MeshData {
	const uint8_t *blob;
	uint64_t blob_size;
	uint32_t index_bytes;
	uint64_t offsets[4]; // vertices, meshlets, unique vertex indices, primitive indices
	uint64_t sizes[4];
	Subset *subsets;
	uint32_t subset_count;
} MeshData;

// A mesh header's accessor resolved to its buffer view's byte range in the
// data, every index and range checked against the file. The whole view is
// what is uploaded (Position and Normal share one view, interleaved).
static bool resolve_buffer_view(const FileHeader *header, const FileAccessor *accessors, const FileBufferView *views, uint64_t blob_size,
                                uint32_t accessor_index, const char *what, uint64_t *out_offset, uint64_t *out_size) {
	if (accessor_index == MESHLET_INVALID_ACCESSOR || accessor_index >= header->accessor_count) {
		fprintf(stderr, DRAGON ": %s: accessor %u of %u\n", what, accessor_index, header->accessor_count);
		return false;
	}
	const uint32_t view = accessors[accessor_index].buffer_view;
	if (view >= header->buffer_view_count) {
		fprintf(stderr, DRAGON ": %s: buffer view %u of %u\n", what, view, header->buffer_view_count);
		return false;
	}
	if (views[view].size == 0 || !sample_file_range(DRAGON, blob_size, views[view].offset, views[view].size, what))
		return false;
	*out_offset = views[view].offset;
	*out_size   = views[view].size;
	return true;
}

// Reads the file's first mesh, checking every count, index and range
// against the file's size. The subsets are copied out; the rest points into
// `file`.
static bool parse_dragon(const uint8_t *file, uint64_t file_size, MeshData *out) {
	if (!sample_file_range(DRAGON, file_size, 0, sizeof(FileHeader), "the file header"))
		return false;
	FileHeader header;
	memcpy(&header, file, sizeof(header));
	if (header.prolog != MESHLET_FILE_PROLOG || header.mesh_count == 0) {
		fprintf(stderr, DRAGON ": not a meshlet file (prolog 0x%08x, %u meshes)\n", header.prolog, header.mesh_count);
		return false;
	}
	const uint64_t meshes_offset    = sizeof(FileHeader);
	const uint64_t accessors_offset = meshes_offset + (uint64_t) header.mesh_count * sizeof(FileMeshHeader);
	const uint64_t views_offset     = accessors_offset + (uint64_t) header.accessor_count * sizeof(FileAccessor);
	const uint64_t blob_offset      = views_offset + (uint64_t) header.buffer_view_count * sizeof(FileBufferView);
	if (!sample_file_range(DRAGON, file_size, meshes_offset, blob_offset - meshes_offset, "the mesh, accessor and buffer view tables") ||
	    !sample_file_range(DRAGON, file_size, blob_offset, header.buffer_size, "the data"))
		return false;
	// The tables are 4-byte fields after a 24-byte header: aligned for
	// their structs wherever the file's own buffer is (malloc's).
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
	// The index size (2 or 4 bytes): the Indices accessor's Size, as the
	// original's "mesh.IndexSize = accessor.Size" (its Stride is 0 here).
	if (mesh->indices >= header.accessor_count || (accessors[mesh->indices].size != 2 && accessors[mesh->indices].size != 4)) {
		fprintf(stderr, DRAGON ": the indices' accessor (%u of %u) gives no index size of 2 or 4\n", mesh->indices, header.accessor_count);
		return false;
	}
	out->index_bytes = accessors[mesh->indices].size;
	uint64_t subsets_offset = 0;
	uint64_t subsets_size   = 0;
	if (!resolve_buffer_view(&header, accessors, views, out->blob_size, mesh->meshlet_subsets, "the meshlet subsets", &subsets_offset, &subsets_size))
		return false;
	const uint64_t meshlet_count = out->sizes[1] / sizeof(Meshlet);
	out->subset_count            = (uint32_t) (subsets_size / sizeof(Subset));
	out->subsets                 = (Subset *) malloc((size_t) out->subset_count * sizeof(Subset));
	if (!out->subsets) {
		fprintf(stderr, DRAGON ": no memory for %u subsets\n", out->subset_count);
		return false;
	}
	memcpy(out->subsets, out->blob + subsets_offset, (size_t) out->subset_count * sizeof(Subset));
	// Each subset's meshlets within the meshlets.
	for (uint32_t i = 0; i < out->subset_count; ++i) {
		if ((uint64_t) out->subsets[i].offset + out->subsets[i].count > meshlet_count) {
			fprintf(stderr, DRAGON ": subset %u (%u meshlets from %u) past the %llu meshlets\n", i, out->subsets[i].count, out->subsets[i].offset,
			        (unsigned long long) meshlet_count);
			return false;
		}
	}
	return true;
}

typedef struct MeshletRender {
	CRGPU_CULL_MODE cull_mode;
	sample_camera camera;
	MeshData mesh;
	crgpu_buffer storage_buffers[4];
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
} MeshletRender;

// The four storage buffers, in DEVICE memory, copied from one staging
// buffer: UPLOAD memory refuses STORAGE on every backend, and the one
// mappable kind that takes it (DEVICE_MAPPABLE) isn't on every device.
static bool upload_mesh(sample_app *app, MeshletRender *s) {
	const crgpu_device device = sample_device(app);
	uint64_t staging_size     = 0;
	for (int i = 0; i < 4; ++i)
		staging_size += s->mesh.sizes[i];
	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = staging_size,
	    .debug_name  = "mesh staging",
	};
	crgpu_buffer staging = NULL;
	uint8_t *mapped      = NULL;
	CR_RESULT result     = crgpu_buffer_create(device, &staging_desc, &staging);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(staging, 0, 0, (void **) &mapped);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the mesh's staging buffer: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(staging);
		return false;
	}
	static const char *const names[4] = {"vertices", "meshlets", "unique vertex indices", "primitive indices"};
	uint64_t offset                   = 0;
	uint64_t offsets[4];
	for (int i = 0; i < 4; ++i) {
		memcpy(mapped + offset, s->mesh.blob + s->mesh.offsets[i], (size_t) s->mesh.sizes[i]);
		offsets[i] = offset;
		offset += s->mesh.sizes[i];
	}
	result = crgpu_buffer_flush(staging, 0, 0);
	crgpu_buffer_unmap(staging);
	for (int i = 0; i < 4 && (result == CR_SUCCESS); ++i) {
		const crgpu_buffer_desc desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
		    .usage       = CRGPU_BUFFER_USAGE_STORAGE | CRGPU_BUFFER_USAGE_TRANSFER_DST,
		    .memory_kind = CRGPU_MEMORY_KIND_DEVICE,
		    .size        = s->mesh.sizes[i],
		    .debug_name  = names[i],
		};
		result = crgpu_buffer_create(device, &desc, &s->storage_buffers[i]);
	}
	crgpu_command_list cmd = NULL;
	if (CR_FAILED(result) || !sample_one_time_begin(app, &cmd)) {
		if (CR_FAILED(result))
			fprintf(stderr, "the mesh's buffers: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(staging);
		return false;
	}
	// Copied, then made ready for the mesh shader's reads as storage
	// buffers (UAVs on D3D12, which need an explicit transition).
	crgpu_buffer_barrier barriers[4];
	for (int i = 0; i < 4; ++i) {
		crgpu_buffer_barrier to_copy = {.base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
		                                .buffer       = s->storage_buffers[i],
		                                .state_before = CRGPU_RESOURCE_STATE_COMMON,
		                                .state_after  = CRGPU_RESOURCE_STATE_COPY_DEST};
		crgpu_command_list_pipeline_barrier(cmd, &to_copy, 1, NULL, 0);
		crgpu_command_list_copy_buffer(cmd, staging, s->storage_buffers[i], offsets[i], 0, s->mesh.sizes[i]);
		barriers[i] = (crgpu_buffer_barrier) {.base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
		                                      .buffer       = s->storage_buffers[i],
		                                      .state_before = CRGPU_RESOURCE_STATE_COPY_DEST,
		                                      .state_after  = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS};
	}
	crgpu_command_list_pipeline_barrier(cmd, barriers, 4, NULL, 0);
	const bool submitted = sample_one_time_submit(app, cmd);
	crgpu_buffer_destroy(staging);
	return submitted;
}

// The depth buffer at the back buffers' size, moved once into the layout it
// keeps. Made again on a resize.
static bool create_depth(sample_app *app, MeshletRender *s, uint32_t width, uint32_t height) {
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

static bool meshlet_init(sample_app *app, void *user) {
	MeshletRender *s          = (MeshletRender *) user;
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);
	sample_camera_init(&s->camera, 0.0f, 75.0f, 150.0f);
	s->camera.move_speed = 150.0f;

	void *file         = NULL;
	uint64_t file_size = 0;
	if (!sample_file_read(DRAGON, &file, &file_size))
		return false;
	const bool ok = parse_dragon((const uint8_t *) file, file_size, &s->mesh) && upload_mesh(app, s);
	sample_file_free(file);
	s->mesh.blob = NULL;
	if (!ok)
		return false;

	// Set 0: the four storage buffers, read by the mesh shader.
	const crgpu_descriptor_set_layout_desc mesh_data_layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_MESH},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_MESH},
	            {.binding = 2, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_MESH},
	            {.binding = 3, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_MESH},
	        },
	    .binding_count = 4,
	};
	const crgpu_descriptor_pool_desc mesh_data_pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = 1,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 4}},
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

	s->mesh_module     = sample_create_shader_module(app, &mesh_mesh_shader, CRGPU_SHADER_STAGE_MESH, 128, 1, 1);
	s->fragment_module = sample_create_shader_module(app, &scene_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->mesh_module || !s->fragment_module)
		return false;
	const crgpu_graphics_pipeline_desc pipeline_desc = {
	    .base               = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .mesh_module        = s->mesh_module,
	    .fragment_module    = s->fragment_module,
	    .primitive_topology = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode          = s->cull_mode,
	    // Clockwise fronts, D3D12_DEFAULT's, as the original's.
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

static bool meshlet_resize(sample_app *app, void *user, uint32_t width, uint32_t height) {
	return create_depth(app, (MeshletRender *) user, width, height);
}

// --cull none|back|front: the pipeline's cull mode (back by default).
static bool meshlet_parse_argument(void *user, int argc, char **argv, int *i) {
	MeshletRender *s = (MeshletRender *) user;
	if (strcmp(argv[*i], "--cull") != 0)
		return false;
	const char *value = *i + 1 < argc ? argv[*i + 1] : "";
	if (strcmp(value, "none") == 0)
		s->cull_mode = CRGPU_CULL_MODE_NONE;
	else if (strcmp(value, "back") == 0)
		s->cull_mode = CRGPU_CULL_MODE_BACK;
	else if (strcmp(value, "front") == 0)
		s->cull_mode = CRGPU_CULL_MODE_FRONT;
	else {
		fprintf(stderr, "--cull %s: none, back or front\n", value);
		return false;
	}
	*i += 1;
	return true;
}

static void meshlet_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	sample_camera_update(&((MeshletRender *) user)->camera, (float) delta);
}

static void meshlet_key(sample_app *app, void *user, const sample_key_event *event) {
	(void) app;
	sample_camera_on_key(&((MeshletRender *) user)->camera, event);
}

static void meshlet_mouse(sample_app *app, void *user, const sample_pointer_event *event) {
	(void) app;
	sample_camera_on_mouse(&((MeshletRender *) user)->camera, event);
}

static bool meshlet_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	MeshletRender *s       = (MeshletRender *) user;
	crgpu_command_list cmd = frame->cmd;

	Globals globals;
	memset(&globals, 0, sizeof(globals));
	sample_mat4_identity(globals.world);
	float view[16], proj[16];
	sample_camera_view(&s->camera, view);
	sample_mat4_perspective_rh(SAMPLE_PI / 3.0f, (float) frame->width / (float) frame->height, 1.0f, 1000.0f, proj);
	memcpy(globals.world_view, view, sizeof(view)); // the world is the identity
	sample_mat4_multiply(proj, view, globals.world_view_proj);
	globals.draw_meshlets = 1;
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
	// Each subset a meshlet a group, at most 1024 groups a dispatch, where
	// the original dispatches a subset whole (the dragon's one subset is
	// 2,262 meshlets).
	for (uint32_t i = 0; i < s->mesh.subset_count; i++) {
		for (uint32_t first = 0; first < s->mesh.subsets[i].count; first += MAX_GROUPS_PER_DISPATCH) {
			const uint32_t left    = s->mesh.subsets[i].count - first;
			const PushConstants pc = {.index_bytes = s->mesh.index_bytes, .meshlet_offset = s->mesh.subsets[i].offset, .first_meshlet = first};
			crgpu_command_list_push_graphics_constants(cmd, s->pipeline, 0, sizeof(pc), &pc);
			if (!sample_recorded(crgpu_command_list_dispatch_mesh(cmd, left < MAX_GROUPS_PER_DISPATCH ? left : MAX_GROUPS_PER_DISPATCH, 1, 1), "crgpu_command_list_dispatch_mesh"))
				return false;
		}
	}
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void meshlet_destroy(sample_app *app, void *user) {
	(void) app;
	MeshletRender *s = (MeshletRender *) user;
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
	for (int i = 0; i < 4; ++i)
		crgpu_buffer_destroy(s->storage_buffers[i]);
	free(s->mesh.subsets);
}

SAMPLE_ENTRY(MeshletRender) {
	// Resizable, as Microsoft's window is: the projection follows the aspect.
	static const sample_key_binding keys[] = {
	    SAMPLE_CAMERA_KEY_BINDINGS,
	};
	static const sample_desc desc = {
	    .name               = "Carrottus GPU MeshletRender",
	    .width              = 1280,
	    .height             = 720,
	    .resizable          = true,
	    .required_features  = CRGPU_FEATURE_MESH_SHADING,
	    .back_buffer_format = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    // What the sample's descriptor pools hold together, with room to
	    // spare: the caller's to choose, and refused past the adapter's limit.
	    .max_descriptors = 1024,
	    .max_samplers    = 64,
	    .usage           = "  --cull none|back|front  the pipeline's cull mode (default back, as the original)\n",
	    .keys            = keys,
	    .key_count       = (uint32_t) (sizeof(keys) / sizeof(keys[0])),
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = meshlet_parse_argument,
	    .init           = meshlet_init,
	    .resize         = meshlet_resize,
	    .update         = meshlet_update,
	    .render         = meshlet_render,
	    .key            = meshlet_key,
	    .mouse          = meshlet_mouse,
	    .destroy        = meshlet_destroy,
	};
	static MeshletRender state;
	memset(&state, 0, sizeof(state));
	state.cull_mode = CRGPU_CULL_MODE_BACK;
	return sample_entry_set(sample_entry_out, &desc, &callbacks, &state);
}
