#!/usr/bin/env bash
# Builds build-apple/CSamples.xcframework for the samples app
# (SAMPLES_TODO.md M7b): carrottus, the framework's core and every sample's
# entry (each a static library on iOS: cmake/crgpusamples_sample.cmake) and
# their list (apple/CMakeLists.txt), merged into one archive a slice, with
# the headers Swift imports as the module CSamples. Also copies every
# sample's data files (Samples/*/*.bin) into build-apple/SampleData/, which
# the app bundles, as Linxer's apple/make-xcframework.sh does for its own.
#
#   apple/make-xcframework.sh [ios] [iossimulator]
#
# With no slice named, both. The configuration is CRGPUSAMPLES_CONFIG, else
# Xcode's CONFIGURATION, else Debug. A slice's build directory is configured
# here with its preset (ios-metal, iossimulator-metal) when it isn't yet.
# Plain bash 3.2.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cd "$here/.."

# Xcode's build phases run with a bare PATH: CMake and ninja from Homebrew,
# and the Vulkan SDK's slangc, which the shaders' step uses.
export PATH="/opt/homebrew/bin:$PATH"
for sdk in "$HOME"/VulkanSDK/*/macOS/bin; do
	[ -d "$sdk" ] && export PATH="$sdk:$PATH"
done
# The platform Xcode is building names none of a slice's: each preset names
# its own (a build machine's tool inside it, crgpu_msl, links for the Mac).
unset SDKROOT IPHONEOS_DEPLOYMENT_TARGET TVOS_DEPLOYMENT_TARGET WATCHOS_DEPLOYMENT_TARGET XROS_DEPLOYMENT_TARGET \
	DRIVERKIT_DEPLOYMENT_TARGET

CONFIG="${CRGPUSAMPLES_CONFIG:-${CONFIGURATION:-Debug}}"
case "$CONFIG" in
Debug | Release | RelWithDebInfo) ;;
*)
	echo "make-xcframework.sh: unknown configuration '$CONFIG' (Debug, Release, RelWithDebInfo)" >&2
	exit 2
	;;
esac
if [ "$#" -eq 0 ]; then
	set -- ios iossimulator
fi

OUTPUT="build-apple/CSamples.xcframework"
HEADERS="build-apple/headers"
RESOURCES="build-apple/SampleData"

# Whether the xcframework must be made again: a header or a slice newer than
# it, or another set of slices. Otherwise it is left as it is, never
# removed and remade while Xcode may be reading it.
stale=0
[ -d "$OUTPUT" ] || stale=1

# The headers: the module's own, the framework's three it includes, and
# carrottus' two those include.
mkdir -p "$HEADERS"
for header in apple/CSamples/samples_list.h apple/CSamples/module.modulemap Framework/sample_framework.h \
	Framework/sample_shader.h Framework/sample_thread.h ../carrottus/include/crgpu.h ../carrottus/include/crcore.h; do
	if ! cmp -s "$header" "$HEADERS/$(basename "$header")"; then
		cp "$header" "$HEADERS/"
		stale=1
	fi
done

# Every sample's data files, beside each other in the app's bundle (no two
# samples' files differ under one name: checked).
mkdir -p "$RESOURCES"
seen=""
for data in Samples/*/*.bin; do
	[ -f "$data" ] || continue
	name="$(basename "$data")"
	first="$(printf '%s' "$seen" | awk -F '\t' -v n="$name" '$1 == n { print $2; exit }')"
	if [ -n "$first" ]; then
		if ! cmp -s "$data" "$first"; then
			echo "make-xcframework.sh: $data differs from $first: two samples' $name" >&2
			exit 1
		fi
		continue
	fi
	seen="$seen$name	$data
"
	if ! cmp -s "$data" "$RESOURCES/$name"; then
		cp "$data" "$RESOURCES/$name"
	fi
done

libraries=()
for platform in "$@"; do
	case "$platform" in
	ios | iossimulator) ;;
	*)
		echo "make-xcframework.sh: unknown slice '$platform' (ios, iossimulator)" >&2
		exit 2
		;;
	esac
	build="build-${platform}-metal"
	if [ ! -f "$build/CMakeCache.txt" ]; then
		cmake --preset "${platform}-metal" > /dev/null
	fi
	cmake --build "$build" --config "$CONFIG" --target crgpusamples_ios
	merged="$build/merged/$CONFIG/libcsamples.a"
	archives=()
	merge=0
	while IFS= read -r archive; do
		archives+=("$archive")
		if [ ! -f "$merged" ] || [ "$archive" -nt "$merged" ]; then
			merge=1
		fi
	done < <(find "$build" -name '*.a' -path "*/$CONFIG/*" -not -path "$build/merged/*" -not -path "*_host/*" | sort)
	if [ "${#archives[@]}" -eq 0 ]; then
		echo "make-xcframework.sh: no $CONFIG libraries under $build" >&2
		exit 1
	fi
	if [ "$merge" -eq 1 ]; then
		mkdir -p "$(dirname "$merged")"
		rm -f "$merged"
		libtool -static -no_warning_for_no_symbols -o "$merged" "${archives[@]}"
	fi
	if [ ! -d "$OUTPUT" ] || [ "$merged" -nt "$OUTPUT" ]; then
		stale=1
	fi
	libraries+=(-library "$merged" -headers "$HEADERS")
done

# The slice not named, kept from its last build of this configuration, else
# of another: Xcode looks for the slice of the platform being built before
# any build phase runs, so a slice missing from the xcframework can't be
# built by that build.
for platform in ios iossimulator; do
	case " $* " in *" $platform "*) continue ;; esac
	for config in "$CONFIG" Debug Release RelWithDebInfo; do
		kept="build-${platform}-metal/merged/$config/libcsamples.a"
		if [ -f "$kept" ]; then
			libraries+=(-library "$kept" -headers "$HEADERS")
			if [ -d "$OUTPUT" ] && [ "$kept" -nt "$OUTPUT" ]; then
				stale=1
			fi
			break
		fi
	done
done

# Both slices must be in it (Xcode looks for its platform's before any phase).
slices="$(printf '%s\n' "${libraries[@]}" | grep -c 'libcsamples.a$' || true)"
if [ -d "$OUTPUT" ] && [ "$(find "$OUTPUT" -name libcsamples.a | wc -l | tr -d ' ')" != "$slices" ]; then
	stale=1
fi
if [ "$stale" -eq 0 ]; then
	echo "$OUTPUT is up to date"
else
	NEW="${OUTPUT%.xcframework}.new.xcframework"
	rm -rf "$NEW"
	xcodebuild -create-xcframework "${libraries[@]}" -output "$NEW" > /dev/null
	rm -rf "$OUTPUT"
	mv "$NEW" "$OUTPUT"
	echo "built $OUTPUT ($CONFIG: $*)"
fi

# Xcode copies the xcframework's slice and headers into the build's products
# (BUILT_PRODUCTS_DIR/libcsamples.a, include/) as soon as the build starts, without
# waiting for this script, so the app would link the slice from before this
# build (Linxer's make-xcframework.sh found the same). The app links after
# this phase: put the slice just built there.
if [ -n "${BUILT_PRODUCTS_DIR:-}" ] && [ "$#" -eq 1 ]; then
	# Its headers too, copied there the same way (BUILT_PRODUCTS_DIR/include).
	mkdir -p "$BUILT_PRODUCTS_DIR/include"
	for header in "$HEADERS"/*; do
		if ! cmp -s "$header" "$BUILT_PRODUCTS_DIR/include/$(basename "$header")"; then
			cp "$header" "$BUILT_PRODUCTS_DIR/include/"
		fi
	done
	slice="build-${1}-metal/merged/$CONFIG/libcsamples.a"
	mkdir -p "$BUILT_PRODUCTS_DIR"
	if ! cmp -s "$slice" "$BUILT_PRODUCTS_DIR/libcsamples.a"; then
		cp "$slice" "$BUILT_PRODUCTS_DIR/libcsamples.a.new"
		mv "$BUILT_PRODUCTS_DIR/libcsamples.a.new" "$BUILT_PRODUCTS_DIR/libcsamples.a"
		echo "make-xcframework.sh: $BUILT_PRODUCTS_DIR/libcsamples.a is the $1 slice's $CONFIG archive"
	fi
fi
