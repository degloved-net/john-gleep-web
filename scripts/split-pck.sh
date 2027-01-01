#!/usr/bin/env bash

if [ -z "${BASH_VERSION:-}" ]; then
    exec bash "$0" "$@"
fi

set -euo pipefail
shopt -s nullglob

root="$(cd "$(dirname "$0")/.." && pwd)"
part_size=8388608
if (( $# )); then
    echo 'run without arguments to split both builds' >&2
    exit 1
fi

fail() {
    echo "$*" >&2
    exit 1
}

replace_once() {
    local file="$1" from="$2" to="$3"
    awk -v from="$from" -v to="$to" '
        {
            line = $0
            result = ""
            while ((pos = index(line, from))) {
                count++
                result = result substr(line, 1, pos - 1) to
                line = substr(line, pos + length(from))
            }
            print result line
        }
        END { exit count != 1 }
    ' "$file" > "$file.new" || fail "unsupported loader: $file"
    mv -- "$file.new" "$file"
}

[[ -s "$root/scripts/pck-loader.js" ]] || fail 'missing scripts/pck-loader.js'
for tool in gzip jq sha256sum; do
    command -v "$tool" >/dev/null || fail "missing tool: $tool"
done

for name in web web-lite; do
    folder="$root/build/$name"
    [[ -s "$folder/index.html" ]] || fail "missing build: $name; run scripts/build.sh first"
    if [[ ! -s "$folder/index.pck" ]]; then
        if [[ -s "$folder/index.pck.part-0000" ]] && grep -q 'loadSplitPck(engine, {' "$folder/index.html"; then
            echo "already split: $name"
            continue
        fi
        fail "missing pack: $name; run scripts/build.sh first"
    fi

    files='{}'
    for file in "$folder/"*.wasm "$folder/index.pck"; do
        asset="$(basename "$file")"
        split -b "$part_size" -d -a 4 "$file" "$file.part-"
        sizes="$(stat -c '%n %s' "$file".part-*)"
        printf '%s\0' "$file".part-* | xargs -0 -n 1 -P "$(nproc)" gzip -n -9
        parts=()
        while read -r part size; do
            mv -- "$part.gz" "$part"
            hash="$(sha256sum "$part")"
            parts+=("$(jq -nc --arg file "$(basename "$part")" --arg hash "${hash:0:16}" --argjson size "$size" \
                --argjson zipped "$(stat -c %s "$part")" '{file: $file, hash: $hash, size: $size, zipped: $zipped}')")
        done <<< "$sizes"
        files="$(printf '%s\n' "${parts[@]}" | jq -sc --argjson files "$files" --arg asset "$asset" \
            --argjson size "$(stat -c %s "$file")" --argjson part "$part_size" \
            '. as $parts | $files | .[$asset] = {size: $size, partSize: $part, parts: $parts}')"
        rm -- "$file"
    done
    manifest="$(jq -nc --arg name "john-gleep-$name" --argjson files "$files" '{name: $name, files: $files}')"

    replace_once "$folder/index.js" 'fetch(file).then(function (response) {' 'loadGameFile(file).then(function (response) {'
    replace_once "$folder/index.js" 'await fetch(url,{credentials:"same-origin"});if(response.ok)' 'await loadGameFile(url);if(response.ok)'
    replace_once "$folder/index.js" 'FS.writeFile(path,new Uint8Array(buffer))}};var GodotOS=' \
        'FS.writeFile(path,new Uint8Array(buffer));if(buffer.pack){mountPack(FS.lookupPath(path).node,buffer.pack)}}};var GodotOS='

    replace_once "$folder/index.js" 'var prevScissorTest=gl.getParameter(3089)' 'var prevScissorTest=gl.isEnabled(3089)'

    printf '%s\n' "$manifest" > "$folder/manifest.json"
    awk -v loader="$root/scripts/pck-loader.js" -v manifest="$folder/manifest.json" '
        { print }
        /^const engine = new Engine\(/ {
            while ((getline line < loader) > 0) print line
            getline line < manifest
            print "loadSplitPck(engine, " line ");"
            found++
        }
        END { exit found != 1 }
    ' "$folder/index.html" > "$folder/index.html.new" || fail "use the default godot html page: $name"
    mv -- "$folder/index.html.new" "$folder/index.html"
    rm -- "$folder/manifest.json"
    echo "split pack: $name"
done
