#include "utils/NativeDialog.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <commdlg.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

std::filesystem::path BrowseForFolder(const char* title)
{
    // COM is already initialized by SDL3, no need to call CoInitialize.

    IFileOpenDialog* pfd = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&pfd));

    if (FAILED(hr) || pfd == nullptr)
    {
        return {};
    }

    // Set folder-only mode.
    DWORD options = 0;
    pfd->GetOptions(&options);
    pfd->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);

    // Set title.
    if (title != nullptr)
    {
        // Convert to wide string.
        int wlen = MultiByteToWideChar(CP_UTF8, 0, title, -1, nullptr, 0);
        std::wstring wtitle(static_cast<size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, title, -1, wtitle.data(), wlen);
        pfd->SetTitle(wtitle.c_str());
    }

    // Show dialog.
    hr = pfd->Show(nullptr);

    if (FAILED(hr))
    {
        pfd->Release();
        return {};
    }

    // Get selected folder.
    IShellItem* item = nullptr;
    hr = pfd->GetResult(&item);

    if (FAILED(hr) || item == nullptr)
    {
        pfd->Release();
        return {};
    }

    PWSTR pathPtr = nullptr;
    hr = item->GetDisplayName(SIGDN_FILESYSPATH, &pathPtr);

    std::filesystem::path result;
    if (SUCCEEDED(hr) && pathPtr != nullptr)
    {
        result = pathPtr;
        CoTaskMemFree(pathPtr);
    }

    item->Release();
    pfd->Release();

    return result;
}