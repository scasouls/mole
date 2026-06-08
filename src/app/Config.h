#pragma once

#include <string>
#include <filesystem>

struct ConfigData {
    std::filesystem::path dbPath;

    // Window
    int windowWidth  = 1280;
    int windowHeight = 800;
    bool maximized   = false;
};

class Config {
public:
    Config();
    ~Config() = default;

    const ConfigData& Get() const { return m_data; }
    void Save();

private:
    ConfigData m_data;
    std::filesystem::path m_filePath;

    void Load();
    static std::filesystem::path GetConfigDir();
};