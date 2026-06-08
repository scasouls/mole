#pragma once

#include <string>
#include <filesystem>

// Open a native folder picker dialog (Windows).
// Returns the selected path, or empty if cancelled.
std::filesystem::path BrowseForFolder(const char* title = "Select Folder");