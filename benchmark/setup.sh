#!/usr/bin/env bash
# Creates the conda environment and builds the pinned tools in $WORK. Finished parts are skipped.
# usage: setup.sh WORK
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WORK=$1
source "$HERE/versions.sh"
mkdir -p "$WORK/tools"
JOBS=${BUILD_JOBS:-4}

if [ ! -e "$WORK/env/.ok" ] || ! cmp -s "$HERE/environment.yml" "$WORK/env/.ok"; then
    CONDA=${CONDA_EXE:-}
    for name in mamba micromamba conda; do
        [ -n "$CONDA" ] || CONDA=$(command -v $name || true)
    done
    for dir in "$HOME/miniforge3" "$HOME/mambaforge" "$HOME/miniconda3"; do
        if [ -z "$CONDA" ] && [ -x "$dir/bin/conda" ]; then CONDA=$dir/bin/conda; fi
    done
    [ -n "$CONDA" ] || { echo "No conda found. Install Miniforge (https://conda-forge.org/download/) or set CONDA_EXE." >&2; exit 1; }
    echo "Creating the conda environment in $WORK/env"
    rm -rf "$WORK/env"
    "$CONDA" env create -q -y -p "$WORK/env" -f "$HERE/environment.yml"
    cp "$HERE/environment.yml" "$WORK/env/.ok"
fi

export PATH=$WORK/env/bin:$PATH CONDA_PREFIX=$WORK/env
export CC=$WORK/env/bin/cc CXX=$WORK/env/bin/c++ CMAKE_PREFIX_PATH=$WORK/env OPENSSL_ROOT_DIR=$WORK/env
export PKG_CONFIG_PATH=$WORK/env/lib/pkgconfig CARGO_HOME=$WORK/tools/cargo
# The programs must find the libraries of the environment without activating it.
export LDFLAGS="-L$WORK/env/lib -Wl,-rpath,$WORK/env/lib" CPPFLAGS="-I$WORK/env/include"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=$CC CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=$CC

# tool NAME REPO REVISION OPTIONS BUILD_FUNCTION: clone, check out and build once per revision and options.
tool() {
    local name=$1 repo=$2 ref=$3 options=$4 build=$5 dir=$WORK/tools/$1 commit
    if [ ! -d "$dir/.git" ]; then git clone -q "$repo" "$dir"; fi
    if ! git -C "$dir" cat-file -e "$ref^{commit}" 2>/dev/null || [[ ! $ref =~ ^[0-9a-f]{40}$ ]]; then
        git -C "$dir" fetch -q --tags origin
    fi
    commit=$(git -C "$dir" rev-parse -q --verify "origin/$ref^{commit}" || git -C "$dir" rev-parse --verify "$ref^{commit}")
    if [ "$(cat "$dir/.built" 2>/dev/null)" = "$commit $options" ]; then return; fi
    echo "Building $name at ${commit:0:9} (log: $dir/build.log)"
    rm -f "$dir/.built"
    git -C "$dir" checkout -q "$commit"
    git -C "$dir" submodule -q update --init --recursive
    if ! (cd "$dir" && $build) > "$dir/build.log" 2>&1; then
        tail -20 "$dir/build.log" >&2
        echo "Building $name failed, see $dir/build.log" >&2
        exit 1
    fi
    echo "$commit $options" > "$dir/.built"
}

build_bubblegun2() {
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUBBLEGUN_WITH_LIBDEFLATE=ON -DCMAKE_BUILD_RPATH="$WORK/env/lib"
    cmake --build build -j "$JOBS" --target bubblegun_cpp
}
build_bubblegun() {
    "$WORK/env/bin/python" -m pip install --no-deps --no-build-isolation --force-reinstall .
}
build_bubblefinder() {
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSB_NATIVE_OPTIMIZATIONS="$BF_NATIVE" -DCMAKE_BUILD_RPATH="$WORK/env/lib"
    cmake --build build -j "$JOBS" --target BubbleFinder
}
build_billi() { make clean && make -j "$JOBS" CXX="$CXX" LDFLAGS="-lstdc++fs $LDFLAGS"; }
build_gfatools() { make -j "$JOBS" CC="$CC" INCLUDES="$CPPFLAGS" LIBS="$LDFLAGS -lz" gfatools; }

[ -n "${BG2:-}" ] || tool bubblegun2 "$BG2_REPO" "$BG2_REF" libdeflate=ON build_bubblegun2
# BubbleGun is installed in the environment, so a new environment needs it again.
tool bubblegun "$BUBBLEGUN_REPO" "$BUBBLEGUN_REF" "env=$(stat -c %Y "$WORK/env/.ok")" build_bubblegun
[ -n "${BF:-}" ] || tool bubblefinder "$BF_REPO" "$BF_REF" "native=$BF_NATIVE" build_bubblefinder
[ -n "${BILLI:-}" ] || tool billi "$BILLI_REPO" "$BILLI_REF" - build_billi
tool gfatools "$GFATOOLS_REPO" "$GFATOOLS_REF" - build_gfatools
if [ "$HERE/gfa_tool.cpp" -nt "$WORK/tools/gfa_tool" ]; then
    "$CXX" -std=c++17 -O3 -Wall -Wextra -o "$WORK/tools/gfa_tool" "$HERE/gfa_tool.cpp" $LDFLAGS
fi
