#!/usr/bin/env bash
# Writes Framework/'s files into each sample that is on the framework
# (Framework/samples.txt), under Samples/<sample>/Framework/. Overwrites only
# the files Framework/files.txt lists; never deletes. A sample's copy is
# never edited in place: edit Framework/ and run this.
#
# Usage: ./sync_framework.sh [sample...]   (default: every sample on the framework)
set -euo pipefail
cd "$(dirname "$0")"

files=()
while IFS= read -r line; do files+=("$line"); done < <(grep -v '^[[:space:]]*\(#\|$\)' Framework/files.txt)
listed=()
while IFS= read -r line; do listed+=("$line"); done < <(grep -v '^[[:space:]]*\(#\|$\)' Framework/samples.txt)

if [ "$#" -gt 0 ]; then
	samples=("$@")
else
	samples=("${listed[@]}")
fi

for sample in "${samples[@]}"; do
	# A sample is a name, never a path: one of the folders under Samples/.
	if [[ ! "$sample" =~ ^[A-Za-z0-9_]+$ ]] || [ ! -d "Samples/$sample" ]; then
		echo "sync_framework.sh: $sample: not a folder under Samples/" >&2
		exit 2
	fi
	mkdir -p "Samples/$sample/Framework"
	for file in "${files[@]}"; do
		cp "Framework/$file" "Samples/$sample/Framework/$file"
	done
	echo "$sample: ${#files[@]} files"
done
