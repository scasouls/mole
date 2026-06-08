#include "Config.h"
#include <nlohmann/json.hpp>
#include <fstream>

using json = nlohmann::json;

Config::Config(): m_filePath(GetConfigDir() / "config.json")
{
    std::filesystem::create_directories(GetConfigDir());
    Load();
}

std::filesystem::path Config::GetConfigDir()
{
    return std::filesystem::path(getenv("USERPROFILE")) / ".mole";
}

void Config::Load()
{
    std::ifstream f(m_filePath);
    if (!f.is_open())
    {
        return;
    }

    try
    {
        json j;
        f >> j;

        if (j.contains("window"))
        {
            auto& w = j["window"];
            m_data.windowWidth  = w.value("width",  1280);
            m_data.windowHeight = w.value("height", 800);
            m_data.maximized    = w.value("maximized", false);
        }

        if (j.contains("dbPath"))
        {
            m_data.dbPath = j["dbPath"].get<std::string>();
        }
    }
    catch (...)
    {
        /* use defaults */
    }
}

void Config::Save()
{
    json j;
    j["window"]["width"]     = m_data.windowWidth;
    j["window"]["height"]    = m_data.windowHeight;
    j["window"]["maximized"] = m_data.maximized;
    j["dbPath"]              = m_data.dbPath.string();

    std::ofstream f(m_filePath);
    if (f.is_open())
    {
        f << j.dump(4);
    }
}