#!/usr/bin/env bash
# Runs every sample on the framework (Framework/samples.txt), or the ones
# named, on every hardware adapter (or the --device ones), under the API's
# validation, each run --frames 300 --capture, and compares each capture
# with the sample's reference image for that adapter
# (Samples/<sample>/reference/<backend>-<driver>.png) within its tolerance
# (reference/tolerance.txt, else imgcmp's defaults).
#
# Two forms, chosen by RUN_ALL_PRESET (linux-vulkan by default on Linux,
# macos-metal on macOS; either's -asan or -tsan preset runs the same under
# that sanitizer, any report a non-zero exit):
# - linux-vulkan: the Vulkan validation layer in three modes - validation,
#   synchronization validation, GPU-assisted validation.
# - macos-metal: Metal's validation in two modes, warnings fatal (an assert
#   ends the run with a non-zero exit, its log kept): api
#   (MTL_DEBUG_LAYER) and shader (that and MTL_SHADER_VALIDATION). There
#   is no layer log to read, no Wayland display or session lock to check
#   (a hidden window still exits 3), and no kernel log of GPU resets. The
#   samples CMakeLists.txt leaves out on Metal (Bundles, HelloBundles,
#   DynamicIndexing) are "refused", not built.
#
# A run fails on: any layer message (Vulkan; GPU-AV's notices of its own
# settings excepted, Tools/gpuav_allow.txt), the layer not loaded, a non-zero exit
# (77, a feature the adapter lacks, is "refused" where the adapter doesn't
# report the feature, and a failure where it does), a capture over
# tolerance, or a time limit passed (Samples/<sample>/limits.txt, else
# 600 s). A window hidden or a locked screen is "not run", and any run not
# run, or no run at all, is a non-zero exit, never a pass.
#
# Builds the Debug preset first (carrottus loads the validation layer only
# in Debug). Writes only under build-<preset>/run_all/<date>/, and reads
# reference/ without ever writing there: references are copied in by hand,
# each looked at. Plain bash 3.2 (the Mac's): no mapfile, no associative
# arrays.
#
#   ./run_all.sh [--device N]... [--modes MODES] [--frames N]
#                [--against DIR] [--no-reference] [sample...]
#
#   --modes MODES  comma-separated: validation, sync, gpuav (Vulkan, all
#                  three by default) or api, shader (Metal, both by default).
#
#   --device N     an adapter crgpu_adapters lists (repeatable); a software
#                  one (llvmpipe) only this way, its runs limited to 600 s.
#   --against DIR  compare with DIR/<sample>/<variant>.png instead of the
#                  references (read only): the captures from before a move.
#   --no-reference a missing reference is not a failure (Parts 1 and 2a).
#
# Exit: 0 every run passed; 1 a run failed; 3 a run not run (hidden window,
# locked screen, no display) and none failed; 4 the GPU was reset under a
# run (the kernel's log), which invalidates the rest; 2 a bad argument or
# the build failed.
set -euo pipefail
cd "$(dirname "$0")"

if [ "$(uname -s)" = Darwin ]; then
	preset="${RUN_ALL_PRESET:-macos-metal}"
else
	preset="${RUN_ALL_PRESET:-linux-vulkan}"
fi
case "$preset" in
linux-vulkan|linux-vulkan-asan|linux-vulkan-tsan) backend=vulkan; modes="validation,sync,gpuav"; mode_pattern='^(validation|sync|gpuav)(,(validation|sync|gpuav))*$' ;;
macos-metal|macos-metal-asan|macos-metal-tsan) backend=metal; modes="api,shader"; mode_pattern='^(api|shader)(,(api|shader))*$' ;;
*) echo "RUN_ALL_PRESET $preset: linux-vulkan or macos-metal, or their -asan or -tsan" >&2; exit 2 ;;
esac
frames=300
against=""
no_reference=0
devices=()
samples=()
while [ "$#" -gt 0 ]; do
	case "$1" in
	--device)
		[[ "${2:-}" =~ ^[0-9]{1,2}$ ]] || { echo "--device: a number" >&2; exit 2; }
		devices+=("$2"); shift 2 ;;
	--modes)
		[[ "${2:-}" =~ $mode_pattern ]] || { echo "--modes: $modes, comma-separated" >&2; exit 2; }
		modes="$2"; shift 2 ;;
	--frames)
		[[ "${2:-}" =~ ^[1-9][0-9]{0,5}$ ]] || { echo "--frames: 1 to 999999" >&2; exit 2; }
		frames="$2"; shift 2 ;;
	--against)
		[ -d "${2:-}" ] || { echo "--against: a directory" >&2; exit 2; }
		against="$(realpath "$2")"; shift 2 ;;
	--no-reference)
		no_reference=1; shift ;;
	--help|-h)
		sed -n '2,/^set -euo/p' "$0" | sed '$d'; exit 0 ;;
	-*)
		echo "$1: not an option (--help)" >&2; exit 2 ;;
	*)
		samples+=("$1"); shift ;;
	esac
done

on_framework=()
while IFS= read -r line; do on_framework+=("$line"); done < <(grep -v '^[[:space:]]*\(#\|$\)' Framework/samples.txt)
if [ "${#samples[@]}" -eq 0 ]; then
	samples=("${on_framework[@]}")
fi
for sample in "${samples[@]}"; do
	# A name, never a path: a folder under Samples/ on the framework.
	if [[ ! "$sample" =~ ^[A-Za-z0-9_]+$ ]] || [ ! -d "Samples/$sample" ] || ! printf '%s\n' "${on_framework[@]}" | grep -qxF "$sample"; then
		echo "$sample: not a sample on the framework (Framework/samples.txt)" >&2
		exit 2
	fi
done

build="build-$preset"
# The Debug build, never a stale one.
if [ ! -f "$build/CMakeCache.txt" ]; then
	cmake --preset "$preset" > /dev/null || { echo "configuring $preset failed" >&2; exit 2; }
fi
cmake --build --preset "$preset-debug" > /dev/null || { echo "building $preset Debug failed" >&2; exit 2; }

stamp="$(date +%Y-%m-%d_%H%M%S)_$$"
out="$build/run_all/$stamp"
mkdir -p "$out"
summary="$out/summary.txt"
exec > >(tee "$summary") 2>&1

if [ "$backend" = vulkan ]; then
	export SDL_VIDEO_DRIVER=wayland
	if [ -z "${WAYLAND_DISPLAY:-}" ] || [ ! -S "${XDG_RUNTIME_DIR:-/nonexistent}/$WAYLAND_DISPLAY" ]; then
		echo "not run: no Wayland display (WAYLAND_DISPLAY, XDG_RUNTIME_DIR)"
		exit 3
	fi
	session="$(loginctl list-sessions --no-legend 2>/dev/null | awk '{print $1}' | while read -r id; do
		[ "$(loginctl show-session "$id" -p Type --value 2>/dev/null)" = wayland ] && echo "$id" && break; done || true)"
	if [ -n "$session" ] && [ "$(loginctl show-session "$session" -p LockedHint --value)" != no ]; then
		echo "not run: locked (session $session)"
		exit 3
	fi
	mesa="$(vulkaninfo --summary 2>/dev/null | sed -n 's/^[[:space:]]*driverInfo[[:space:]]*=[[:space:]]*//p' | head -1)"
else
	# macOS: no display or lock check (a hidden window still exits 3); the
	# driver is the OS's.
	mesa="macOS $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
fi
echo "run_all.sh $stamp: preset $preset, Debug, --frames $frames, modes $modes"
echo "kernel $(uname -r); driver ${mesa:-unknown}; Vulkan SDK ${VULKAN_SDK:-none}"
echo "carrottus $(git -C ../carrottus rev-parse --short HEAD 2>/dev/null || echo '?'); crgpusamples $(git rev-parse --short HEAD)"

adapter_lines=()
while IFS= read -r line; do adapter_lines+=("$line"); done < <("$build/Tools/Debug/crgpu_adapters")
if [ "${#adapter_lines[@]}" -eq 0 ]; then
	echo "no adapter listed"
	exit 1
fi
selected=()
for line in "${adapter_lines[@]}"; do
	IFS=$'\t' read -r index key kind features description <<< "$line"
	if [ "${#devices[@]}" -gt 0 ]; then
		printf '%s\n' "${devices[@]}" | grep -qxF "$index" && selected+=("$line") || true
	elif [ "$kind" = hardware ]; then
		selected+=("$line")
	fi
done
for device in ${devices[@]+"${devices[@]}"}; do
	printf '%s\n' "${adapter_lines[@]}" | cut -f1 | grep -qxF "$device" || { echo "--device $device: not an adapter"; exit 2; }
done

# allow_text <id>: the text Tools/gpuav_allow.txt allows for that message
# id, or nothing.
allow_text() {
	awk -F '\t' -v id="$1" '$1 == id && $1 !~ /^#/ { print $2; exit }' Tools/gpuav_allow.txt
}

# limited <seconds> <command...>: runs it, killed past the limit (124 from
# timeout, 142 from the alarm where there is no timeout, as on macOS).
limited() {
	local seconds="$1"
	shift
	if command -v timeout > /dev/null; then
		timeout -k 10 "$seconds" "$@"
	else
		perl -e 'alarm shift; exec @ARGV or exit 127' "$seconds" "$@"
	fi
}

# Judges a layer log: prints "<errors> <allowed>" and the offending
# messages' first lines to the run's verdict.
judge_layer_log() {
	local log="$1" mode="$2" bad=0 allowed=0 id
	[ -s "$log" ] || { echo "0 0"; return; }
	while IFS= read -r header; do
		id="$(sed -n 's/^Validation [A-Za-z]*: \[ \([^ ]*\) \].*/\1/p' <<< "$header")"
		if [ "$mode" = gpuav ] && [ -n "$id" ] && [ -n "$(allow_text "$id")" ] && [[ "$id" != VUID-* && "$id" != SYNC-* ]]; then
			allowed=$((allowed + 1))
		else
			bad=$((bad + 1))
		fi
	done < <(grep -E '^Validation [A-Za-z]+:' "$log")
	# A message not in the "Validation ...:" form at all counts too.
	if [ "$bad" -eq 0 ] && [ "$allowed" -eq 0 ]; then
		bad=1
	fi
	# Each allowed one's text must be there too.
	if [ "$mode" = gpuav ]; then
		while IFS=$'\t' read -r id text; do
			[[ -z "$id" || "$id" == \#* ]] && continue
			if grep -q "\[ $id \]" "$log" && ! grep -qF "$text" "$log"; then
				bad=$((bad + 1))
			fi
		done < Tools/gpuav_allow.txt
	fi
	echo "$bad $allowed"
}

passed=0
failed=0
refused=0
not_run=0
reset=0
for line in "${selected[@]}"; do
	IFS=$'\t' read -r index key kind features description <<< "$line"
	echo
	echo "== adapter $index: $description ($key, $kind)"
	for sample in "${samples[@]}"; do
		exe="$build/Samples/$sample/Debug/$sample"
		# On Metal, CMakeLists.txt leaves out the samples on extensions
		# Metal lacks (CRGPU_EXT_BUNDLES, CRGPU_EXT_BINDLESS): no
		# executable after the build is "not built", never a failure.
		# Elsewhere every sample builds, and a missing one fails below.
		if [ "$backend" = metal ] && [ ! -e "$exe" ]; then
			printf '%-8s %s: not built for %s (CMakeLists.txt leaves it out)\n' "REFUSED" "$sample" "$preset"
			refused=$((refused + 1))
			continue
		fi
		needs=""
		[ -f "Samples/$sample/features.txt" ] && needs="$(grep -v '^#' "Samples/$sample/features.txt" | tr '\n' ' ')"
		expected=1
		for feature in $needs; do
			[[ " $features " == *" $feature "* ]] || expected=0
		done
		# Variants: Samples/<sample>/runs.txt, "<name> <arguments...>" a line;
		# one, "default", with no arguments otherwise.
		variants=("default")
		if [ -f "Samples/$sample/runs.txt" ]; then
			variants=()
			while IFS= read -r line; do variants+=("$line"); done < <(grep -v '^[[:space:]]*\(#\|$\)' "Samples/$sample/runs.txt")
		fi
		for variant_line in "${variants[@]}"; do
			read -r variant variant_args <<< "$variant_line"
			[[ "$variant" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "Samples/$sample/runs.txt: $variant: a name of letters, digits, - and _"; exit 2; }
			for mode in ${modes//,/ }; do
				run="$out/$sample/$index-$key/$variant/$mode"
				mkdir -p "$run"
				limit=600
				if [ "$kind" = hardware ] && [ -f "Samples/$sample/limits.txt" ]; then
					measured="$(awk -v m="$mode" '$1 == m { print $2 }' "Samples/$sample/limits.txt")"
					[[ "$measured" =~ ^[0-9]+$ ]] && limit="$measured"
				fi
				case "$mode" in
				validation) env_mode=(VK_LOADER_DEBUG=layer) ;;
				sync) env_mode=(VK_LOADER_DEBUG=layer VK_LAYER_VALIDATE_SYNC=1) ;;
				gpuav) env_mode=(VK_LOADER_DEBUG=layer VK_LAYER_GPUAV_ENABLE=1) ;;
				api) env_mode=(MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_WARNING_MODE=assert) ;;
				shader) env_mode=(MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_WARNING_MODE=assert MTL_SHADER_VALIDATION=1) ;;
				esac
				started="$(date '+%Y-%m-%d %H:%M:%S')"
				t0="$(date +%s.%N)"
				code=0
				# shellcheck disable=SC2086
				limited "$limit" env VK_LAYER_LOG_FILENAME="$run/layer.txt" VK_LAYER_DEBUG_ACTION=VK_DBG_LAYER_ACTION_LOG_MSG \
					VK_LAYER_REPORT_FLAGS=error,warn,perf "${env_mode[@]}" \
					"$exe" --device "$index" --frames "$frames" --capture "$run/capture.png" $variant_args \
					> "$run/stdout.txt" 2> "$run/loader.txt" || code=$?
				seconds="$(echo "$(date +%s.%N) - $t0" | bc)"
				verdict=""
				detail=""
				if [ "$code" -eq 124 ] || [ "$code" -eq 137 ] || [ "$code" -eq 142 ]; then
					verdict="FAIL"; detail="hung: past ${limit} s"
				elif [ "$code" -eq 3 ]; then
					verdict="NOT RUN"; detail="window hidden"
				elif [ "$code" -eq 77 ]; then
					if [ "$expected" -eq 1 ]; then verdict="FAIL"; detail="refused (77) on an adapter that reports $needs"
					else verdict="REFUSED"; detail="the adapter lacks $needs"; fi
				elif [ "$code" -ne 0 ]; then
					verdict="FAIL"; detail="exit $code"
				elif [ "$expected" -eq 0 ]; then
					verdict="FAIL"; detail="ran on an adapter that lacks $needs"
				fi
				if [ "$code" -eq 124 ] || [ "$code" -eq 137 ] || [ "$code" -eq 142 ] || grep -qi 'device lost\|DEVICE_LOST' "$run/stdout.txt" "$run/loader.txt"; then
					if journalctl -k --since "$started" 2>/dev/null | grep -Eq 'amdgpu.*(ring .* timeout|GPU reset)'; then
						journalctl -k --since "$started" > "$run/kernel.txt" 2>&1 || true
						verdict="FAIL"; detail="$detail; the GPU was reset (kernel.txt)"; reset=1
					fi
				fi
				if [ -z "$verdict" ] && [ "$backend" = vulkan ]; then
					if ! grep -q 'Insert instance layer "VK_LAYER_KHRONOS_validation"' "$run/loader.txt"; then
						verdict="FAIL"; detail="the validation layer didn't load"
					fi
				fi
				allowed=0
				if [ "$backend" = vulkan ] && { [ -z "$verdict" ] || [ "$verdict" = REFUSED ]; }; then
					read -r bad allowed <<< "$(judge_layer_log "$run/layer.txt" "$mode")"
					if [ "$bad" -ne 0 ]; then
						verdict="FAIL"; detail="$bad layer message(s): $(grep -E '^Validation [A-Za-z]+:' "$run/layer.txt" | head -3 | tr '\n' ' ')"
					fi
				fi
				if [ -z "$verdict" ]; then
					if [ -n "$against" ]; then
						reference="$against/$sample/$variant.png"
						tolerance=()
					else
						suffix=""; [ "$variant" != default ] && suffix="-$variant"
						reference="Samples/$sample/reference/$key$suffix.png"
						tolerance=()
						[ -f "Samples/$sample/reference/tolerance.txt" ] && tolerance=(--tolerance "Samples/$sample/reference/tolerance.txt")
					fi
					if [ ! -f "$reference" ]; then
						if [ "$no_reference" -eq 1 ]; then
							verdict="PASS"; detail="no reference ($reference): not compared"
						else
							verdict="FAIL"; detail="no reference $reference"
						fi
					else
						compared="$("$build/Tools/Debug/imgcmp" ${tolerance[@]+"${tolerance[@]}"} "$run/capture.png" "$reference" 2>&1)" && verdict="PASS" || verdict="FAIL"
						detail="against $reference: $compared"
						if [ "$verdict" = FAIL ] && [ -f "${reference%.png}.driver.txt" ] && [ "$(cat "${reference%.png}.driver.txt")" != "$mesa" ]; then
							detail="$detail; driver changed (reference on $(cat "${reference%.png}.driver.txt"), now $mesa): for the user"
						fi
					fi
				fi
				[ "$allowed" -gt 0 ] && detail="$detail; $allowed GPU-AV settings notice(s) allowed"
				printf '%-8s %s %s %s: %ss; %s\n' "$verdict" "$sample" "$variant" "$mode" "$seconds" "$detail"
				case "$verdict" in
				PASS) passed=$((passed + 1)) ;;
				REFUSED) refused=$((refused + 1)) ;;
				"NOT RUN") not_run=$((not_run + 1)) ;;
				*) failed=$((failed + 1)) ;;
				esac
				if [ "$reset" -eq 1 ]; then
					echo "The GPU was reset: the runs after it are not to be trusted. Stopping."
					echo "summary: $passed passed, $failed failed, $refused refused, $not_run not run; $out"
					exit 4
				fi
			done
		done
	done
done

echo
echo "summary: $passed passed, $failed failed, $refused refused, $not_run not run; $out"
if [ "$failed" -ne 0 ]; then
	exit 1
fi
if [ "$not_run" -ne 0 ] || [ "$passed" -eq 0 ]; then
	exit 3
fi
exit 0
