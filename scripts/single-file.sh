#!/usr/bin/env bash

if [ -z "${BASH_VERSION:-}" ]; then
    exec bash "$0" "$@"
fi

set -euo pipefail
export LC_ALL=C
shopt -s nullglob

root="$(cd "$(dirname "$0")/.." && pwd)"
chunk_size=786432
if (( $# )); then
    echo 'run without arguments' >&2
    exit 1
fi
for tool in gzip base64 sha256sum jq; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "missing tool: $tool" >&2
        exit 1
    fi
done

temporary=''
trap 'if [[ -n "$temporary" ]]; then rm -rf -- "$temporary"; fi' EXIT

fail() {
    echo "$*" >&2
    exit 1
}

require_once() {
    if ! awk -v needle="$2" '
        { line = $0; while ((pos = index(line, needle))) {
            count++; line = substr(line, pos + length(needle))
        } }
        END { exit count != 1 }
    ' "$1"; then
        fail "unsupported loader: $1"
    fi
}

for name in web web-lite; do
    folder="$root/build/$name"
    file_name="john-gleep${name#web}.html"
    [[ -s "$folder/index.html" ]] || fail "missing build: $name; run scripts/build.sh"
    temporary="$(mktemp -d "$root/build/.single-file-$name.XXXXXX")"
    cp -- "$folder/index.html" "$temporary/clean.html"

    if grep -Eq 'const GODOT_THREADS_ENABLED = true;' "$temporary/clean.html"; then
        fail "unsupported export: $name; turn off threads"
    fi
    manifest="$(sed -nE 's/^loadSplitPck\(engine, (\{.*\})\);$/\1/p' "$temporary/clean.html")"
    [[ -n "$manifest" ]] || fail "missing parts: $name; run scripts/split-pck.sh"

    require_once "$folder/index.js" 'function _godot_js_pwa_cb(p_update_cb){if("serviceWorker"in navigator){'
    sed \
        -e 's#function _godot_js_pwa_cb(p_update_cb){if("serviceWorker"in navigator){#function _godot_js_pwa_cb(p_update_cb){if(/^https?:$/.test(location.protocol)\&\&"serviceWorker"in navigator){#' \
        -e 's#</[sS][cC][rR][iI][pP][tT]#<\\/script#g' \
        "$folder/index.js" > "$temporary/engine.js"

    worklets=("$folder/"index.*.worklet.js)
    (( ${#worklets[@]} )) || fail "missing audio loader: $name"
    printf 'const embeddedWorklets = {\n' > "$temporary/worklets.js"
    for worklet in "${worklets[@]}"; do
        file="$(basename "$worklet")"
        [[ "$file" =~ ^index(\.[a-zA-Z0-9_-]+)+\.worklet\.js$ ]] || fail "bad audio filename: $file"
        suffix="${file#index}"
        needle='return `${loadPath}'"$suffix"'`;'
        require_once "$temporary/engine.js" "$needle"
        awk -v needle="$needle" -v replacement="return embeddedWorklets['$file'];" '
            {
                pos = index($0, needle)
                if (pos) $0 = substr($0, 1, pos - 1) replacement substr($0, pos + length(needle))
                print
            }
        ' "$temporary/engine.js" > "$temporary/patched.js"
        mv -- "$temporary/patched.js" "$temporary/engine.js"
        {
            printf "    '%s': 'data:text/javascript;base64," "$file"
            base64 -w 0 "$worklet"
            printf "',\n"
        } >> "$temporary/worklets.js"
    done
    printf '};\n' >> "$temporary/worklets.js"

    for image in "$folder/"index*.png; do
        file="$(basename "$image")"
        [[ "$file" =~ ^index(\.[a-zA-Z0-9_-]+)*\.png$ ]] || fail "bad image filename: $file"
        { printf 'data:image/png;base64,'; base64 -w 0 "$image"; printf '\n'; } > "$temporary/image"
        add_icon=0
        if [[ "$file" == index.png ]] && ! grep -Eqi "<link[^>]*rel=['\"](shortcut[[:space:]]+)?icon['\"]" "$temporary/clean.html"; then
            add_icon=1
        fi
        awk -v image_file="$temporary/image" -v name="$file" -v add_icon="$add_icon" '
            function replace(text, needle, addition, result, pos) {
                while ((pos = index(text, needle))) {
                    result = result substr(text, 1, pos - 1) addition
                    text = substr(text, pos + length(needle))
                }
                return result text
            }
            BEGIN { getline image < image_file }
            {
                $0 = replace($0, name, image)
                if (add_icon && index($0, "</head>")) {
                    $0 = replace($0, "</head>", "<link rel=\"icon\" href=\"" image "\">\n</head>")
                }
                print
            }
        ' "$temporary/clean.html" > "$temporary/images.html"
        mv -- "$temporary/images.html" "$temporary/clean.html"
    done

    awk -v before="$temporary/before.html" -v after="$temporary/after.html" '
        {
            if (match($0, /<script[^>]*src=["\047]index[.]js["\047][^>]*><\/script>/)) {
                found++
                print substr($0, 1, RSTART - 1) > before
                print substr($0, RSTART + RLENGTH) > after
            } else {
                print > (found ? after : before)
            }
        }
        END { if (found != 1) exit 1 }
    ' "$temporary/clean.html" || fail "need one engine script: $name"

    output="$temporary/index.html"
    {
        cat -- "$temporary/before.html"
        printf '<script>\n'
        cat -- "$root/scripts/single-file-loader.js"
        printf '</script>\n'
    } > "$output"
    jq -r '.files[].parts[] | [.file, .zipped, .hash] | @tsv' <<< "$manifest" > "$temporary/parts"
    total="$(awk '{ sum += $2 } END { printf "%d", sum }' "$temporary/parts")"
    done=0
    while IFS=$'\t' read -r file size hash; do
        [[ -f "$folder/$file" && "$(stat -c %s "$folder/$file")" == "$size" ]] || fail "missing file or wrong size: $folder/$file"
        actual="$(sha256sum -- "$folder/$file")"
        [[ "${actual:0:16}" == "$hash" ]] || fail "bad checksum: $folder/$file"
        done=$((done + size))
        {
            base64 -w "$((chunk_size / 3 * 4))" "$folder/$file" |
                sed 's#^#<script type="application/octet-stream" class="embedded">#; s#$#</script>#'
            printf '<script>embedPart("%s", %s, %s);</script>\n' "$file" "$done" "$total"
        } >> "$output"
    done < "$temporary/parts"
    {
        printf '<script>\n'
        cat -- "$temporary/worklets.js" "$temporary/engine.js"
        printf '\n</script>\n'
        cat -- "$temporary/after.html"
    } >> "$output"
    chmod 644 "$output"
    mv -- "$output" "$root/build/$file_name"
    echo "made $root/build/$file_name"
    rm -rf -- "${temporary:?}"
    temporary=''
done
