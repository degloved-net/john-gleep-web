#!/usr/bin/env bash

if [ -z "${BASH_VERSION:-}" ]; then
    exec bash "$0" "$@"
fi

set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
source="$root/extension/src"
output="$root/extension/bin"
tools="$root/work/tools"
objects="$root/work/extension"
jobs="${JOBS:-$(nproc)}"

emscripten_version='4.0.20'
emscripten_build='c387d7a7e9537d0041d2c3ae71b7538cc978104e'
emscripten_sha256='a06e7ddda0c168f7ad52e6e0509c98db3545dcb254d3b9052e9e6b8423eaee7d'
godot_cpp_commit='7d69bf214ce5f4bd2a75ce9047f606bdd536e679'
godot_api='4.6'

emscripten="$tools/emscripten-$emscripten_version"
godot_cpp="$tools/godot-cpp"

fetch_emscripten() {
    [[ -x "$emscripten/emscripten/em++" ]] && return
    if [[ "$(uname -sm)" != 'Linux x86_64' ]]; then
        echo 'the pinned emscripten build is for linux x86_64' >&2
        exit 1
    fi
    local archive="$tools/emscripten-$emscripten_version.tar.xz"
    curl -fL --retry 3 -o "$archive" "https://storage.googleapis.com/webassembly/emscripten-releases-builds/linux/$emscripten_build/wasm-binaries.tar.xz"
    echo "$emscripten_sha256  $archive" | sha256sum -c -
    mkdir -p "$emscripten"
    tar -xJf "$archive" -C "$emscripten" --strip-components=1
    rm "$archive"
}

configure_emscripten() {
    export EM_CONFIG="$emscripten/config"
    export EM_CACHE="$tools/emscripten-cache"
    cat > "$EM_CONFIG" <<EOF
LLVM_ROOT = '$emscripten/bin'
BINARYEN_ROOT = '$emscripten'
NODE_JS = '$(command -v node)'
EOF
}

fetch_godot_cpp() {
    if [[ ! -d "$godot_cpp/.git" ]]; then
        git init -q "$godot_cpp"
        git -C "$godot_cpp" remote add origin https://github.com/godotengine/godot-cpp.git
    fi
    if [[ "$(git -C "$godot_cpp" rev-parse -q --verify HEAD || true)" != "$godot_cpp_commit" ]]; then
        git -C "$godot_cpp" fetch -q --depth 1 origin "$godot_cpp_commit"
        git -C "$godot_cpp" checkout -q "$godot_cpp_commit"
    fi
}

generate_bindings() {
    local bits="$1" target="$objects/bindings-$1"
    [[ -f "$target/done" ]] && return
    mkdir -p "$target"
    echo '{"enabled_classes": ["OS", "RefCounted"]}' > "$target/profile.json"
    cmake -S "$godot_cpp" -B "$target" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DGODOTCPP_API_VERSION="$godot_api" -DGODOTCPP_BUILD_PROFILE="$target/profile.json" "${@:2}"
    cmake --build "$target" --target generate_bindings
    touch "$target/done"
}

compile() {
    local target="$1" bindings="$objects/bindings-$2"
    shift 2
    local folder="$objects/$target"
    mkdir -p "$folder"
    printf '%s\0' "$@" \
        -std=c++17 -O3 -ffp-contract=off -fno-exceptions -fvisibility=hidden -ffunction-sections -fdata-sections \
        -DNDEBUG -ffile-prefix-map="$root/"= \
        -I"$godot_cpp/include" -I"$bindings/gen/include" > "$folder/command.new"
    cmp -s "$folder/command.new" "$folder/command" || mv "$folder/command.new" "$folder/command"
    find "$source" "$godot_cpp/src" "$bindings/gen/src" -name '*.cpp' -print0 |
        FOLDER="$folder" ROOT="$root" xargs -0 -P "$jobs" -I{} bash -c '
            mapfile -d "" -t command < "$FOLDER/command"
            name="${1#"$ROOT"/}"
            object="$FOLDER/${name//\//_}.o"
            [[ "$object" -nt "$1" && "$object" -nt "$FOLDER/command" && "$1" != "$ROOT/extension/"* ]] || "${command[@]}" -c "$1" -o "$object"
        ' _ {}
}

build_web() {
    local threads="$1"
    local target='web' suffix='' flags=(-msimd128 -sSIDE_MODULE=2 -sSUPPORT_LONGJMP=wasm -DWEB_ENABLED -DUNIX_ENABLED)
    if [[ "$threads" == yes ]]; then
        target='web-threads'
        suffix='.threads'
        flags+=(-pthread -DTHREADS_ENABLED)
    fi
    generate_bindings 32 -DCMAKE_TOOLCHAIN_FILE="$emscripten/emscripten/cmake/Modules/Platform/Emscripten.cmake"
    compile "$target" 32 "$emscripten/emscripten/em++" "${flags[@]}"
    mkdir -p "$output"
    "$emscripten/emscripten/em++" "${flags[@]}" -O3 -fno-exceptions -sWASM_BIGINT \
        -sEXPORTED_FUNCTIONS=_john_physics_init \
        "$objects/$target"/*.o -o "$output/libjohn_physics.web.template_release.wasm32$suffix.wasm"
}

build_linux() {
    generate_bindings 64
    compile linux 64 "${CXX:-g++}" -fPIC -DTHREADS_ENABLED -DLINUX_ENABLED -DUNIX_ENABLED
    mkdir -p "$output"
    "${CXX:-g++}" -shared -s -Wl,--gc-sections -static-libgcc -static-libstdc++ \
        "$objects/linux"/*.o -o "$output/libjohn_physics.linux.template_release.x86_64.so"
}

install_web() {
    local addon="${PROJECT:-$root/work/project}/addons/john_physics"
    if [[ ! -d "$addon" ]]; then
        echo "missing $addon" >&2
        exit 1
    fi
    mkdir -p "$addon/bin"
    cp "$output"/*.web.*.wasm "$addon/bin/"
    cp "$root/extension/john_physics.gdextension" "$addon/"
}

mkdir -p "$tools" "$objects"
case "${1:-web}" in
    web)
        fetch_godot_cpp
        fetch_emscripten
        configure_emscripten
        build_web no
        build_web yes
        ;;
    linux)
        fetch_godot_cpp
        build_linux
        ;;
    install)
        install_web
        ;;
    *)
        echo 'usage: build-extension.sh [web|linux|install]' >&2
        exit 1
        ;;
esac
