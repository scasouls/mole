#include "core/Database.h"
#include <sqlite3.h>
#include <cstdio>

Database::Database()  = default;
Database::~Database() { Close(); }

bool Database::Open(const std::filesystem::path& dbPath)
{
    // Ensure parent directory exists.
    std::filesystem::create_directories(dbPath.parent_path());

    int rc = sqlite3_open(dbPath.string().c_str(), &m_db);
    if (rc != SQLITE_OK)
    {
        std::fprintf(stderr, "sqlite3_open failed: %s\n", sqlite3_errmsg(m_db));
        m_db = nullptr;

        return false;
    }

    // Enable WAL mode for better concurrency.
    sqlite3_exec(m_db, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(m_db, "PRAGMA foreign_keys=ON;",  nullptr, nullptr, nullptr);

    CreateSchema();

    return true;
}

void Database::Close()
{
    if (m_db != nullptr)
    {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

void Database::CreateSchema()
{
    const char* sql = R"(
        CREATE TABLE IF NOT EXISTS assets (
            id          INTEGER PRIMARY KEY,
            path        TEXT NOT NULL UNIQUE,
            name        TEXT NOT NULL,
            format      TEXT NOT NULL,
            size_bytes  INTEGER,
            width       INTEGER,
            height      INTEGER,
            thumb_path  TEXT,
            created_at  INTEGER,
            imported_at INTEGER,
            rating      INTEGER DEFAULT 0,
            favorite    INTEGER DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS tags (
            id    INTEGER PRIMARY KEY,
            name  TEXT NOT NULL UNIQUE,
            color TEXT DEFAULT '#888888'
        );

        CREATE TABLE IF NOT EXISTS asset_tags (
            asset_id INTEGER REFERENCES assets(id) ON DELETE CASCADE,
            tag_id   INTEGER REFERENCES tags(id)   ON DELETE CASCADE,
            PRIMARY KEY (asset_id, tag_id)
        );

        CREATE TABLE IF NOT EXISTS collections (
            id        INTEGER PRIMARY KEY,
            name      TEXT NOT NULL,
            parent_id INTEGER REFERENCES collections(id),
            filter    TEXT
        );

        CREATE TABLE IF NOT EXISTS collection_assets (
            collection_id INTEGER REFERENCES collections(id) ON DELETE CASCADE,
            asset_id      INTEGER REFERENCES assets(id)      ON DELETE CASCADE,
            PRIMARY KEY (collection_id, asset_id)
        );

        CREATE TABLE IF NOT EXISTS scan_roots (
            id      INTEGER PRIMARY KEY,
            path    TEXT NOT NULL UNIQUE,
            formats TEXT,
            enabled INTEGER DEFAULT 1
        );
    )";

    char* errMsg = nullptr;
    int   rc     = sqlite3_exec(m_db, sql, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK)
    {
        std::fprintf(stderr, "CreateSchema failed: %s\n", errMsg);
        sqlite3_free(errMsg);
    }
}

// ─── Insert ──────────────────────────────────────────────────────────────────

int64_t Database::InsertAsset(const AssetRecord& asset)
{
    return InsertAssetUnchecked(asset);
}

int64_t Database::InsertAssetUnchecked(const AssetRecord& asset)
{
    const char* sql = R"(
        INSERT OR IGNORE INTO assets
            (path, name, format, size_bytes, width, height, created_at, imported_at)
        VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);
    )";

    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK)
    {
        return -1;
    }

    std::string pathStr = asset.path.string();

    sqlite3_bind_text (stmt, 1, pathStr.c_str(),      -1, SQLITE_TRANSIENT);
    sqlite3_bind_text (stmt, 2, asset.name.c_str(),    -1, SQLITE_TRANSIENT);
    sqlite3_bind_text (stmt, 3, asset.format.c_str(),  -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, asset.sizeBytes);
    sqlite3_bind_int (stmt, 5, asset.width);
    sqlite3_bind_int (stmt, 6, asset.height);
    sqlite3_bind_int64(stmt, 7, asset.createdAt);
    sqlite3_bind_int64(stmt, 8, asset.importedAt);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE)
    {
        return -1;
    }

    return sqlite3_last_insert_rowid(m_db);
}

// ─── Transactions ────────────────────────────────────────────────────────────

void Database::BeginTransaction()
{
    sqlite3_exec(m_db, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
}

void Database::CommitTransaction()
{
    sqlite3_exec(m_db, "COMMIT;", nullptr, nullptr, nullptr);
}

void Database::RollbackTransaction()
{
    sqlite3_exec(m_db, "ROLLBACK;", nullptr, nullptr, nullptr);
}

// ─── Queries ─────────────────────────────────────────────────────────────────

static AssetRecord ReadAssetRow(sqlite3_stmt* stmt)
{
    AssetRecord a;
    a.id         = sqlite3_column_int64(stmt, 0);
    a.path       = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    a.name       = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    a.format     = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    a.sizeBytes  = sqlite3_column_int64(stmt, 4);
    a.width      = sqlite3_column_int (stmt, 5);
    a.height     = sqlite3_column_int (stmt, 6);
    a.createdAt  = sqlite3_column_int64(stmt, 8);
    a.importedAt = sqlite3_column_int64(stmt, 9);
    a.rating     = sqlite3_column_int (stmt, 10);
    a.favorite   = sqlite3_column_int (stmt, 11) != 0;

    return a;
}

std::vector<AssetRecord> Database::GetAllAssets()
{
    std::vector<AssetRecord> result;

    const char* sql = "SELECT * FROM assets ORDER BY imported_at DESC;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        result.push_back(ReadAssetRow(stmt));
    }

    sqlite3_finalize(stmt);

    return result;
}

std::vector<AssetRecord> Database::GetAssetsByFormats(const std::vector<std::string>& formats)
{
    std::vector<AssetRecord> result;
    if (formats.empty())
    {
        return result;
    }

    // Build: SELECT * FROM assets WHERE format IN ('fbx','obj',...) ORDER BY imported_at DESC
    std::string sql = "SELECT * FROM assets WHERE format IN (";
    for (size_t i = 0; i < formats.size(); ++i)
    {
        if (i > 0)
        {
            sql += ",";
        }
        sql += "'" + formats[i] + "'";
    }
    sql += ") ORDER BY imported_at DESC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        result.push_back(ReadAssetRow(stmt));
    }

    sqlite3_finalize(stmt);

    return result;
}

std::vector<AssetRecord> Database::SearchAssets(const std::string& query)
{
    std::vector<AssetRecord> result;

    const char* sql = "SELECT * FROM assets WHERE name LIKE ?1 ORDER BY imported_at DESC;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    std::string like = "%" + query + "%";
    sqlite3_bind_text(stmt, 1, like.c_str(), -1, SQLITE_TRANSIENT);

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        result.push_back(ReadAssetRow(stmt));
    }

    sqlite3_finalize(stmt);

    return result;
}

int64_t Database::GetAssetCount()
{
    const char* sql = "SELECT COUNT(*) FROM assets;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return 0;
    }

    int64_t count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW)
    {
        count = sqlite3_column_int64(stmt, 0);
    }

    sqlite3_finalize(stmt);

    return count;
}

bool Database::RenameAsset(int64_t assetId, const std::string& newName)
{
    const char* sql = "UPDATE assets SET name = ?1 WHERE id = ?2;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_text (stmt, 1, newName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, assetId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

bool Database::DeleteAsset(int64_t id)
{
    const char* sql = "DELETE FROM assets WHERE id = ?1;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

int Database::DeleteAssets(const std::vector<int64_t>& ids)
{
    if (ids.empty())
    {
        return 0;
    }

    BeginTransaction();

    int deleted = 0;
    for (int64_t id : ids)
    {
        if (DeleteAsset(id))
        {
            ++deleted;
        }
    }

    CommitTransaction();

    return deleted;
}

// ─── Tags ────────────────────────────────────────────────────────────────────

int64_t Database::AddTag(const std::string& name, const std::string& color)
{
    const char* sql = "INSERT OR IGNORE INTO tags (name, color) VALUES (?1, ?2);";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return -1;
    }

    sqlite3_bind_text(stmt, 1, name.c_str(),  -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, color.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE)
    {
        return -1;
    }

    return sqlite3_last_insert_rowid(m_db);
}

bool Database::DeleteTag(int64_t tagId)
{
    const char* sql = "DELETE FROM tags WHERE id = ?1;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, tagId);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

std::vector<TagRecord> Database::GetAllTags()
{
    std::vector<TagRecord> result;

    const char* sql = "SELECT id, name, color FROM tags ORDER BY name;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        TagRecord t;
        t.id    = sqlite3_column_int64(stmt, 0);
        t.name  = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        t.color = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        result.push_back(std::move(t));
    }

    sqlite3_finalize(stmt);

    return result;
}

std::vector<TagRecord> Database::GetAssetTags(int64_t assetId)
{
    std::vector<TagRecord> result;

    const char* sql = R"(
        SELECT t.id, t.name, t.color
        FROM tags t
        JOIN asset_tags at ON t.id = at.tag_id
        WHERE at.asset_id = ?1
        ORDER BY t.name;
    )";

    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    sqlite3_bind_int64(stmt, 1, assetId);

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        TagRecord t;
        t.id    = sqlite3_column_int64(stmt, 0);
        t.name  = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        t.color = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        result.push_back(std::move(t));
    }

    sqlite3_finalize(stmt);

    return result;
}

bool Database::AddTagToAsset(int64_t assetId, int64_t tagId)
{
    const char* sql = "INSERT OR IGNORE INTO asset_tags (asset_id, tag_id) VALUES (?1, ?2);";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, assetId);
    sqlite3_bind_int64(stmt, 2, tagId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

bool Database::RemoveTagFromAsset(int64_t assetId, int64_t tagId)
{
    const char* sql = "DELETE FROM asset_tags WHERE asset_id = ?1 AND tag_id = ?2;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, assetId);
    sqlite3_bind_int64(stmt, 2, tagId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

std::vector<AssetRecord> Database::GetAssetsByTag(int64_t tagId)
{
    std::vector<AssetRecord> result;

    const char* sql = R"(
        SELECT a.* FROM assets a
        JOIN asset_tags at ON a.id = at.asset_id
        WHERE at.tag_id = ?1
        ORDER BY a.imported_at DESC;
    )";

    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    sqlite3_bind_int64(stmt, 1, tagId);

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        result.push_back(ReadAssetRow(stmt));
    }

    sqlite3_finalize(stmt);

    return result;
}

// ─── Rating / Favorite ───────────────────────────────────────────────────────

bool Database::SetAssetRating(int64_t assetId, int rating)
{
    const char* sql = "UPDATE assets SET rating = ?1 WHERE id = ?2;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int (stmt, 1, rating);
    sqlite3_bind_int64(stmt, 2, assetId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

bool Database::ToggleFavorite(int64_t assetId)
{
    const char* sql = "UPDATE assets SET favorite = 1 - favorite WHERE id = ?1;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, assetId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

std::vector<AssetRecord> Database::GetFavorites()
{
    std::vector<AssetRecord> result;

    const char* sql = "SELECT * FROM assets WHERE favorite = 1 ORDER BY imported_at DESC;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        result.push_back(ReadAssetRow(stmt));
    }

    sqlite3_finalize(stmt);

    return result;
}

// ─── Collections ─────────────────────────────────────────────────────────────

int64_t Database::AddCollection(const std::string& name, int64_t parentId)
{
    const char* sql = "INSERT INTO collections (name, parent_id) VALUES (?1, ?2);";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return -1;
    }

    sqlite3_bind_text (stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, parentId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE)
    {
        return -1;
    }

    return sqlite3_last_insert_rowid(m_db);
}

bool Database::DeleteCollection(int64_t collectionId)
{
    const char* sql = "DELETE FROM collections WHERE id = ?1;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, collectionId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

std::vector<std::pair<int64_t, std::string>> Database::GetCollections()
{
    std::vector<std::pair<int64_t, std::string>> result;

    const char* sql = "SELECT id, name FROM collections ORDER BY name;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        int64_t id   = sqlite3_column_int64(stmt, 0);
        auto    name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        result.emplace_back(id, name);
    }

    sqlite3_finalize(stmt);

    return result;
}

std::vector<AssetRecord> Database::GetAssetsByCollection(int64_t collectionId)
{
    std::vector<AssetRecord> result;

    const char* sql = R"(
        SELECT a.* FROM assets a
        JOIN collection_assets ca ON a.id = ca.asset_id
        WHERE ca.collection_id = ?1
        ORDER BY a.imported_at DESC;
    )";

    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return result;
    }

    sqlite3_bind_int64(stmt, 1, collectionId);

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        result.push_back(ReadAssetRow(stmt));
    }

    sqlite3_finalize(stmt);

    return result;
}

bool Database::AddAssetToCollection(int64_t assetId, int64_t collectionId)
{
    const char* sql = "INSERT OR IGNORE INTO collection_assets (asset_id, collection_id) VALUES (?1, ?2);";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, assetId);
    sqlite3_bind_int64(stmt, 2, collectionId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}

bool Database::RemoveAssetFromCollection(int64_t assetId, int64_t collectionId)
{
    const char* sql = "DELETE FROM collection_assets WHERE asset_id = ?1 AND collection_id = ?2;";
    sqlite3_stmt* stmt = nullptr;

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, assetId);
    sqlite3_bind_int64(stmt, 2, collectionId);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    return rc == SQLITE_DONE;
}