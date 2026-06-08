#pragma once

#include "core/Database.h"
#include "core/Scanner.h"

#include <string>
#include <vector>

// High-level asset management facade.
// Owns the Database and Scanner; provides query and import operations
// for the UI layer.
class AssetLibrary
{
public:
    AssetLibrary();
    ~AssetLibrary() = default;

    AssetLibrary(const AssetLibrary&) = delete;
    AssetLibrary& operator=(const AssetLibrary&) = delete;

    // Open (or create) the library database.
    bool Open(const std::filesystem::path& dbPath);

    // ── Import ──────────────────────────────────────────────────────────────

    // Start a background scan of the given folder.
    void StartScan(const std::filesystem::path& folder,
                   const std::vector<std::string>& extensions);

    // Cancel the running scan.
    void CancelScan();

    // Flush pending scan results into the database.
    // Call once per frame from the main thread.
    int FlushScanResults();

    // Is a scan currently running?
    bool IsScanning() const;

    // Number of files found by the current / last scan.
    int  GetScanProgress() const;

    // ── Queries ─────────────────────────────────────────────────────────────

    // All assets, newest first.
    const std::vector<AssetRecord>& GetAllAssets();

    // Filter by format set.
    std::vector<AssetRecord> GetAssetsByFormats(const std::vector<std::string>& formats);

    // Full-text search on name.
    std::vector<AssetRecord> SearchAssets(const std::string& query);

    // Total count.
    int64_t GetAssetCount();

    // Rename an asset. Returns true on success.
    bool RenameAsset(int64_t assetId, const std::string& newName);

    // Delete a single asset by id.
    bool DeleteAsset(int64_t id);

    // Delete multiple assets by id.
    int DeleteAssets(const std::vector<int64_t>& ids);

    // ── Tags ────────────────────────────────────────────────────────────────

    // Create a tag. Returns the row id.
    int64_t AddTag(const std::string& name, const std::string& color = "#888888");

    // Delete a tag.
    bool DeleteTag(int64_t tagId);

    // Get all tags.
    std::vector<TagRecord> GetAllTags();

    // Get tags for a specific asset.
    std::vector<TagRecord> GetAssetTags(int64_t assetId);

    // Get assets associated with a tag.
    std::vector<AssetRecord> GetAssetsByTag(int64_t tagId);

    // Associate / disassociate tags with assets.
    bool AddTagToAsset(int64_t assetId, int64_t tagId);
    bool RemoveTagFromAsset(int64_t assetId, int64_t tagId);

    // ── Rating / Favorite ───────────────────────────────────────────────────

    bool SetAssetRating(int64_t assetId, int rating);
    bool ToggleFavorite(int64_t assetId);

    // Get favorite assets.
    const std::vector<AssetRecord>& GetFavorites();

    // ── Filtering ───────────────────────────────────────────────────────────

    // Get assets by format category.
    std::vector<AssetRecord> Get3DModels();
    std::vector<AssetRecord> GetImages();
    std::vector<AssetRecord> GetVideos();

    // Force a refresh of the cached asset list from the database.
    void RefreshCache();

private:
    Database                  m_db;
    Scanner                   m_scanner;
    std::vector<AssetRecord>  m_cachedAssets;
    std::vector<AssetRecord>  m_cachedFavorites;
    bool                      m_cacheDirty      = true;
    bool                      m_favoritesDirty   = true;
};