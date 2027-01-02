#!/usr/bin/env bash

if [ -z "${BASH_VERSION:-}" ]; then
    exec bash "$0" "$@"
fi

set -euo pipefail
shopt -s nullglob

root="$(cd "$(dirname "$0")/.." && pwd)"
source "$root/scripts/paths.sh"

fail() {
    echo "$*" >&2
    exit 1
}

[[ -f "$root/work/project/project.godot" ]] || fail 'missing work/project; run scripts/recover.sh first'
libraries=("$root/extension/bin/"*.wasm)
(( ${#libraries[@]} )) || fail 'missing extension/bin; run scripts/build-extension.sh first'
for tool in rsync ffmpeg jq node; do
    command -v "$tool" >/dev/null || fail "missing tool: $tool"
done
ask_path godot 'godot executable' "$(command -v godot || true)"
command -v "$godot" >/dev/null || fail 'godot executable not found'
[[ "$("$godot" --version)" == 4.6.1.* ]] || fail 'use godot 4.6.1 with its web export templates'

project="$(mktemp -d "$root/work/export.XXXXXX")"
trap 'rm -rf -- "${project:?}"' EXIT
sed 's#^#/#; p; s#$#.import#' "$root/scripts/unused-files.txt" > "$project.skip"
rsync -a --exclude .git --exclude /.godot/editor --exclude /.godot/exported --exclude /bench --exclude /.autoconverted --exclude-from "$project.skip" "$root/work/project/" "$project/"
rm -- "$project.skip"
cp -- "${libraries[@]}" "$project/addons/john_physics/bin/"

add_loading_screen() {
    local name found art=()
    for name in library_hero.jpg logo.png; do
        found="$(find -L "$HOME/.steam/steam/appcache/librarycache/4739500" "$HOME/.local/share/Steam/appcache/librarycache/4739500" -name "$name" -print -quit 2>/dev/null || true)"
        if [[ -z "$found" ]]; then echo "note: steam has no $name for the loading screen"; fi
        art+=("$found")
    done
    node "$root/scripts/loading-screen.mjs" "$1" 'John Gleep' '#0aff84' '#0d0207' "${art[@]}"
}

run_godot() {
    local log="$1"
    shift
    "$godot" --headless --path "$project" "$@" 2>&1 | tee "$log"
    if grep -E '^SCRIPT ERROR:|^ERROR:' "$log" | grep -vE '^ERROR: ([0-9]+ (resources still in use|RID allocations)|Pages in use exist|Condition "!actions.custom_samplers)'; then
        fail "godot failed; see $log"
    fi
}

make_lite() {
    local file
    while IFS= read -r -d '' file; do
        while (( $(jobs -rp | wc -l) >= $(nproc) )); do wait -n; done
        {
            ffmpeg -nostdin -v error -y -i "$file" -map 0:a -map_metadata -1 -af volume=0 -ac 1 -ar 8000 "$file.new.${file##*.}"
            mv -- "$file.new.${file##*.}" "$file"
        } &
    done < <(find "$project" -type f \( -name '*.ogg' -o -name '*.wav' -o -name '*.mp3' \) -print0)
    wait
    find "$project/.godot/imported" -type f \( -name '*.oggvorbisstr' -o -name '*.sample' -o -name '*.mp3str' \
        -o -name '*.ogg-*.md5' -o -name '*.wav-*.md5' -o -name '*.mp3-*.md5' \) -delete
    run_godot "$root/work/import.log" --import
    "$godot" --headless --script "$root/scripts/shrink-textures.gd" -- "$project"
    sed -i 's/^custom_features=.*/custom_features="lite"/' "$project/export_presets.cfg"
}

run_godot "$root/work/import.log" --import
for name in web web-lite; do
    output="$root/build/$name"
    if [[ "$name" == web-lite ]]; then make_lite; fi
    rm -rf -- "${output:?}"
    mkdir -p "$output"
    run_godot "$root/work/$name.log" --rendering-method gl_compatibility --export-release web "$output/index.html"
    for file in index.html index.pck index.wasm index.side.wasm; do
        [[ -s "$output/$file" ]] || fail "missing export: $output/$file"
    done
    add_loading_screen "$output/index.html"
    echo "exported $output"
done

bash "$root/scripts/split-pck.sh"
bash "$root/scripts/single-file.sh"
du -sh "$root/build"/*
