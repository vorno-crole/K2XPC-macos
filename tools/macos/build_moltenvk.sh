#!/bin/bash
# Builds MoltenVK 1.4.2 with K2XPC's patches and puts it beside kz2 (docs/MACOS.md, "MoltenVK"). usage: tools/macos/build_moltenvk.sh [build folder of kz2]
# Patches (tools/macos/moltenvk/*.patch):
#   occlusion-accumulate.patch  occlusion query results are summed once per command buffer, not after every render pass
# kz2 points the Vulkan loader at build/mac/rel/MoltenVK_icd.json by itself (runtime/src/mac/app.cpp); VK_DRIVER_FILES set by hand wins.
# MoltenVK is Apache-2.0: its LICENSE goes beside the library.
set -e; cd "$(dirname "$0")/../.."; ROOT=$PWD; OUT="${1:-build/mac/rel}"; SRC=build/mac/moltenvk
[ -d $SRC ] || git clone -q --depth 1 --branch v1.4.2 https://github.com/KhronosGroup/MoltenVK.git $SRC
cd $SRC
git checkout -q -- . && for p in "$ROOT"/tools/macos/moltenvk/*.patch; do git apply "$p"; echo "applied $(basename "$p")"; done
[ -d External/build ] || ./fetchDependencies --macos
make macos
LIB=Package/Release/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib
[ -f $LIB ] || { echo "no $LIB: the build failed"; exit 1; }
cd "$ROOT"; mkdir -p "$OUT"; cp $SRC/$LIB "$OUT/libMoltenVK.dylib"; cp $SRC/LICENSE "$OUT/MoltenVK-LICENSE.txt"
printf '{"file_format_version":"1.0.0","ICD":{"library_path":"./libMoltenVK.dylib","api_version":"1.4.0","is_portability_driver":true}}\n' > "$OUT/MoltenVK_icd.json"
echo "MoltenVK with K2XPC's patches: $OUT/libMoltenVK.dylib"
