# The macOS build (docs/MACOS.md), included by CMakeLists.txt on Apple systems instead of the Windows build that follows it there.
# Intel Macs only. Homebrew LLVM clang (not Apple clang), Homebrew Vulkan loader, MoltenVK and SDL3.
#   cmake -S . -B build/mac/rel -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=/usr/local/opt/llvm/bin/clang++
#   ninja -C build/mac/rel kz2
# The game code is linked into kz2 (kz_game_attach(nullptr)). The runtime is a library of its own, libkz_rt.a with libkz_gpu.a, so that
# the player's package (tools/macos/make_app.sh) carries it without any game code and links kz2 on the player's Mac.
# Without generated code only the runtime, ppurecomp and the tests are configured: enough for the package.
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  message(FATAL_ERROR "the macOS build is for Intel Macs (x86_64); this is ${CMAKE_SYSTEM_PROCESSOR}")
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.4) # os_sync_wait_on_address
enable_language(OBJCXX) # runtime/src/mac/*.mm
set(CMAKE_CXX_EXTENSIONS OFF)
set(KZ_MAC ${CMAKE_SOURCE_DIR}/runtime/src/mac)
find_program(GLSLC glslc REQUIRED)
find_package(Vulkan REQUIRED)
find_package(SDL3 REQUIRED CONFIG)
add_compile_options(-march=x86-64-v3 -ffp-contract=off -fno-strict-aliasing -ffile-prefix-map=${CMAKE_SOURCE_DIR}/=) # no checkout path in the libraries

# ---- game code: the flags of game_build.cpp (Release), in clang's spelling
set(KZ_PPU_DIR generated/ppu CACHE STRING "recompiled PPU code")
file(GLOB PPU_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/${KZ_PPU_DIR}/ppu_*.cpp)
if(NOT PPU_SRC)
  message(STATUS "generated/ppu is empty: kz2 is left out (run ppurecomp first: docs/MACOS.md, \"How to run\"); the runtime and the package can still be built")
endif()
set(KZ_GAME_OPTS -O2 -fno-exceptions -fno-rtti -fno-math-errno -Wno-unused-label -Wno-unused-variable -Wno-duplicate-decl-specifier)
if(PPU_SRC)
add_library(kz_ppu OBJECT ${PPU_SRC} runtime/game/game_module.cpp)
target_include_directories(kz_ppu PUBLIC runtime/include PRIVATE ${KZ_PPU_DIR})
target_compile_definitions(kz_ppu PRIVATE KZ_GAME_DLL)
target_compile_options(kz_ppu PRIVATE ${KZ_GAME_OPTS} -fno-slp-vectorize)
target_precompile_headers(kz_ppu PRIVATE ${CMAKE_SOURCE_DIR}/${KZ_PPU_DIR}/ppu_funcs.h) # 50,000 declarations, read once
set(KZ_SPU_DIR generated/spu CACHE STRING "recompiled SPU programs")
# (generated/spu/CMakeLists.txt is written for clang-cl's flags: its files are listed here instead)
file(GLOB SPU_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/${KZ_SPU_DIR}/*.cpp)
add_library(kz_spu OBJECT ${SPU_SRC})
target_include_directories(kz_spu PUBLIC ${CMAKE_SOURCE_DIR}/runtime/include)
target_compile_definitions(kz_spu PRIVATE KZ_GAME_DLL)
target_compile_options(kz_spu PRIVATE ${KZ_GAME_OPTS} -frounding-math -fdenormal-fp-math=preserve-sign)

endif()

# ---- runtime. Windows-only files are left out; runtime/src/mac has their macOS versions.
# (kbm, input and font stay: they register PS3 library functions and hold game hooks; their input and glyph sources have macOS branches)
set(KZ_WINDOWS_ONLY launcher dialogs updater sampler profile ds4 ps3pad display_sync game_build) # ps3pad: the PS3 controller's WinUSB driver (SDL reads it on macOS)
set(KZ_WINDOWS_ONLY_GPU) # counter, pause_screen and icons draw their text through runtime/src/mac/canvas on macOS
set(KZ_RT_OPTS -O2 -fexceptions -include ${KZ_MAC}/msvc.h -Wno-format -Wno-unused-result -Wno-deprecated-declarations -Wno-unknown-pragmas)
file(GLOB GPU_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/src/gpu/*.cpp)
foreach(f ${KZ_WINDOWS_ONLY_GPU})
  list(REMOVE_ITEM GPU_SRC ${CMAKE_SOURCE_DIR}/runtime/src/gpu/${f}.cpp)
endforeach()
file(GLOB GPU_GLSL CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/src/gpu/glsl/*)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/gpu/util_shaders.inc DEPENDS ${GPU_GLSL}
  COMMAND ${CMAKE_COMMAND} -DGLSLC=${GLSLC} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gpu/glsl -DOUT=${CMAKE_BINARY_DIR}/gpu/util_shaders.inc -P ${CMAKE_SOURCE_DIR}/runtime/src/gpu/glsl/make.cmake VERBATIM)
add_library(kz_gpu STATIC ${GPU_SRC} ${CMAKE_BINARY_DIR}/gpu/util_shaders.inc)
target_include_directories(kz_gpu PUBLIC runtime/include ${KZ_MAC}/include PRIVATE ${CMAKE_BINARY_DIR}/gpu)
target_link_libraries(kz_gpu PUBLIC Vulkan::Vulkan SDL3::SDL3)
target_compile_options(kz_gpu PRIVATE ${KZ_RT_OPTS})
target_compile_definitions(kz_gpu PUBLIC KZ_RUNTIME)

file(GLOB RUNTIME_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/src/*.cpp)
foreach(f ${KZ_WINDOWS_ONLY})
  list(REMOVE_ITEM RUNTIME_SRC ${CMAKE_SOURCE_DIR}/runtime/src/${f}.cpp)
endforeach()
file(GLOB MAC_SRC CONFIGURE_DEPENDS ${KZ_MAC}/*.cpp ${KZ_MAC}/*.mm)
# conditional rendering without the extension (runtime/src/mac/predicate.cpp): its compute shader, as SPIR-V words
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/gpu/mac_predicate.inc DEPENDS ${KZ_MAC}/predicate.comp
  COMMAND ${GLSLC} --target-env=vulkan1.1 -O -mfmt=c ${KZ_MAC}/predicate.comp -o ${CMAKE_BINARY_DIR}/gpu/mac_predicate.inc VERBATIM)
add_library(kz_rt STATIC ${RUNTIME_SRC} ${MAC_SRC} ${CMAKE_BINARY_DIR}/gpu/mac_predicate.inc)
target_include_directories(kz_rt PRIVATE ${CMAKE_BINARY_DIR}/gpu)
target_compile_options(kz_rt PRIVATE ${KZ_RT_OPTS})
target_link_libraries(kz_rt PUBLIC kz_gpu)
# What kz2 links besides its code, here and on the player's Mac (tools/macos/app/k2xpc_mac.py has the same list)
set(KZ_FRAMEWORKS CoreFoundation CoreText CoreGraphics VideoToolbox CoreMedia CoreVideo AudioToolbox CoreAudio AppKit QuartzCore Metal ImageIO)
list(TRANSFORM KZ_FRAMEWORKS PREPEND "-framework " OUTPUT_VARIABLE KZ_FRAMEWORK_FLAGS)
if(PPU_SRC)
  # the whole runtime (force-loaded: its PS3 library functions register themselves), then the game code
  add_executable(kz2 ${KZ_MAC}/exe/kz2.cpp)
  target_link_libraries(kz2 PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,kz_rt>" kz_gpu kz_ppu kz_spu ${KZ_FRAMEWORK_FLAGS})
  target_link_options(kz2 PRIVATE -Wl,-stack_size,0x1000000) # 16 MiB for the main thread, as -STACK on Windows
endif()

# ppurecomp, for the package (and for converting the game code by hand)
add_executable(ppurecomp EXCLUDE_FROM_ALL tools/ppurecomp/main.cpp tools/ppurecomp/emit.cpp tools/ppurecomp/regs.cpp)
target_compile_options(ppurecomp PRIVATE -O2)

# ---- tests that need no game: tests/macos/run.sh builds them on its own as well
add_executable(test_win32 EXCLUDE_FROM_ALL tests/macos/test_win32.cpp ${KZ_MAC}/win32.cpp)
target_include_directories(test_win32 PRIVATE runtime/include ${KZ_MAC}/include)
target_link_libraries(test_win32 PRIVATE "-framework CoreFoundation")
