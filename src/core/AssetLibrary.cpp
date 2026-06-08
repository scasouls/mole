#include "core/AssetLibrary.h"

AssetLibrary::AssetLibrary() = default;

bool AssetLibrary::Open(const std::filesystem::path& dbPath)
{
    if (!m_db.Open(dbPath))
    {
        return false;
    }

    m_cacheDirty = true;

    return true;
}

// ── Import ───────────────────────────────────────────────────────────────────

void AssetLibrary::StartScan(const std::filesystem::path&       folder,
                              const std::vector<std::string>&    extensions)
{
    m_scanner.Start(folder, extensions);
}

void AssetLibrary::CancelScan()
{
    m_scanner.Cancel();
}

int AssetLibrary::FlushScanResults()
{
    auto pending = m_scanner.TakePending();
    if (pending.empty())
    {
        return 0;
    }

    m_db.BeginTransaction();

    int imported = 0;
    for (auto& asset : pending)
    {
        int64_t id = m_db.InsertAssetUnchecked(asset);
        if (id > 0)
        {
            ++imported;
        }
    }

    m_db.CommitTransaction();

    if (imported > 0)
    {
        m_cacheDirty = true;
    }

    return imported;
}

bool AssetLibrary::IsScanning() const
{
    return m_scanner.IsRunning();
}

int AssetLibrary::GetScanProgress() const
{
    return m_scanner.GetProgress();
}

// ── Queries ──────────────────────────────────────────────────────────────────

const std::vector<AssetRecord>& AssetLibrary::GetAllAssets()
{
    if (m_cacheDirty)
    {
        RefreshCache();
    }

    return m_cachedAssets;
}

std::vector<AssetRecord> AssetLibrary::GetAssetsByFormats(
    const std::vector<std::string>& formats)
{
    return m_db.GetAssetsByFormats(formats);
}

std::vector<AssetRecord> AssetLibrary::SearchAssets(const std::string& query)
{
    return m_db.SearchAssets(query);
}

int64_t AssetLibrary::GetAssetCount()
{
    return m_db.GetAssetCount();
}

void AssetLibrary::RefreshCache()
{
    m_cachedAssets = m_db.GetAllAssets();
    m_cacheDirty   = false;
}

bool AssetLibrary::RenameAsset(int64_t assetId, const std::string& newName)
{
    bool ok = m_db.RenameAsset(assetId, newName);
    if (ok)
    {
        m_cacheDirty = true;
    }

    return ok;
}

bool AssetLibrary::DeleteAsset(int64_t id)
{
    bool ok = m_db.DeleteAsset(id);
    if (ok)
    {
        m_cacheDirty = true;
    }

    return ok;
}

int AssetLibrary::DeleteAssets(const std::vector<int64_t>& ids)
{
    int deleted = m_db.DeleteAssets(ids);
    if (deleted > 0)
    {
        m_cacheDirty = true;
    }

    return deleted;
}

// ── Tags ─────────────────────────────────────────────────────────────────────

int64_t AssetLibrary::AddTag(const std::string& name, const std::string& color)
{
    return m_db.AddTag(name, color);
}

bool AssetLibrary::DeleteTag(int64_t tagId)
{
    return m_db.DeleteTag(tagId);
}

std::vector<TagRecord> AssetLibrary::GetAllTags()
{
    return m_db.GetAllTags();
}

std::vector<TagRecord> AssetLibrary::GetAssetTags(int64_t assetId)
{
    return m_db.GetAssetTags(assetId);
}

bool AssetLibrary::AddTagToAsset(int64_t assetId, int64_t tagId)
{
    return m_db.AddTagToAsset(assetId, tagId);
}

bool AssetLibrary::RemoveTagFromAsset(int64_t assetId, int64_t tagId)
{
    return m_db.RemoveTagFromAsset(assetId, tagId);
}

std::vector<AssetRecord> AssetLibrary::GetAssetsByTag(int64_t tagId)
{
    return m_db.GetAssetsByTag(tagId);
}

// ── Rating / Favorite ────────────────────────────────────────────────────────

bool AssetLibrary::SetAssetRating(int64_t assetId, int rating)
{
    bool ok = m_db.SetAssetRating(assetId, rating);
    if (ok)
    {
        m_cacheDirty     = true;
        m_favoritesDirty = true;
    }

    return ok;
}

bool AssetLibrary::ToggleFavorite(int64_t assetId)
{
    bool ok = m_db.ToggleFavorite(assetId);
    if (ok)
    {
        m_cacheDirty     = true;
        m_favoritesDirty = true;
    }

    return ok;
}

const std::vector<AssetRecord>& AssetLibrary::GetFavorites()
{
    if (m_favoritesDirty)
    {
        m_cachedFavorites = m_db.GetFavorites();
        m_favoritesDirty  = false;
    }

    return m_cachedFavorites;
}

// ── Filtering ────────────────────────────────────────────────────────────────

std::vector<AssetRecord> AssetLibrary::Get3DModels()
{
    return m_db.GetAssetsByFormats({"fbx", "obj", "gltf", "glb", "stl", "3ds"});
}

std::vector<AssetRecord> AssetLibrary::GetImages()
{
    return m_db.GetAssetsByFormats({"png", "jpg", "jpeg", "bmp", "tga", "webp", "gif"});
}

std::vector<AssetRecord> AssetLibrary::GetVideos()
{
    return m_db.GetAssetsByFormats({"mp4", "avi", "mov", "mkv", "wmv", "flv"});
}