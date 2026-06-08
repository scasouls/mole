#pragma once

#include "core/Database.h"

#include <cstdint>
#include <string>
#include <vector>

class AssetLibrary;

// Current filter mode in the sidebar.
enum class SidebarFilter
{
    All,
    Favorites,
    Recent,
    Models3D,
    Images,
    Videos,
    ByTag,
    None
};

class SidebarPanel
{
public:
    void Draw(AssetLibrary& library);

    // Current active filter (read by MainLayout to filter the grid).
    SidebarFilter GetFilter() const { return m_filter; }
    int64_t       GetFilterTagId() const { return m_filterTagId; }

private:
    // Scan dialog state.
    bool                     m_showScanDialog = false;
    char                     m_scanPath[512]  = {};
    std::vector<std::string> m_scanExtensions = {
        "fbx", "obj", "gltf", "glb",
        "png", "jpg", "jpeg", "bmp", "tga", "webp",
        "mp4", "avi", "mov"
    };
    std::vector<uint8_t>     m_extEnabled = {
        0, 0, 0, 0,
        0, 0, 0, 0, 0, 0,
        0, 0, 0
    };

    // New tag dialog state.
    bool  m_showNewTagDialog = false;
    char  m_newTagName[128]  = {};
    float m_newTagColor[3]   = { 0.533f, 0.533f, 0.533f };  // #888888

    // Current filter.
    SidebarFilter m_filter      = SidebarFilter::All;
    int64_t       m_filterTagId = 0;
};