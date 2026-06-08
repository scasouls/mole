#include "SidebarPanel.h"
#include "core/AssetLibrary.h"
#include "utils/NativeDialog.h"
#include "imgui.h"

#include <cstdio>
#include <cstring>

void SidebarPanel::Draw(AssetLibrary& library)
{
    // ── Favorites ──────────────────────────────────────────────────────────
    if (ImGui::CollapsingHeader("Favorites", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Indent();

        bool isAll = (m_filter == SidebarFilter::All);
        if (ImGui::Selectable("All Assets", isAll))
        {
            m_filter = SidebarFilter::All;
        }

        bool isFav = (m_filter == SidebarFilter::Favorites);
        auto& favs = library.GetFavorites();
        char favLabel[64];
        std::snprintf(favLabel, sizeof(favLabel), "\xe2\x98\x85  Favorites (%zu)", favs.size());
        if (ImGui::Selectable(favLabel, isFav))
        {
            m_filter = SidebarFilter::Favorites;
        }

        ImGui::Unindent();
    }

    // ── Smart Folders ──────────────────────────────────────────────────────
    if (ImGui::CollapsingHeader("Smart Folders", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Indent();

        bool isModels = (m_filter == SidebarFilter::Models3D);
        if (ImGui::Selectable("3D Models", isModels))
        {
            m_filter = SidebarFilter::Models3D;
        }

        bool isImages = (m_filter == SidebarFilter::Images);
        if (ImGui::Selectable("Images", isImages))
        {
            m_filter = SidebarFilter::Images;
        }

        bool isVideos = (m_filter == SidebarFilter::Videos);
        if (ImGui::Selectable("Videos", isVideos))
        {
            m_filter = SidebarFilter::Videos;
        }

        ImGui::Unindent();
    }

    // ── Tags ───────────────────────────────────────────────────────────────
    if (ImGui::CollapsingHeader("Tags", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Indent();

        auto tags = library.GetAllTags();
        for (auto& tag : tags)
        {
            bool isActive = (m_filter == SidebarFilter::ByTag &&
                             m_filterTagId == tag.id);

            // Parse color.
            ImVec4 color(0.5f, 0.5f, 0.5f, 1.0f);
            if (tag.color.size() >= 7 && tag.color[0] == '#')
            {
                unsigned int r = 0, g = 0, b = 0;
                std::sscanf(tag.color.c_str(), "#%02x%02x%02x", &r, &g, &b);
                color = ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
            }

            ImGui::PushStyleColor(ImGuiCol_Text, color);

            char label[128];
            std::snprintf(label, sizeof(label), "#  %s", tag.name.c_str());

            if (ImGui::Selectable(label, isActive))
            {
                m_filter      = SidebarFilter::ByTag;
                m_filterTagId = tag.id;
            }

            // Right-click context menu for tag deletion.
            if (ImGui::BeginPopupContextItem())
            {
                if (ImGui::MenuItem("Delete Tag"))
                {
                    library.DeleteTag(tag.id);
                    if (m_filter == SidebarFilter::ByTag &&
                        m_filterTagId == tag.id)
                    {
                        m_filter = SidebarFilter::All;
                    }
                }
                ImGui::EndPopup();
            }

            ImGui::PopStyleColor();
        }

        // Add tag button.
        ImGui::Separator();
        if (ImGui::SmallButton("+ Add Tag"))
        {
            m_showNewTagDialog = true;
            m_newTagName[0]    = '\0';
            m_newTagColor[0]   = 0.533f;
            m_newTagColor[1]   = 0.533f;
            m_newTagColor[2]   = 0.533f;
        }

        ImGui::Unindent();
    }

    // ── Scan folder button ─────────────────────────────────────────────────
    ImGui::Separator();
    if (ImGui::Button("+ Scan Folder", ImVec2(-1, 0)))
    {
        m_showScanDialog = true;
    }

    // ── Scan dialog ────────────────────────────────────────────────────────
    if (m_showScanDialog)
    {
        ImGui::OpenPopup("Scan Folder");
        m_showScanDialog = false;
    }

    ImGui::SetNextWindowSize(ImVec2(480.0f, 340.0f), ImGuiCond_FirstUseEver);
    if (ImGui::BeginPopupModal("Scan Folder", nullptr,ImGuiWindowFlags_NoDocking))
    {
        // Show selected path or placeholder.
        ImGui::Text("Folder:");
        ImGui::SameLine();

        if (m_scanPath[0] != '\0')
        {
            ImGui::TextWrapped("%s", m_scanPath);
        }
        else
        {
            ImGui::TextDisabled("No folder selected");
        }

        // Browse button opens native folder picker.
        if (ImGui::Button("Browse...", ImVec2(-1, 0)))
        {
            auto path = BrowseForFolder("Select folder to scan");
            if (!path.empty())
            {
                std::snprintf(m_scanPath, sizeof(m_scanPath), "%s",
                              path.string().c_str());
            }
        }

        ImGui::Separator();
        ImGui::Text("Formats:");

        if (ImGui::BeginTable("##ExtTable", 3,
                              ImGuiTableFlags_SizingStretchProp))
        {
            for (size_t i = 0; i < m_scanExtensions.size(); ++i)
            {
                ImGui::TableNextColumn();

                bool b = m_extEnabled[i] != 0;
                if (ImGui::Checkbox(m_scanExtensions[i].c_str(), &b))
                {
                    m_extEnabled[i] = b ? 1 : 0;
                }
            }
            ImGui::EndTable();
        }

        ImGui::Separator();

        bool scanning = library.IsScanning();

        if (scanning)
        {
            ImGui::Text("Scanning... %d files found", library.GetScanProgress());

            if (ImGui::Button("Cancel"))
            {
                library.CancelScan();
            }
        }
        else
        {
            if (ImGui::Button("Scan"))
            {
                std::vector<std::string> selected;
                for (size_t i = 0; i < m_scanExtensions.size(); ++i)
                {
                    if (m_extEnabled[i])
                    {
                        selected.push_back(m_scanExtensions[i]);
                    }
                }

                if (!selected.empty() && m_scanPath[0] != '\0')
                {
                    library.StartScan(m_scanPath, selected);
                }
            }

            ImGui::SameLine();
            if (ImGui::Button("Close"))
            {
                ImGui::CloseCurrentPopup();
            }
        }

        ImGui::EndPopup();
    }

    // ── New tag dialog ─────────────────────────────────────────────────────
    if (m_showNewTagDialog)
    {
        ImGui::OpenPopup("New Tag");
        m_showNewTagDialog = false;
    }

    ImGui::SetNextWindowSize(ImVec2(300.0f, 0.0f), ImGuiCond_FirstUseEver);
    if (ImGui::BeginPopupModal("New Tag", nullptr,
                                ImGuiWindowFlags_NoDocking))
    {
        ImGui::Text("Name:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##TagName", m_newTagName, sizeof(m_newTagName));

        ImGui::Text("Color:");
        ImGui::SameLine();
        ImGui::ColorEdit3("##TagColor", m_newTagColor,
                          ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);

        ImGui::Separator();

        if (ImGui::Button("Create") && m_newTagName[0] != '\0')
        {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x",
                          static_cast<int>(m_newTagColor[0] * 255.0f),
                          static_cast<int>(m_newTagColor[1] * 255.0f),
                          static_cast<int>(m_newTagColor[2] * 255.0f));
            library.AddTag(m_newTagName, hex);
            ImGui::CloseCurrentPopup();
        }

        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}