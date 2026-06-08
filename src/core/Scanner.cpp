#include "core/Scanner.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

#include <stb_image.h>

extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

Scanner::Scanner()  = default;
Scanner::~Scanner()
{
    Cancel();

    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

void Scanner::Start(const std::filesystem::path&       root,
                    const std::vector<std::string>&     extensions)
{
    // Cancel any in-progress scan.
    if (m_running.load())
    {
        Cancel();
    }

    if (m_thread.joinable())
    {
        m_thread.join();
    }

    m_cancel.store(false);
    m_progress.store(0);
    {
        std::lock_guard lock(m_mutex);
        m_pending.clear();
    }

    m_running.store(true);
    m_thread = std::thread(&Scanner::ScanThread, this, root, extensions);
}

void Scanner::Cancel()
{
    m_cancel.store(true);
}

std::vector<AssetRecord> Scanner::TakePending()
{
    std::vector<AssetRecord> out;
    std::lock_guard lock(m_mutex);
    out.swap(m_pending);

    return out;
}

// ─── Background thread ───────────────────────────────────────────────────────

static std::string ToLower(const std::string& s)
{
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    return out;
}

void Scanner::ScanThread(std::filesystem::path           root,
                         std::vector<std::string>        extensions)
{
    // Normalize extensions to lowercase for comparison.
    for (auto& ext : extensions)
    {
        ext = ToLower(ext);
    }

    auto now = std::chrono::system_clock::now();
    auto importedAt = std::chrono::duration_cast<std::chrono::seconds>(
        now.time_since_epoch()).count();

    std::error_code ec;

    for (auto it = std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); ++it)
    {
        if (m_cancel.load())
        {
            break;
        }

        if (!it->is_regular_file(ec))
        {
            continue;
        }

        auto ext = ToLower(it->path().extension().string());
        if (ext.size() > 1 && ext[0] == '.')
        {
            ext = ext.substr(1);
        }

        // Check against allowed extensions.
        bool match = false;
        for (auto& allowed : extensions)
        {
            if (ext == allowed)
            {
                match = true;

                break;
            }
        }

        if (!match)
        {
            continue;
        }

        AssetRecord asset;
        asset.path       = it->path();
        asset.name       = it->path().stem().string();
        asset.format     = ext;
        asset.sizeBytes  = it->file_size(ec);
        asset.importedAt = importedAt;

        // Read image dimensions from header (fast, no pixel decode).
        if (ext == "png" || ext == "jpg" || ext == "jpeg" ||
            ext == "bmp" || ext == "tga" || ext == "webp")
        {
            int w = 0, h = 0;
            if (stbi_info(it->path().string().c_str(), &w, &h, nullptr))
            {
                asset.width  = w;
                asset.height = h;
            }
        }
        // Read video dimensions via FFmpeg (header only, no decode).
        else if (ext == "mp4" || ext == "avi" || ext == "mov" ||
                 ext == "mkv" || ext == "wmv" || ext == "flv")
        {
            AVFormatContext* fmtCtx = nullptr;
            if (avformat_open_input(&fmtCtx, it->path().string().c_str(),
                                    nullptr, nullptr) == 0)
            {
                if (avformat_find_stream_info(fmtCtx, nullptr) >= 0)
                {
                    for (unsigned int s = 0; s < fmtCtx->nb_streams; ++s)
                    {
                        if (fmtCtx->streams[s]->codecpar->codec_type ==
                            AVMEDIA_TYPE_VIDEO)
                        {
                            asset.width  = fmtCtx->streams[s]->codecpar->width;
                            asset.height = fmtCtx->streams[s]->codecpar->height;
                            break;
                        }
                    }
                }
                avformat_close_input(&fmtCtx);
            }
        }

        // created_at from file write time.
        auto ftime = it->last_write_time(ec);
        auto ctime = std::chrono::duration_cast<std::chrono::seconds>(
            ftime.time_since_epoch()).count();
        asset.createdAt = static_cast<int64_t>(ctime);

        {
            std::lock_guard lock(m_mutex);
            m_pending.push_back(std::move(asset));
        }

        m_progress.fetch_add(1);
    }

    m_running.store(false);
}