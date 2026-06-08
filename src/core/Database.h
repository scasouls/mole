#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <cstdint>

struct sqlite3;

// An asset record stored in the database.
struct AssetRecord
{
    int64_t                 id         = 0;
    std::filesystem::path   path;
    std::string             name;
    std::string             format;
    int64_t                 sizeBytes  = 0;
    int                     width      = 0;
    int                     height     = 0;
    int64_t                 createdAt  = 0;
    int64_t                 importedAt = 0;
    int                     rating     = 0;
    bool                    favorite   = false;
};

// A tag record.
struct TagRecord
{
    int64_t     id    = 0;
    std::string name;
    std::string color;
};

// Thin RAII wrapper around sqlite3.
class Database
{
public:
    Database();
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Open (or create) the database file. Returns false on failure.
    bool Open(const std::filesystem::path& dbPath);

    // Insert a single asset. Returns the row id, or -1 on duplicate / error.
    int64_t InsertAsset(const AssetRecord& asset);

    // Bulk insert — call inside a transaction for performance.
    int64_t InsertAssetUnchecked(const AssetRecord& asset);

    // Begin / commit / rollback a transaction.
    void BeginTransaction();
    void CommitTransaction();
    void RollbackTransaction();

    // Query all assets.
    std::vector<AssetRecord> GetAllAssets();

    // Query assets whose format is in the given set.
    std::vector<AssetRecord> GetAssetsByFormats(const std::vector<std::string>& formats);

    // Query assets matching a search string (name LIKE).
    std::vector<AssetRecord> SearchAssets(const std::string& query);

    // Rename an asset. Returns true on success.
    bool RenameAsset(int64_t assetId, const std::string& newName);

    // Delete an asset by id. Returns true on success.
    bool DeleteAsset(int64_t id);

    // Delete multiple assets by id. Returns number of rows deleted.
    int DeleteAssets(const std::vector<int64_t>& ids);

    // Count total assets.
    int64_t GetAssetCount();

    // ── Tags ───────────────────────────────────────────────────────────────

    // Create a tag. Returns the row id, or -1 on duplicate.
    int64_t AddTag(const std::string& name, const std::string& color = "#888888");

    // Delete a tag (and all associations).
    bool DeleteTag(int64_t tagId);

    // Get all tags.
    std::vector<TagRecord> GetAllTags();

    // Get tags for a specific asset.
    std::vector<TagRecord> GetAssetTags(int64_t assetId);

    // Associate a tag with an asset.
    bool AddTagToAsset(int64_t assetId, int64_t tagId);

    // Remove a tag from an asset.
    bool RemoveTagFromAsset(int64_t assetId, int64_t tagId);

    // ── Rating / Favorite ──────────────────────────────────────────────────

    // Set asset rating (0-5).
    bool SetAssetRating(int64_t assetId, int rating);

    // Toggle favorite flag.
    bool ToggleFavorite(int64_t assetId);

    // Get favorite assets.
    std::vector<AssetRecord> GetFavorites();

    // ── Collections ────────────────────────────────────────────────────────

    // Create a collection. Returns the row id.
    int64_t AddCollection(const std::string& name, int64_t parentId = 0);

    // Delete a collection (and all associations).
    bool DeleteCollection(int64_t collectionId);

    // Get all collections.
    std::vector<std::pair<int64_t, std::string>> GetCollections();

    // Get assets associated with a tag.
    std::vector<AssetRecord> GetAssetsByTag(int64_t tagId);

    // Get assets in a collection.
    std::vector<AssetRecord> GetAssetsByCollection(int64_t collectionId);

    // Add asset to collection.
    bool AddAssetToCollection(int64_t assetId, int64_t collectionId);

    // Remove asset from collection.
    bool RemoveAssetFromCollection(int64_t assetId, int64_t collectionId);

    // Close the database.
    void Close();

    sqlite3* GetHandle() const { return m_db; }

private:
    sqlite3* m_db = nullptr;

    void CreateSchema();
};