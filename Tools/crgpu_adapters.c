//
// crgpu_adapters: lists the adapters Carrottus GPU sees, one a line, for
// run_all.sh:
//
//   <index> TAB <reference key> TAB hardware|software TAB <features> TAB <description>
//
// The reference key names the backend and the driver or vendor
// (vulkan-radv, vulkan-llvmpipe, d3d12-nvidia, metal-apple...), which is how
// a sample's reference images are keyed: a capture is compared only with
// one taken on the same key. <features> are the CRGPU_FEATURE_* names the
// adapter has, without the prefix, separated by spaces.
//

#include <crgpu.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const struct {
	CRGPU_FEATURES bit;
	const char *name;
} features[] = {
    {CRGPU_FEATURE_LAYERED_RENDERING, "LAYERED_RENDERING"},
    {CRGPU_FEATURE_DEPTH_BIAS_CLAMP, "DEPTH_BIAS_CLAMP"},
    {CRGPU_FEATURE_INDEPENDENT_BLEND, "INDEPENDENT_BLEND"},
    {CRGPU_FEATURE_MULTI_DRAW_INDIRECT, "MULTI_DRAW_INDIRECT"},
    {CRGPU_FEATURE_CUBE_ARRAY_VIEWS, "CUBE_ARRAY_VIEWS"},
    {CRGPU_FEATURE_PASS_TIMESTAMPS, "PASS_TIMESTAMPS"},
    {CRGPU_FEATURE_DEVICE_MAPPABLE_MEMORY, "DEVICE_MAPPABLE_MEMORY"},
    {CRGPU_FEATURE_MAPPABLE_HEAPS, "MAPPABLE_HEAPS"},
    {CRGPU_FEATURE_BINDLESS, "BINDLESS"},
    {CRGPU_FEATURE_MESH_SHADING, "MESH_SHADING"},
    {CRGPU_FEATURE_DEPTH_BOUNDS_TEST, "DEPTH_BOUNDS_TEST"},
    {CRGPU_FEATURE_PRESENT, "PRESENT"},
    {CRGPU_FEATURE_DRAW_INDIRECT_FIRST_INSTANCE, "DRAW_INDIRECT_FIRST_INSTANCE"},
    {CRGPU_FEATURE_RAY_QUERY, "RAY_QUERY"},
    {CRGPU_FEATURE_GEOMETRY_SHADER, "GEOMETRY_SHADER"},
    {CRGPU_FEATURE_TESSELLATION, "TESSELLATION"},
    {CRGPU_FEATURE_TEXTURE_COMPRESSION_BC, "TEXTURE_COMPRESSION_BC"},
    {CRGPU_FEATURE_TEXTURE_COMPRESSION_ASTC_LDR, "TEXTURE_COMPRESSION_ASTC_LDR"},
    {CRGPU_FEATURE_DUAL_SOURCE_BLEND, "DUAL_SOURCE_BLEND"},
};

static bool contains(const char *text, const char *word) { return strstr(text, word) != NULL; }

// The driver or vendor part of the reference key.
static const char *driver_key(const CRGPU_ADAPTER_PROPERTIES *p) {
	if (contains(p->description, "RADV"))
		return "radv";
	if (contains(p->description, "llvmpipe"))
		return "llvmpipe";
	if (contains(p->description, "NVK"))
		return "nvk";
	if (contains(p->description, "Microsoft Basic Render"))
		return "warp";
	switch (p->vendor_id) {
	case CRGPU_VENDOR_INTEL: return "intel";
	case CRGPU_VENDOR_AMD_ATI: return "amd";
	case CRGPU_VENDOR_NVIDIA: return "nvidia";
	case CRGPU_VENDOR_APPLE: return "apple";
	default: return "other";
	}
}

static const char *backend_key(CRGPU_SHADER_FORMATS formats) {
	if (formats & (1u << CRGPU_SHADER_FORMAT_SPIRV))
		return "vulkan";
	if (formats & (1u << CRGPU_SHADER_FORMAT_DXIL))
		return "d3d12";
	if (formats & (1u << CRGPU_SHADER_FORMAT_METALLIB))
		return "metal";
	return "unknown";
}

int main(void) {
	const CR_ALLOCATOR allocator  = cr_allocator_system();
	const crgpu_instance_desc desc = {
	    .base             = {CR_STRUCT_TYPE_GPU_INSTANCE_DESC, NULL},
	    .allocator        = &allocator,
	    .application_name = "crgpu_adapters",
	    .engine_name      = "CrGPUSamples",
	};
	crgpu_instance instance = NULL;
	CR_RESULT result        = crgpu_instance_create(&desc, &instance);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_instance_create: %s\n", cr_result_str(result));
		return 1;
	}
	const crgpu_adapter *adapters = NULL;
	uint32_t count                = 0;
	result                        = crgpu_adapter_enumerate(instance, &adapters, &count);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_adapter_enumerate: %s\n", cr_result_str(result));
		crgpu_instance_destroy(instance);
		return 1;
	}
	for (uint32_t i = 0; i < count; ++i) {
		CRGPU_ADAPTER_PROPERTIES p = {.base = {CR_STRUCT_TYPE_GPU_ADAPTER_PROPERTIES, NULL}};
		result                     = crgpu_adapter_get_properties(adapters[i], &p);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_adapter_get_properties(%u): %s\n", i, cr_result_str(result));
			crgpu_instance_destroy(instance);
			return 1;
		}
		// Tabs and newlines can't be in a field.
		for (char *c = p.description; *c; ++c)
			if (*c == '\t' || *c == '\n' || *c == '\r')
				*c = ' ';
		printf("%u\t%s-%s\t%s\t", i, backend_key(p.shader_formats), driver_key(&p), p.adapter_type == CRGPU_ADAPTER_TYPE_SOFTWARE ? "software" : "hardware");
		bool first = true;
		for (size_t f = 0; f < sizeof(features) / sizeof(features[0]); ++f) {
			if (p.supported_features & features[f].bit) {
				printf("%s%s", first ? "" : " ", features[f].name);
				first = false;
			}
		}
		printf("\t%s\n", p.description);
	}
	crgpu_instance_destroy(instance);
	return 0;
}
