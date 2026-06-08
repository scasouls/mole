#pragma once

#include "ui/PanelContext.h"
#include "ui/SidebarPanel.h"
#include "ui/AssetGrid.h"
#include "ui/DetailPanel.h"
#include "core/ThumbnailCache.h"

class AssetLibrary;

class MainLayout
{
public:
    MainLayout();
    ~MainLayout() = default;

    void Init(const PanelContext& ctx);
    void Draw(AssetLibrary& library);

private:
    bool           m_initialized = false;
    SidebarPanel   m_sidebar;
    AssetGrid      m_assetGrid;
    DetailPanel    m_detail;
    ThumbnailCache m_thumbCache;

    unsigned int   m_dockLeft   = 0;
    unsigned int   m_dockCenter = 0;
    unsigned int   m_dockRight  = 0;
};
