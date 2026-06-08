#pragma once

#include "core/Database.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Scans a directory tree in a background thread, collecting AssetRecords
// whose extensions match the provided filter set.
//
// The main thread drains pending results periodically via TakePending(),
// then writes them to the database inside a transaction.
class Scanner
{
public:
    Scanner();
    ~Scanner();

    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    // Start scanning. If a scan is already running it is cancelled first.
    void Start(const std::filesystem::path& root,
               const std::vector<std::string>& extensions);

    // Request cancellation (non-blocking).
    void Cancel();

    // True while the background thread is active.
    bool IsRunning() const { return m_running.load(); }

    // Number of files found so far.
    int  GetProgress() const { return m_progress.load(); }

    // Drain all pending results (thread-safe, swaps out the internal vector).
    std::vector<AssetRecord> TakePending();

private:
    void ScanThread(std::filesystem::path root,
                    std::vector<std::string> extensions);

    std::thread              m_thread;
    std::atomic<bool>        m_running  = false;
    std::atomic<bool>        m_cancel   = false;
    std::atomic<int>         m_progress = 0;

    std::mutex               m_mutex;
    std::vector<AssetRecord> m_pending;
};