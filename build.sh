#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Genoxd
# Builds the lagbgone engine (a 32-bit PE DLL that lagbgone.lua loads through LuaCore) and checks it: nothing may be
# registered to run at process exit or built by a constructor when the DLL loads, and the Lua entry point must be
# exported. Installs nothing: an add-on folder takes out/_lagbgone.dll as libs/_lagbgone.dll, beside lagbgone.lua.
# out/_lagbgone.built says which kind this build made, and the md5 it had.
#   build.sh         the release engine
#   build.sh debug   the debug engine: the same source plus src/debug.h and src/debug.inl (diagnostics and test hooks)
#   LAGB_BUILD_DIR   the folder that receives out/ (default: this folder)
#   LUA_INC          Lua 5.1's headers (default: /usr/include/lua5.1)
#   LUA_IMPLIB       the import library of Windower's LuaCore.dll (default: lib/libLuaCore.a, kept here)
#   src/haze_ps.h    is generated, not built: after editing src/haze.psa, run python3 tools/psasm.py src/haze.psa src/haze_ps.h kHazePs
# The engine is one translation unit (src/lagbgone.cpp includes every part's .cpp), so the compiler would let any part
# use any other part's names; check_parts compiles each part on its own to refuse that.
set -euo pipefail
cd "$(dirname "$0")"
LUA_INC=${LUA_INC:-/usr/include/lua5.1}
LUA_IMPLIB=$(realpath "${LUA_IMPLIB:-lib/libLuaCore.a}")
build=${LAGB_BUILD_DIR:-$(pwd)}
mkdir -p "$build/out"
flags=(-std=c++17 -O2 -msse2 -mfpmath=sse -mstackrealign -fno-omit-frame-pointer -Wall -Wextra -I"$LUA_INC")
release_flags=("${flags[@]}")
kind=release
if [ "${1:-}" = debug ]; then
    kind=debug
    flags+=(-DLAGB_DEBUG=1)
fi

# A part is the .cpp files that include its header first (skin.h for the skinning, ...). Each part's files, in the order
# src/lagbgone.cpp includes them, are compiled together and alone, syntax only, with the release flags and with the debug
# flags: a part that names anything the headers it includes do not declare fails here. Its own files may share names.
check_parts() {
    local dir="$build/out/parts" file header unit kind pid failed=0 pids=()
    rm -rf "$dir"
    mkdir -p "$dir"
    for file in $(grep -oE '^#include "[a-z0-9_]+\.cpp"' src/lagbgone.cpp | cut -d'"' -f2); do
        header=$(grep -m1 -oE '^#include "[a-z0-9_]+\.h"' "src/$file" | cut -d'"' -f2 || true)
        if [ -z "$header" ]; then
            echo "BUILD FAILED: src/$file includes no part header first"; exit 1
        fi
        echo "#include \"$file\"" >> "$dir/${header%.h}.part.cpp"  # not ${header%.h}.cpp: trim.cpp would include itself
    done
    for unit in "$dir"/*.part.cpp; do
        [ -e "$unit" ] || continue
        for kind in release debug; do
            local extra=()
            [ "$kind" = debug ] && extra=(-DLAGB_DEBUG=1)
            i686-w64-mingw32-g++ "${release_flags[@]}" "${extra[@]}" -Wno-unused-function -I"$(pwd)/src" -fsyntax-only \
                "$unit" 2> "$unit.$kind.log" &
            pids+=($!)
        done
    done
    for pid in "${pids[@]}"; do
        wait "$pid" || failed=1
    done
    if [ "$failed" = 1 ]; then
        echo "BUILD FAILED: a part names something no header it includes declares:"
        grep -h 'error' "$dir"/*.log | head -20
        exit 1
    fi
    echo "parts  : $(find "$dir" -name '*.part.cpp' | wc -l) checked on their own, release and debug"
}
check_parts

i686-w64-mingw32-g++ "${flags[@]}" -c -o "$build/out/lagbgone.o" src/lagbgone.cpp
cd "$build"   # the linker derives the DLL's load address from the output name as written, so it is always out/_lagbgone.dll
symbols=$(i686-w64-mingw32-nm out/lagbgone.o)
if grep -qE '(^| )U .*(atexit|__cxa_atexit)' <<< "$symbols"; then
    echo "BUILD FAILED: the engine registers something to run at process exit"; exit 1
fi
# an object at file level built by a constructor when the DLL loads: its order against the other parts' is not defined
sections=$(i686-w64-mingw32-objdump -h out/lagbgone.o)
if grep -qE ' \.ctors' <<< "$sections" || grep -q '_GLOBAL__sub_I' <<< "$symbols"; then
    echo "BUILD FAILED: something at file level is built by a constructor when the DLL loads"; exit 1
fi
i686-w64-mingw32-g++ "${flags[@]}" -shared -static -static-libgcc -static-libstdc++ \
    -Wl,--no-insert-timestamp -o out/_lagbgone.dll out/lagbgone.o "$LUA_IMPLIB"
exports=$(i686-w64-mingw32-objdump -p out/_lagbgone.dll)
grep -q 'luaopen__lagbgone' <<< "$exports" || { echo "BUILD FAILED: luaopen__lagbgone not exported"; exit 1; }
file -b out/_lagbgone.dll | grep -q 'PE32.*80386' || { echo "BUILD FAILED: not a PE32 i386 DLL"; exit 1; }
md5=$(md5sum out/_lagbgone.dll | cut -d' ' -f1)
echo "$kind $md5" > out/_lagbgone.built
echo "engine : $(pwd)/out/_lagbgone.dll  md5 $md5"
if [ "$kind" = release ]; then
    echo "Not installed: an add-on folder takes it as libs/_lagbgone.dll, beside lua/lagbgone.lua as lagbgone.lua."
else
    echo "The debug engine: its test commands also need lua/lagbgone_debug.lua in the add-on folder."
fi
