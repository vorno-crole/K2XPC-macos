#!/bin/bash
# Makes K2XPC.app for Intel Macs, as a player downloads it (docs/MACOS.md, "The app"). usage: tools/macos/make_app.sh [OUT]   (default build/mac/app)
# No game data and no generated code goes in: the app builds the game from the player's own copy on first use (tools/macos/app/k2xpc_mac.py),
# with Apple's Command Line Tools, and links kz2 against the runtime it carries here. Needs what the development build needs (docs/MACOS.md,
# "Toolchain") and MoltenVK built by tools/macos/build_moltenvk.sh; builds the runtime in build/mac/pkg, without any game code.
set -e; cd "$(dirname "$0")/../.."; ROOT=$PWD; OUT="${1:-build/mac/app}"; B=build/mac/pkg
VERSION=$(sed -n 's/.*"ProductVersion", "\(.*\)".*/\1/p' runtime/res/k2xpc.rc)
MVK=build/mac/moltenvk-pkg
[ -f $MVK/libMoltenVK.dylib ] || tools/macos/build_moltenvk.sh $MVK
# the runtime alone: an empty folder of generated code keeps the game out of this build whatever the checkout holds
mkdir -p $B/no-game
cmake -S . -B $B -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=/usr/local/opt/llvm/bin/clang++ -DKZ_PPU_DIR=build/mac/pkg/no-game > /dev/null
ninja -C $B kz_rt kz_gpu ppurecomp | grep -E "error|FAILED" && exit 1

APP="$OUT/K2XPC.app"; C="$APP/Contents"; RES="$C/Resources"; rm -rf "$APP"
mkdir -p "$C/MacOS" "$RES/sdk/lib" "$RES/sdk/include" "$RES/sdk/game" "$RES/sdk/shaders" "$RES/tools/spurecomp" "$RES/tools/shaders" "$RES/tools/psarc" "$RES/tools/versions" "$RES/game/Contents/Resources"

# the window the player sees (Apple's clang, as on the player's Mac)
xcrun clang -O2 -fobjc-arc -mmacosx-version-min=14.4 -arch x86_64 -framework Cocoa tools/macos/app/launcher.m -o "$C/MacOS/K2XPC"

# the icon, from the Windows one's 1024-pixel picture
ICON=$B/K2XPC.iconset; rm -rf $ICON; mkdir -p $ICON
for s in 16 32 128 256 512; do
  sips -z $s $s runtime/res/k2xpc_1024.png --out $ICON/icon_${s}x${s}.png > /dev/null
  sips -z $((s * 2)) $((s * 2)) runtime/res/k2xpc_1024.png --out $ICON/icon_${s}x${s}@2x.png > /dev/null
done
iconutil -c icns $ICON -o "$RES/K2XPC.icns"; cp "$RES/K2XPC.icns" "$RES/game/Contents/Resources/"

plist() { # plist FILE NAME EXECUTABLE ID
cat > "$1" <<EOT
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>$2</string>
  <key>CFBundleDisplayName</key><string>$2</string>
  <key>CFBundleExecutable</key><string>$3</string>
  <key>CFBundleIdentifier</key><string>$4</string>
  <key>CFBundleIconFile</key><string>K2XPC</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>LSMinimumSystemVersion</key><string>14.4</string>
  <key>LSArchitecturePriority</key><array><string>x86_64</string></array>
  <key>LSApplicationCategoryType</key><string>public.app-category.action-games</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSSupportsAutomaticGraphicsSwitching</key><false/>
</dict></plist>
EOT
}
plist "$C/Info.plist" K2XPC K2XPC org.k2xpc.mac
plist "$RES/game/Contents/Info.plist" K2XPC kz2 org.k2xpc.mac.game

# what the build on the player's Mac uses
cp $B/libkz_rt.a $B/libkz_gpu.a "$RES/sdk/lib/"
for d in /usr/local/opt/sdl3/lib/libSDL3.0.dylib /usr/local/opt/vulkan-loader/lib/libvulkan.1.dylib $MVK/libMoltenVK.dylib; do
  n=$(basename $d); cp -L $d "$RES/sdk/lib/$n"; chmod u+w "$RES/sdk/lib/$n"; install_name_tool -id @rpath/$n "$RES/sdk/lib/$n" 2> /dev/null; codesign --force -s - "$RES/sdk/lib/$n" 2> /dev/null
done
cp $MVK/MoltenVK_icd.json "$RES/sdk/lib/"
cp -R runtime/include/kz "$RES/sdk/include/"
cp runtime/game/game_module.cpp "$RES/sdk/game/"
cp runtime/game/shaders/pipelines.k2x "$RES/sdk/shaders/"
{ echo "segments_sha256=$(sed -n 's/.*kGameRequired{[^}]*"\([0-9a-f]\{64\}\)".*/\1/p' runtime/src/game_build.h)"
  echo "shader_translator=$(sed -n 's/.*kShaderTranslator = \([0-9]*\);.*/\1/p' runtime/src/game_build.h)"; } > "$RES/sdk/required.txt"
grep -q "segments_sha256=[0-9a-f]\{64\}$" "$RES/sdk/required.txt" && grep -q "shader_translator=[0-9]" "$RES/sdk/required.txt" || { echo "game_build.h: kGameRequired or kShaderTranslator not found"; exit 1; }
cp $B/ppurecomp tools/ppurecomp/hooks.txt tools/macos/app/k2xpc_mac.py "$RES/tools/"
cp tools/spurecomp/spurecomp.py tools/spurecomp/regflow.py tools/spurecomp/floatrun.py tools/spurecomp/spu_isa.py tools/spurecomp/programs.py tools/spurecomp/analyze.py "$RES/tools/spurecomp/"
cp tools/shaders/prepare.py tools/shaders/extract.py tools/shaders/sho.py "$RES/tools/shaders/"; cp tools/psarc/psarc.py "$RES/tools/psarc/"; cp tools/versions/pspatch.py "$RES/tools/versions/"

# the licences of what is included
mkdir -p "$RES/licenses"
cp build/mac/moltenvk/LICENSE "$RES/licenses/MoltenVK-LICENSE.txt"
cp /usr/local/opt/sdl3/LICENSE.txt "$RES/licenses/SDL3-LICENSE.txt" 2> /dev/null || cp "$(brew --prefix sdl3)"/share/doc/*/LICENSE.txt "$RES/licenses/SDL3-LICENSE.txt"
cp /usr/local/opt/vulkan-loader/LICENSE.txt "$RES/licenses/Vulkan-Loader-LICENSE.txt"
cat > "$RES/THIRD_PARTY.txt" <<EOT
K2XPC for Mac includes these programs of others, to run the game it builds on this Mac from your own copy:

SDL 3 ($(basename "$(readlink -f /usr/local/opt/sdl3)")): windows, input, controllers. zlib licence: licenses/SDL3-LICENSE.txt
Vulkan Loader ($(basename "$(readlink -f /usr/local/opt/vulkan-loader)")): Apache License 2.0: licenses/Vulkan-Loader-LICENSE.txt
MoltenVK 1.4.2, with K2XPC's patch (tools/macos/moltenvk in the source): Vulkan on Metal. Apache License 2.0: licenses/MoltenVK-LICENSE.txt

K2XPC contains nothing of the game: no data, no code. You need your own copy.
EOT
find "$APP" -name .DS_Store -delete
codesign --force --deep -s - "$APP"
ZIP="$OUT/K2XPC-$VERSION-mac-intel.zip"; rm -f "$ZIP"; ditto -c -k --keepParent "$APP" "$ZIP"
echo "$APP"; echo "$ZIP ($(du -h "$ZIP" | cut -f1))"
