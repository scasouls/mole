# Mole Asset Manager

A lightweight asset manager built with C++20, Vulkan, and ImGui.

## Features

- Asset browsing and management
- Thumbnail generation
- Support for images, models, and videos
- SQLite database for asset metadata
- Modern ImGui-based UI

## Dependencies

- C++20 compiler
- CMake 3.21+
- SDL3
- Vulkan
- ImGui
- SQLite3
- nlohmann_json
- Assimp
- FFmpeg

## Building

```bash
# Install dependencies via vcpkg
vcpkg install sdl3 vulkan imgui sqlite3 nlohmann-json assimp ffmpeg

# Configure and build
cmake -B build -DCMAKE_TOOLCHAIN_FILE=[vcpkg root]/scripts/buildsystems/vcpkg.cmake
cmake --build build
```

## License

See [LICENSE](LICENSE) for details.