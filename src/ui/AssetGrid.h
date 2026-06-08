#pragma once

#include "core/Database.h"

#include <cstddef>
#include <set>
#include <string>
#include <vector>

class AssetLibrary;
class ThumbnailCache;

// Displays assets in a scrollable grid with thumbnails.
class AssetGrid
{
public:
    AssetGrid()  = default;
    ~AssetGrid() = default;

    void Init(ThumbnailCache& thumbCache);

    // Draw the asset grid with a pre-filtered list of assets.
    // Returns the set of selected indices into the provided assets vector.
    const std::set<size_t>& Draw(const std::vector<AssetRecord>& assets);

    // Currently selected indices.
    const std::set<size_t>& GetSelectedIndices() const { return m_selected; }

    // Get selected asset ids from the provided asset list.
    std::vector<int64_t> GetSelectedIds(const std::vector<AssetRecord>& assets) const;

    // Clear selection.
    void ClearSelection() { m_selected.clear(); m_lastClicked = static_cast<size_t>(-1); }

private:
    void HandleClick(int idx, int total);

    ThumbnailCache* m_thumbCache = nullptr;

    int m_columns = 6;  // 1–10, controlled by slider

    char m_searchBuf[256] = {};

    std::set<size_t> m_selected;
    size_t           m_lastClicked = static_cast<size_t>(-1);
};