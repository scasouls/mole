#include "AssetGrid.h"
#include "core/AssetLibrary.h"
#include "core/ThumbnailCache.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

void AssetGrid::Init(ThumbnailCache& thumbCache)
{
    m_thumbCache = &thumbCache;
}

const std::set<size_t>& AssetGrid::Draw(const std::vector<AssetRecord>& assets)
{
    // ── Toolbar: [left: reserved] [center: zoom slider] [right: search] ──
    float availWidth = ImGui::GetContentRegionAvail().x;

    // Left placeholder (for future buttons).
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::SameLine();

    // Center: columns slider.
    constexpr int   kMinCols  = 1;
    constexpr int   kMaxCols  = 10;
    constexpr float kSliderW  = 160.0f;

    float centerOffX = (availWidth - kSliderW) * 0.5f;
    if (centerOffX > ImGui::GetCursorPosX())
    {
        ImGui::SetCursorPosX(centerOffX);
    }
    ImGui::SetNextItemWidth(kSliderW);
    ImGui::SliderInt("##Columns", &m_columns, kMinCols, kMaxCols, "%d cols");

    // Right: search bar.
    const float kSearchW = 200.0f;
    ImGui::SameLine(availWidth - kSearchW);
    ImGui::SetNextItemWidth(kSearchW);
    if (ImGui::InputTextWithHint("##Search", "Search...",m_searchBuf, sizeof(m_searchBuf)))
    {
        m_selected.clear();
        m_lastClicked = static_cast<size_t>(-1);
    }

    ImGui::Separator();

    // ── Filter by search text ──────────────────────────────────────────────
    std::vector<const AssetRecord*> filtered;
    if (m_searchBuf[0] != '\0')
    {
        for (auto& a : assets)
        {
            if (a.name.find(m_searchBuf) != std::string::npos)
            {
                filtered.push_back(&a);
            }
        }
    }
    else
    {
        for (auto& a : assets)
        {
            filtered.push_back(&a);
        }
    }

    // ── Grid layout ────────────────────────────────────────────────────────
    constexpr float kGridPadX    = 8.0f;   // left padding for the grid area
    constexpr float kCellPadding = 1.0f;
    constexpr float kTextHeight  = 40.0f;   // name + resolution

    float totalWidth = ImGui::GetContentRegionAvail().x;
    float childWidth = totalWidth - kGridPadX;  // scrollbar flush with right edge

    int   columns = std::clamp(m_columns, 1, 10);
    float thumbSize = (childWidth - (kGridPadX * 2 + kCellPadding * (columns -1))) / columns;  // content area
    if (thumbSize < 32.0f) thumbSize = 32.0f;

    float colWidth  = thumbSize;
    float rowHeight = thumbSize + kTextHeight;

    // Narrow scrollbar + left padding.
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(kCellPadding, kCellPadding));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kGridPadX);

    ImGui::BeginChild("##GridScroll", ImVec2(childWidth, 0),
                      ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize);

    if (ImGui::BeginTable("##AssetGrid", columns,
                          ImGuiTableFlags_SizingFixedFit |
                          ImGuiTableFlags_NoBordersInBody))
    {
        for (int c = 0; c < columns; ++c)
        {
            ImGui::TableSetupColumn(nullptr, 0, colWidth);
        }

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>((filtered.size() + columns - 1) / columns),
                      rowHeight);

        while (clipper.Step())
        {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                ImGui::TableNextRow();

                for (int col = 0; col < columns; ++col)
                {
                    int idx = row * columns + col;
                    if (idx >= static_cast<int>(filtered.size()))
                    {
                        break;
                    }

                    ImGui::TableNextColumn();

                    const auto& a         = *filtered[idx];
                    bool        isSelected = m_selected.count(static_cast<size_t>(idx)) > 0;

                    ImGui::PushID(idx);

                    // ── Thumbnail button (full cell, transparent) ─────────
                    ImVec4 transparent(0.0f, 0.0f, 0.0f, 0.0f);
                    ImGui::PushStyleColor(ImGuiCol_Button, transparent);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, transparent);
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, transparent);

                    if (ImGui::Button("##cell", ImVec2(thumbSize, thumbSize)))
                    {
                        HandleClick(idx, static_cast<int>(filtered.size()));
                    }

                    bool isHovered = ImGui::IsItemHovered();
                    bool isActive  = ImGui::IsItemActive();

                    ImGui::PopStyleColor(3);

                    // ── Draw border on hover / active / selected ──────────
                    ImVec2 btnMin = ImGui::GetItemRectMin();
                    ImVec2 btnMax = ImGui::GetItemRectMax();

                    if (isSelected || isHovered || isActive)
                    {
                        ImU32 borderColor = isSelected
                            ? IM_COL32(100, 160, 255, 255)   // blue
                            : IM_COL32(200, 200, 200, 200);  // light gray
                        ImGui::GetWindowDrawList()->AddRect(
                            btnMin, btnMax, borderColor, 0.0f, 0, 2.0f);
                    }

                    constexpr float kBorderPad = 4.0f;
                    float innerSize = thumbSize - kBorderPad * 2.0f;

                    float imgW = a.width  > 0 ? static_cast<float>(a.width)  : innerSize;
                    float imgH = a.height > 0 ? static_cast<float>(a.height) : innerSize;
                    float scale = std::min(innerSize / imgW, innerSize / imgH);
                    float dispW = imgW * scale;
                    float dispH = imgH * scale;
                    float offX  = kBorderPad + (innerSize - dispW) * 0.5f;
                    float offY  = kBorderPad + (innerSize - dispH) * 0.5f;

                    void* texID = m_thumbCache->GetThumbnail(a);
                    if (texID != nullptr)
                    {
                        ImGui::GetWindowDrawList()->AddImage(
                            texID,
                            ImVec2(btnMin.x + offX, btnMin.y + offY),
                            ImVec2(btnMin.x + offX + dispW,btnMin.y + offY + dispH)
                        );
                    }
                    else
                    {
                        // Draw format label centered in the cell.
                        char label[16];
                        std::snprintf(label, sizeof(label), "[%s]",a.format.c_str());
                        ImVec2 textSize = ImGui::CalcTextSize(label);
                        ImGui::GetWindowDrawList()->AddText(
                            ImVec2(btnMin.x + kBorderPad + (innerSize - textSize.x) * 0.5f,
                                   btnMin.y + kBorderPad + (innerSize - textSize.y) * 0.5f),
                            IM_COL32(180, 180, 180, 255),
                            label
                        );
                    }

                    // ── Name + resolution ─────────────────────────────────
                    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + thumbSize);
                    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(0.75f, 0.75f, 0.75f, 1.0f));

                    // Name (centered).
                    ImVec2 nameSize = ImGui::CalcTextSize(a.name.c_str(),nullptr, false, thumbSize);
                    float nameOffX = (thumbSize - nameSize.x) * 0.5f;
                    if (nameOffX > 0.0f)
                    {
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + nameOffX);
                    }
                    ImGui::TextWrapped("%s", a.name.c_str());

                    // Resolution (centered).
                    if (a.width > 0 && a.height > 0)
                    {
                        char res[32];
                        std::snprintf(res, sizeof(res), "%d x %d", a.width, a.height);
                        ImVec2 resSize = ImGui::CalcTextSize(res);
                        float resOffX = (thumbSize - resSize.x) * 0.5f;
                        if (resOffX > 0.0f)
                        {
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + resOffX);
                        }
                        ImGui::TextUnformatted(res);
                    }

                    ImGui::PopStyleColor();
                    ImGui::PopTextWrapPos();

                    ImGui::PopID();
                }
            }
        }

        ImGui::EndTable();
    }

    // Context menu inside the child window.
    if (ImGui::BeginPopupContextWindow("##GridContext",ImGuiPopupFlags_MouseButtonRight))
    {
        if (ImGui::MenuItem("Select All"))
        {
            for (size_t i = 0; i < filtered.size(); ++i)
            {
                m_selected.insert(i);
            }
        }

        if (ImGui::MenuItem("Clear Selection", nullptr, false, !m_selected.empty()))
        {
            m_selected.clear();
            m_lastClicked = static_cast<size_t>(-1);
        }

        ImGui::EndPopup();
    }

    ImGui::EndChild();   // ##GridScroll
    ImGui::PopStyleVar(2);  // CellPadding + ScrollbarSize

    return m_selected;
}

std::vector<int64_t> AssetGrid::GetSelectedIds(
    const std::vector<AssetRecord>& assets) const
{
    std::vector<int64_t> ids;
    for (size_t idx : m_selected)
    {
        if (idx < assets.size())
        {
            ids.push_back(assets[idx].id);
        }
    }

    return ids;
}

void AssetGrid::HandleClick(int idx, int total)
{
    bool ctrl  = ImGui::GetIO().KeyCtrl;
    bool shift = ImGui::GetIO().KeyShift;

    if (ctrl)
    {
        if (m_selected.count(static_cast<size_t>(idx)) > 0)
        {
            m_selected.erase(static_cast<size_t>(idx));
        }
        else
        {
            m_selected.insert(static_cast<size_t>(idx));
        }
    }
    else if (shift && m_lastClicked != static_cast<size_t>(-1))
    {
        size_t lo = std::min(m_lastClicked, static_cast<size_t>(idx));
        size_t hi = std::max(m_lastClicked, static_cast<size_t>(idx));
        for (size_t i = lo; i <= hi; ++i)
        {
            m_selected.insert(i);
        }
    }
    else
    {
        m_selected.clear();
        m_selected.insert(static_cast<size_t>(idx));
    }

    m_lastClicked = static_cast<size_t>(idx);
}