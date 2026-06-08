#include "DetailPanel.h"
#include "ui/Icons.h"
#include "core/AssetLibrary.h"
#include "core/Database.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

static constexpr float kPreviewAreaHeight = 400.0f;

static const char* FormatTimestamp(int64_t ts)
{
    static char buf[64];
    if (ts <= 0)
    {
        std::snprintf(buf, sizeof(buf), "-");
        return buf;
    }
    std::time_t t = static_cast<std::time_t>(ts);
    std::tm*    tm = std::localtime(&t);
    if (tm == nullptr)
    {
        std::snprintf(buf, sizeof(buf), "-");
        return buf;
    }
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", tm);
    return buf;
}

// ─── Init ────────────────────────────────────────────────────────────────────

void DetailPanel::Init(const PanelContext& ctx)
{
    m_offscreenRenderer.Init(*ctx.device, *ctx.physicalDevice,
                             *ctx.commandPool, *ctx.graphicsQueue);
    m_modelRenderer.Init(*ctx.device, *ctx.physicalDevice,
                         *ctx.commandPool, *ctx.graphicsQueue);
    m_videoPlayer.Init(*ctx.device, *ctx.physicalDevice,
                       *ctx.commandPool, *ctx.graphicsQueue);
    m_previewLoader.Init(*ctx.device, *ctx.physicalDevice,
                         *ctx.commandPool, *ctx.graphicsQueue);
}

// ─── Static helpers ──────────────────────────────────────────────────────────

bool DetailPanel::Is3DModel(const std::string& format)
{
    return format == "fbx" || format == "obj" ||
           format == "gltf" || format == "glb" ||
           format == "stl" || format == "3ds";
}

bool DetailPanel::IsVideo(const std::string& format)
{
    return format == "mp4" || format == "avi" || format == "mov" ||
           format == "mkv" || format == "wmv" || format == "flv";
}

ImVec2 DetailPanel::CenterPreview(float contentW, float contentH)
{
    float availW = ImGui::GetContentRegionAvail().x;
    float areaH  = (std::min)(
        kPreviewAreaHeight,
        ImGui::GetContentRegionAvail().y);

    float scale    = areaH / contentH;
    float displayW = contentW * scale;
    float displayH = areaH;

    if (displayW > availW)
    {
        scale    = availW / contentW;
        displayW = availW;
        displayH = contentH * scale;
    }

    float offsetX = (availW - displayW) * 0.5f;
    if (offsetX > 0.0f)
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offsetX);
    }

    float offsetY = (areaH - displayH) * 0.5f;
    if (offsetY > 0.0f)
    {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offsetY);
    }

    return ImVec2(displayW, displayH);
}

// ─── Draw ────────────────────────────────────────────────────────────────────

bool DetailPanel::Draw(const AssetRecord*         selectedAsset,
                       AssetLibrary&              library,
                       ThumbnailCache&            thumbCache,
                       const std::vector<int64_t>& selectedIds)
{
    bool shouldClearSelection = false;

    if (selectedAsset == nullptr)
    {
        ImGui::TextWrapped("Select an asset to view details.");
        return false;
    }

    const auto& a = *selectedAsset;

    // ── Section 1: Preview + Editable Name ───────────────────────────────
    if (IsVideo(a.format))
    {
        DrawVideoPreview(a, thumbCache);
    }
    else if (Is3DModel(a.format))
    {
        Draw3DPreview(a);
    }
    else
    {
        DrawImagePreview(a);
    }

    // Favorite button + editable name (centered).
    if (m_editingName && m_nameEditAssetId == a.id)
    {
        float editW = ImGui::CalcTextSize(m_nameEditBuf).x + ImGui::GetStyle().FramePadding.x * 2.0f + 20.0f;
        float editX = (ImGui::GetContentRegionAvail().x - editW) * 0.5f;
        if (editX > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + editX);
        ImGui::SetNextItemWidth(editW);
        if (ImGui::InputText("##EditName", m_nameEditBuf, sizeof(m_nameEditBuf),
                             ImGuiInputTextFlags_EnterReturnsTrue))
        {
            if (m_nameEditBuf[0] != '\0')
            {
                library.RenameAsset(a.id, m_nameEditBuf);
            }
            m_editingName = false;
        }
        if (ImGui::IsItemDeactivated())
        {
            m_editingName = false;
        }
    }
    else
    {
        float panelW  = ImGui::GetContentRegionAvail().x;
        float nameW   = ImGui::CalcTextSize(a.name.c_str()).x;
        float iconW   = ImGui::CalcTextSize(ICON_PENCIL).x + ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f;
        float totalW  = nameW + iconW;
        float startX  = (panelW - totalW) * 0.5f;
        if (startX > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + startX);

        if (ImGui::SmallButton(ICON_PENCIL "##rename"))
        {
            m_editingName = true;
            m_nameEditAssetId = a.id;
            std::strncpy(m_nameEditBuf, a.name.c_str(), sizeof(m_nameEditBuf) - 1);
            m_nameEditBuf[sizeof(m_nameEditBuf) - 1] = '\0';
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(a.name.c_str());
    }

    const char* favIcon = a.favorite ? ICON_STAR : ICON_STAR_O;
    float favX = (ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(favIcon).x) * 0.5f;
    if (favX > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + favX);
    if (ImGui::Button(favIcon))
    {
        library.ToggleFavorite(a.id);
    }

    ImGui::Separator();

    // ── Section 2: Tags ──────────────────────────────────────────────────
    ImGui::Text(ICON_TAGS " Tags");
    ImGui::Spacing();

    auto assetTags = library.GetAssetTags(a.id);
    float availW = ImGui::GetContentRegionAvail().x;
    float cursorX = 0.0f;

    for (size_t ti = 0; ti < assetTags.size(); ++ti)
    {
        ImVec4 tagColor(0.5f, 0.5f, 0.5f, 1.0f);
        if (assetTags[ti].color.size() >= 7 && assetTags[ti].color[0] == '#')
        {
            unsigned int r = 0, g = 0, b = 0;
            std::sscanf(assetTags[ti].color.c_str(),
                        "#%02x%02x%02x", &r, &g, &b);
            tagColor = ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
        }

        ImGui::PushStyleColor(ImGuiCol_Button, tagColor);
        ImGui::PushID(static_cast<int>(ti));

        char tagBtn[128];
        std::snprintf(tagBtn, sizeof(tagBtn), "%s x",
                      assetTags[ti].name.c_str());

        float btnW = ImGui::CalcTextSize(tagBtn).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ti > 0 && cursorX + btnW < availW)
        {
            ImGui::SameLine();
        }
        cursorX += btnW + ImGui::GetStyle().ItemSpacing.x;

        if (ImGui::SmallButton(tagBtn))
        {
            library.RemoveTagFromAsset(a.id, assetTags[ti].id);
        }

        ImGui::PopID();
        ImGui::PopStyleColor();
    }

    // Add tag button — shows popup with existing tags list.
    auto allTags = library.GetAllTags();
    if (!allTags.empty())
    {
        if (!assetTags.empty())
        {
            ImGui::SameLine();
        }
        if (ImGui::Button(ICON_PLUS " Add Tag"))
        {
            m_showAddTagPopup = true;
            m_addTagAssetId   = a.id;
        }

        if (m_showAddTagPopup)
        {
            ImGui::OpenPopup("Select Tag");
            m_showAddTagPopup = false;
        }

        ImGui::SetNextWindowSize(ImVec2(200.0f, 250.0f), ImGuiCond_FirstUseEver);
        if (ImGui::BeginPopup("Select Tag",
                              ImGuiWindowFlags_NoDocking |
                              ImGuiWindowFlags_AlwaysAutoResize))
        {
            for (auto& tag : allTags)
            {
                bool alreadyHas = false;
                for (auto& at : assetTags)
                {
                    if (at.id == tag.id)
                    {
                        alreadyHas = true;
                        break;
                    }
                }

                if (!alreadyHas)
                {
                    if (ImGui::Selectable(tag.name.c_str()))
                    {
                        library.AddTagToAsset(m_addTagAssetId, tag.id);
                    }
                }
            }
            ImGui::EndPopup();
        }
    }

    ImGui::Separator();

    // ── Section 3: Basic Info ────────────────────────────────────────────
    ImGui::Text(ICON_COG " Info");
    ImGui::Spacing();

    constexpr float kLabelW = 80.0f;

    // Rating (clickable stars).
    ImGui::Text("Rating:");
    ImGui::SameLine(kLabelW);
    for (int s = 1; s <= 5; ++s)
    {
        ImGui::SameLine();
        ImGui::PushID(100 + s);
        const char* icon = (s <= a.rating) ? ICON_STAR : ICON_STAR_O;
        if (ImGui::SmallButton(icon))
        {
            library.SetAssetRating(a.id, (s == a.rating) ? 0 : s);
        }
        ImGui::PopID();
    }

    // Dimensions.
    if (a.width > 0 && a.height > 0)
    {
        ImGui::Text("Size:");
        ImGui::SameLine(kLabelW);
        ImGui::Text("%d x %d", a.width, a.height);
    }

    // File size.
    const char* units[] = { "B", "KB", "MB", "GB", "TB" };
    double size = static_cast<double>(a.sizeBytes);
    int unitIdx = 0;
    while (size >= 1024.0 && unitIdx < 4)
    {
        size /= 1024.0;
        ++unitIdx;
    }
    ImGui::Text("File:");
    ImGui::SameLine(kLabelW);
    if (unitIdx == 0)
    {
        ImGui::Text("%lld B", static_cast<long long>(a.sizeBytes));
    }
    else
    {
        ImGui::Text("%.2f %s", size, units[unitIdx]);
    }

    // Format.
    ImGui::Text("Format:");
    ImGui::SameLine(kLabelW);
    ImGui::TextUnformatted(a.format.c_str());

    // Date.
    ImGui::Text("Created:");
    ImGui::SameLine(kLabelW);
    ImGui::TextUnformatted(FormatTimestamp(a.createdAt));

    ImGui::Text("Imported:");
    ImGui::SameLine(kLabelW);
    ImGui::TextUnformatted(FormatTimestamp(a.importedAt));

    // ── Delete button ────────────────────────────────────────────────────
    if (!selectedIds.empty())
    {
        ImGui::Separator();
        char btnLabel[64];
        std::snprintf(btnLabel, sizeof(btnLabel),
                      "Delete %zu selected", selectedIds.size());

        if (ImGui::Button(btnLabel, ImVec2(-1, 0)))
        {
            library.DeleteAssets(selectedIds);
            m_loadedModelPath.clear();
            m_loadedVideoPath.clear();
            m_videoPlayer.Close();
            shouldClearSelection = true;
        }
    }

    return shouldClearSelection;
}

// ─── DrawVideoPreview ────────────────────────────────────────────────────────

void DetailPanel::DrawVideoPreview(const AssetRecord& a,
                                   ThumbnailCache&    thumbCache)
{
    // Close video if switching to a different asset.
    if (m_loadedVideoPath != a.path.string() && m_videoPlayer.IsOpen())
    {
        m_videoPlayer.Close();
        m_loadedVideoPath.clear();
    }

    // Show video player if loaded.
    if (m_videoPlayer.IsOpen())
    {
        void* texID = m_videoPlayer.Update();

        if (texID != nullptr)
        {
            float vidW = static_cast<float>(m_videoPlayer.GetWidth());
            float vidH = static_cast<float>(m_videoPlayer.GetHeight());
            if (vidW > 0 && vidH > 0)
            {
                float startY = ImGui::GetCursorScreenPos().y;
                ImVec2 sz    = CenterPreview(vidW, vidH);
                ImGui::Image(texID, sz);
                ImGui::SetCursorScreenPos(
                    ImVec2(ImGui::GetCursorScreenPos().x,
                           startY + kPreviewAreaHeight));
            }
        }

        // Playback controls.
        ImGui::Separator();

        const char* btnLabel = m_videoPlayer.IsPlaying() ? "Pause" : "Play";
        if (ImGui::Button(btnLabel))
        {
            m_videoPlayer.TogglePlayPause();
        }

        ImGui::SameLine();

        if (ImGui::Button("Stop"))
        {
            m_videoPlayer.Close();
            m_loadedVideoPath.clear();
        }

        ImGui::SameLine();

        double duration = m_videoPlayer.GetDuration();
        double current  = m_videoPlayer.GetCurrentTime();
        float  progress = (duration > 0.0)
            ? static_cast<float>(current / duration)
            : 0.0f;

        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::SliderFloat("##Progress", &progress,
                               0.0f, 1.0f, "%.2f"))
        {
            m_videoPlayer.Seek(static_cast<double>(progress) * duration);
        }

        ImGui::Text("%02d:%02d / %02d:%02d",
                    static_cast<int>(current) / 60,
                    static_cast<int>(current) % 60,
                    static_cast<int>(duration) / 60,
                    static_cast<int>(duration) % 60);

        ImGui::Separator();
    }
    // Show thumbnail with play button overlay.
    else
    {
        void* thumbTex = thumbCache.GetThumbnail(a);
        if (thumbTex != nullptr)
        {
            float startY = ImGui::GetCursorScreenPos().y;
            ImVec2 sz    = CenterPreview(
                static_cast<float>(a.width > 0 ? a.width : 16),
                static_cast<float>(a.height > 0 ? a.height : 9));
            ImGui::Image(thumbTex, sz);
            ImGui::SetCursorScreenPos(
                ImVec2(ImGui::GetCursorScreenPos().x,
                       startY + kPreviewAreaHeight));
        }
        else
        {
            ImGui::Dummy(ImVec2(0, kPreviewAreaHeight));
        }

        ImGui::Separator();

        if (ImGui::Button(ICON_PLAY " Play Video"))
        {
            if (m_videoPlayer.Open(a.path))
            {
                m_loadedVideoPath = a.path.string();
                m_videoPlayer.Play();
            }
        }
    }
}

// ─── Draw3DPreview ───────────────────────────────────────────────────────────

void DetailPanel::Draw3DPreview(const AssetRecord& a)
{
    // Close video if switching to model.
    if (m_videoPlayer.IsOpen())
    {
        m_videoPlayer.Close();
        m_loadedVideoPath.clear();
    }

    if (m_loadedModelPath != a.path.string())
    {
        try
        {
            if (m_modelRenderer.LoadModel(a.path))
            {
                m_loadedModelPath = a.path.string();
            }
            else
            {
                m_loadedModelPath.clear();
            }
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "Model load failed: %s\n", e.what());
            m_loadedModelPath.clear();
        }
    }

    if (m_modelRenderer.HasModel())
    {
        float availW = ImGui::GetContentRegionAvail().x;
        float areaH  = (std::min)(
            kPreviewAreaHeight,
            ImGui::GetContentRegionAvail().y);
        int viewW = static_cast<int>(availW);
        int viewH = static_cast<int>(areaH);
        if (viewW < 1) viewW = 1;
        if (viewH < 1) viewH = 1;

        void* texID = nullptr;
        try
        {
            texID = m_modelRenderer.Render(
                m_offscreenRenderer, viewW, viewH);
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "Model render failed: %s\n", e.what());
        }

        if (texID != nullptr)
        {
            ImGui::Image(texID, ImVec2(
                static_cast<float>(viewW),
                static_cast<float>(viewH)));

            if (ImGui::IsItemHovered())
            {
                ImGuiIO& io = ImGui::GetIO();
                m_modelRenderer.HandleMouseInput(
                    io.MouseDelta.x, io.MouseDelta.y,
                    io.MouseWheel,
                    ImGui::IsMouseDown(ImGuiMouseButton_Left),
                    ImGui::IsMouseDown(ImGuiMouseButton_Right));
            }
        }

        ImGui::Separator();
    }
}

// ─── DrawImagePreview ────────────────────────────────────────────────────────

void DetailPanel::DrawImagePreview(const AssetRecord& a)
{
    // Close video if switching to image.
    if (m_videoPlayer.IsOpen())
    {
        m_videoPlayer.Close();
        m_loadedVideoPath.clear();
    }

    // Load full-res image when selection changes.
    if (m_loadedPreviewPath != a.path.string())
    {
        if (m_previewTexID != nullptr)
        {
            m_previewLoader.DestroyTexture(m_previewTexID);
            m_previewTexID = nullptr;
        }

        m_previewWidth  = 0;
        m_previewHeight = 0;

        ImageData img = ImageLoader::LoadImage(a.path, 4);
        if (img.pixels != nullptr)
        {
            m_previewTexID = m_previewLoader.CreateTexture(
                img.pixels, img.width, img.height);
            m_previewWidth  = img.width;
            m_previewHeight = img.height;
            img.Free();
        }

        m_loadedPreviewPath = a.path.string();
    }

    if (m_previewTexID != nullptr && m_previewWidth > 0 && m_previewHeight > 0)
    {
        float startY = ImGui::GetCursorScreenPos().y;
        ImVec2 sz    = CenterPreview(
            static_cast<float>(m_previewWidth),
            static_cast<float>(m_previewHeight));
        ImGui::Image(m_previewTexID, sz);
        ImGui::SetCursorScreenPos(
            ImVec2(ImGui::GetCursorScreenPos().x,
                   startY + kPreviewAreaHeight));
        ImGui::Separator();
    }
}

