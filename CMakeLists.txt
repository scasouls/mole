cmake_minimum_required(VERSION 3.21)
project(mole VERSION 0.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# vulkan.hpp: enable default-constructible vk::raii::Context via dynamic loader
add_compile_definitions(VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS)

# Suppress vulkan.hpp deprecation warnings on DebugUtilsMessengerCreateInfoEXT
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Wno-deprecated-declarations)
endif()

# ─── Dependencies ──────────────────────────────────────────────────────────────

find_package(SDL3 CONFIG REQUIRED)
find_package(Vulkan REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(assimp CONFIG REQUIRED)
find_package(FFMPEG REQUIRED)

# ─── Sources ───────────────────────────────────────────────────────────────────

set(SOURCES
    main.cpp
    src/app/Application.cpp
    src/app/Config.cpp
    src/core/Database.cpp
    src/core/Scanner.cpp
    src/core/AssetLibrary.cpp
    src/core/ThumbnailCache.cpp
    src/formats/ImageLoader.cpp
    src/formats/ModelLoader.cpp
    src/formats/VideoPlayer.cpp
    src/renderer/OffscreenRenderer.cpp
    src/renderer/ModelRenderer.cpp
    src/ui/MainLayout.cpp
    src/ui/SidebarPanel.cpp
    src/ui/AssetGrid.cpp
    src/ui/DetailPanel.cpp
    src/utils/NativeDialog.cpp
    external/imgui_impl_sdl3.cpp
    external/imgui_impl_vulkan.cpp
)

set(HEADERS
    src/app/Application.h
    src/app/Config.h
    src/core/Database.h
    src/core/Scanner.h
    src/core/AssetLibrary.h
    src/core/ThumbnailCache.h
    src/formats/ImageLoader.h
    src/formats/ModelLoader.h
    src/formats/VideoPlayer.h
    src/renderer/OffscreenRenderer.h
    src/renderer/ModelRenderer.h
    src/ui/MainLayout.h
    src/ui/SidebarPanel.h
    src/ui/AssetGrid.h
    src/ui/DetailPanel.h
    src/ui/PanelContext.h
    src/utils/NativeDialog.h
)

# ─── Slang shaders ─────────────────────────────────────────────────────────────

find_program(SLANGC slangc REQUIRED)

file(GLOB SLANG_SHADERS src/renderer/Shaders/*.slang)
foreach(SHADER ${SLANG_SHADERS})
    get_filename_component(FNAME ${SHADER} NAME_WE)
    add_custom_command(
        OUTPUT shaders/${FNAME}.vert.spv shaders/${FNAME}.frag.spv
        COMMAND ${SLANGC} ${SHADER}
            -target spirv -stage vertex -entry vertMain
            -o shaders/${FNAME}.vert.spv
        COMMAND ${SLANGC} ${SHADER}
            -target spirv -stage fragment -entry fragMain
            -o shaders/${FNAME}.frag.spv
        DEPENDS ${SHADER}
    )
    list(APPEND SPV_FILES shaders/${FNAME}.vert.spv shaders/${FNAME}.frag.spv)
endforeach()

if(SPV_FILES)
    add_custom_target(Shaders ALL DEPENDS ${SPV_FILES})
endif()

# ─── Executable ────────────────────────────────────────────────────────────────

add_executable(mole ${SOURCES} ${HEADERS})

if(TARGET Shaders)
    add_dependencies(mole Shaders)
endif()

target_include_directories(mole PRIVATE src external)
target_include_directories(mole PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(mole PRIVATE ${FFMPEG_LIBRARY_DIRS})

target_link_libraries(mole PRIVATE
    imgui::imgui
    SDL3::SDL3-shared
    Vulkan::Vulkan
    unofficial::sqlite3::sqlite3
    nlohmann_json::nlohmann_json
    assimp::assimp
    ${FFMPEG_LIBRARIES}
)

# ─── Install rules ────────────────────────────────────────────────────────────

install(TARGETS mole RUNTIME DESTINATION bin)

install(DIRECTORY shaders/ DESTINATION shaders
        FILES_MATCHING PATTERN "*.spv")

# Fonts — loaded via SDL_GetBasePath()/assets/fonts/ at runtime.
install(DIRECTORY assets/fonts/ DESTINATION bin/assets/fonts
        FILES_MATCHING PATTERN "*.ttf")

# Bundle all runtime DLLs (SDL3, Vulkan, assimp, etc.) next to the exe.
install(RUNTIME_DEPENDENCY_SET mole
    PRE_EXCLUDE_REGEXES  ".*system32/.*" ".*Windows[Kk]its/.*"
    POST_EXCLUDE_REGEXES ".*system32/.*" ".*Windows[Kk]its/.*"
    DIRECTORIES          $<TARGET_FILE_DIR:mole>
    DESTINATION          bin
)

# FFmpeg — found via pkg-config, not always an imported target.
if(DEFINED VCPKG_INSTALLED_DIR AND EXISTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    install(DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/"
            DESTINATION bin
            FILES_MATCHING
            PATTERN "avcodec-*.dll"
            PATTERN "avformat-*.dll"
            PATTERN "avutil-*.dll"
            PATTERN "swscale-*.dll"
            PATTERN "swresample-*.dll"
            PATTERN "avfilter-*.dll"
            PATTERN "avdevice-*.dll"
            PATTERN "postproc-*.dll"
    )
endif()

# ─── CPack ────────────────────────────────────────────────────────────────────

set(CPACK_PACKAGE_NAME "Mole")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Asset Manager")
set(CPACK_PACKAGE_VENDOR "Mole")
set(CPACK_PACKAGE_EXECUTABLES "mole" "Mole")
set(CPACK_CREATE_DESKTOP_LINKS "mole")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Mole")

# NSIS installer (Windows).
set(CPACK_GENERATOR "NSIS;ZIP")
set(CPACK_NSIS_DISPLAY_NAME "Mole")
set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\\\mole.exe")
set(CPACK_NSIS_MODIFY_PATH ON)
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)

# Restrict to English to avoid excessive MUI_LANGUAGE expansion.
set(CPACK_NSIS_LANGUAGE "1033")

# Install icon if present.
if(EXISTS "${CMAKE_SOURCE_DIR}/assets/icon.ico")
    set(CPACK_NSIS_MUI_ICON "${CMAKE_SOURCE_DIR}/assets/icon.ico")
    set(CPACK_NSIS_MUI_UNIICON "${CMAKE_SOURCE_DIR}/assets/icon.ico")
endif()

# License file — NSIS requires it; generate a placeholder if missing.
if(EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
else()
    set(_LICENSE_PLACEHOLDER "${CMAKE_BINARY_DIR}/_cpack_license.txt")
    file(WRITE "${_LICENSE_PLACEHOLDER}"
         "Mole Asset Manager\nVersion ${PROJECT_VERSION}\n")
    set(CPACK_RESOURCE_FILE_LICENSE "${_LICENSE_PLACEHOLDER}")
endif()

include(CPack)