#pragma once

#include "ui/PanelContext.h"
#include "core/ThumbnailCache.h"
#include "renderer/OffscreenRenderer.h"
#include "renderer/ModelRenderer.h"
#include "formats/VideoPlayer.h"
#include "formats/ImageLoader.h"

#include <cstdint>
#include <string>
#include <vector>

#include "imgui.h"

struct AssetRecord;
class AssetLibrary;

class DetailPanel
{
public:
    DetailPanel()  = default;
    ~DetailPanel() = default;

    void Init(const PanelContext& ctx);

    // selectedAsset: nullptr if no asset is selected.
    // Returns true if selection should be cleared (e.g. after delete).
    bool Draw(const AssetRecord*          selectedAsset,
              AssetLibrary&               library,
              ThumbnailCache&             thumbCache,
              const std::vector<int64_t>& selectedIds);

private:
    OffscreenRenderer m_offscreenRenderer;
    ModelRenderer     m_modelRenderer;
    VideoPlayer       m_videoPlayer;
    ImageLoader       m_previewLoader;

    // Image preview state.
    std::string m_loadedPreviewPath;
    void*       m_previewTexID  = nullptr;
    int         m_previewWidth  = 0;
    int         m_previewHeight = 0;

    // Currently loaded model/video paths.
    std::string m_loadedModelPath;
    std::string m_loadedVideoPath;

    // Add-tag popup state.
    bool    m_showAddTagPopup = false;
    int64_t m_addTagAssetId   = 0;

    // Name editing state.
    bool m_editingName       = false;
    char m_nameEditBuf[256]  = {};
    int64_t m_nameEditAssetId = 0;

    void DrawVideoPreview(const AssetRecord& a, ThumbnailCache& thumbCache);
    void Draw3DPreview(const AssetRecord& a);
    void DrawImagePreview(const AssetRecord& a);

    static bool Is3DModel(const std::string& format);
    static bool IsVideo(const std::string& format);
    static ImVec2 CenterPreview(float contentW, float contentH);
};
