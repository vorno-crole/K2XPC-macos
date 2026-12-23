// kz2's own source file on macOS, which CMake needs to make an executable: everything else is linked in, the runtime from libkz_rt.a
// (force-loaded) and libkz_gpu.a, and the game code (cmake/macos.cmake). The player's package links kz2 the same way, without this file.
