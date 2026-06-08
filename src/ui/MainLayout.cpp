#include "MainLayout.h"
#include "core/AssetLibrary.h"
#include "imgui.h"
#include "imgui_internal.h"

static constexpr float kStatusBarHeight = 24.0f;

MainLayout::MainLayout() = default;

static std::vector<AssetRecord> GetFilteredAssets(
    AssetLibrary& library, const SidebarPanel& sidebar)
{
    switch (sidebar.GetFilter())
    {
    case SidebarFilter::Favorites:
        return library.GetFavorites();
    case SidebarFilter::Models3D:
        return library.Get3DModels();
    case SidebarFilter::Images:
        return library.GetImages();
    case SidebarFilter::Videos:
        return library.GetVideos();
    case SidebarFilter::ByTag:
        return library.GetAssetsByTag(sidebar.GetFilterTagId());
    case SidebarFilter::All:
    default:
    {
        auto& all = library.GetAllAssets();
        return std::vector<AssetRecord>(all.begin(), all.end());
    }
    }
}

void MainLayout::Init(const PanelContext& ctx)
{
    m_thumbCache.Init(*ctx.device, *ctx.physicalDevice,
                      *ctx.commandPool, *ctx.graphicsQueue);
    m_assetGrid.Init(m_thumbCache);
    m_detail.Init(ctx);
}

void MainLayout::Draw(AssetLibrary& library)
{
    ImGuiViewport* viewport = ImGui::GetMainViewport();

    // ── Status bar ─────────────────────────────────────────────────────────
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x,
                                   viewport->Pos.y + viewport->Size.y - kStatusBarHeight));
    ImGui::SetNextWindowSize(ImVec2(viewport->Size.x, kStatusBarHeight));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);

    ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoDecoration
                              | ImGuiWindowFlags_NoDocking
                              | ImGuiWindowFlags_NoMove
                              | ImGuiWindowFlags_NoNav
                              | ImGuiWindowFlags_NoBringToFrontOnFocus;

    if (ImGui::Begin("##StatusBar", nullptr, barFlags))
    {
        int64_t count = library.GetAssetCount();
        ImGui::Text("Total: %lld", static_cast<long long>(count));

        if (library.IsScanning())
        {
            ImGui::SameLine();
            ImGui::Text(" | Scanning... %d files found", library.GetScanProgress());
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    // ── DockSpace host ─────────────────────────────────────────────────────
    ImVec2 dockPos  = viewport->Pos;
    ImVec2 dockSize = ImVec2(viewport->Size.x,
                             viewport->Size.y - kStatusBarHeight);

    ImGui::SetNextWindowPos(dockPos);
    ImGui::SetNextWindowSize(dockSize);

    ImGuiWindowFlags hostFlags = ImGuiWindowFlags_NoDecoration
                               | ImGuiWindowFlags_NoMove
                               | ImGuiWindowFlags_NoBringToFrontOnFocus
                               | ImGuiWindowFlags_NoNavFocus
                               | ImGuiWindowFlags_NoDocking
                               | ImGuiWindowFlags_NoScrollbar
                               | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

    ImGui::Begin("##DockSpaceHost", nullptr, hostFlags);

    ImGuiID dockspaceID = ImGui::GetID("MainDockSpace");

    if (!m_initialized)
    {
        m_initialized = true;

        ImGui::DockBuilderRemoveNode(dockspaceID);
        ImGui::DockBuilderAddNode(dockspaceID, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspaceID, dockSize);

        ImGui::DockBuilderSplitNode(dockspaceID, ImGuiDir_Left, 0.20f, &m_dockLeft, &m_dockCenter);
        ImGui::DockBuilderSplitNode(m_dockCenter, ImGuiDir_Right, 0.20f, &m_dockRight, &m_dockCenter);

        ImGui::DockBuilderDockWindow("##Sidebar",   m_dockLeft);
        ImGui::DockBuilderDockWindow("##AssetGrid", m_dockCenter);
        ImGui::DockBuilderDockWindow("##Detail",    m_dockRight);
        ImGui::DockBuilderFinish(dockspaceID);
    }

    ImGui::DockSpace(dockspaceID, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);

    ImGuiWindowFlags panelFlags = ImGuiWindowFlags_NoCollapse;

    // ── Left: Sidebar ──────────────────────────────────────────────────────
    ImGui::Begin("##Sidebar", nullptr, panelFlags);
    m_sidebar.Draw(library);
    ImGui::End();

    // ── Center: Asset grid ─────────────────────────────────────────────────
    auto filteredAssets = GetFilteredAssets(library, m_sidebar);

    ImGui::Begin("##AssetGrid", nullptr, panelFlags);
    m_thumbCache.ProcessUploads();
    m_assetGrid.Draw(filteredAssets);
    ImGui::End();

    // ── Right: Detail panel ────────────────────────────────────────────────
    ImGui::Begin("##Detail", nullptr, panelFlags);
    {
        const auto& selected = m_assetGrid.GetSelectedIndices();

        const AssetRecord* sel = nullptr;
        if (!selected.empty())
        {
            size_t idx = *selected.begin();
            if (idx < filteredAssets.size())
            {
                sel = &filteredAssets[idx];
            }
        }

        auto selectedIds = m_assetGrid.GetSelectedIds(filteredAssets);
        if (m_detail.Draw(sel, library, m_thumbCache, selectedIds))
        {
            m_assetGrid.ClearSelection();
        }
    }
    ImGui::End();

    ImGui::End(); // ##DockSpaceHost
    ImGui::PopStyleVar(3);
}
