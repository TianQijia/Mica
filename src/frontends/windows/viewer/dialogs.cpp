#include "dialogs.hpp"
#include "../../../engine/platform/windows/archive_io.hpp"
#include <shobjidl.h>
#include <wrl/client.h>
#include <memory>
#include <stdexcept>

namespace mica::win2 {
namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

constexpr DWORD common = FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST |
                         FOS_DONTADDTORECENT | FOS_NODEREFERENCELINKS;

void require(HRESULT status) {
    if (FAILED(status)) throw std::runtime_error("Windows 无法打开选择窗口或读取所选路径。");
}

bool show(HWND owner, IFileDialog* dialog) {
    const HRESULT result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return false;
    require(result);
    return true;
}

fs::path pathOf(IShellItem* item) {
    PWSTR raw = nullptr;
    require(item->GetDisplayName(SIGDN_FILESYSPATH, &raw));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(raw, CoTaskMemFree);
    return fs::path(name.get());
}
} // namespace

std::vector<fs::path> chooseInputs(HWND owner, bool folders, bool multiple, bool imagesOnly) {
    ComPtr<IFileOpenDialog> dialog;
    require(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)));
    require(dialog->SetOptions(common | FOS_FILEMUSTEXIST | (multiple ? FOS_ALLOWMULTISELECT : 0) |
                               (folders ? FOS_PICKFOLDERS : 0)));
    require(dialog->SetTitle(folders ? L"选择文件夹" : imagesOnly ? L"选择图片" :
                             multiple ? L"选择要归档的文件" : L"打开 Mica 文件"));
    if (!folders) {
        static constexpr COMDLG_FILTERSPEC images{
            L"图片", L"*.png;*.bmp;*.jpg;*.jpeg;*.jpe;*.tif;*.tiff;*.webp;*.gif;*.avif;*.heic;*.hif;*.heif;*.jxl"};
        static constexpr COMDLG_FILTERSPEC files[] = {
            {L"Mica 归档和图片", L"*.gsa;*.gsc"}, {L"所有文件", L"*.*"}};
        if (imagesOnly) require(dialog->SetFileTypes(1, &images));
        else {
            require(dialog->SetFileTypes(2, files));
            require(dialog->SetFileTypeIndex(multiple ? 2 : 1));
        }
    }
    if (!show(owner, dialog.Get())) return {};
    ComPtr<IShellItemArray> items;
    require(dialog->GetResults(&items));
    DWORD count = 0;
    require(items->GetCount(&count));
    std::vector<fs::path> paths;
    paths.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        require(items->GetItemAt(i, &item));
        paths.push_back(pathOf(item.Get()));
    }
    return paths;
}

fs::path chooseOutput(HWND owner, const fs::path& suggestion, bool directory) {
    ComPtr<IFileSaveDialog> dialog;
    require(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)));
    // A folder picker only returns existing directories. A save dialog lets
    // extraction and batch jobs specify a new name without creating it.
    const auto ext = directory ? std::wstring{} : suggestion.extension().wstring();
    const wchar_t* title = directory ? L"选择保存位置并命名新文件夹" :
                           !_wcsicmp(ext.c_str(), L".gsa") ? L"创建 GSA 归档" :
                           !_wcsicmp(ext.c_str(), L".gsc") ? L"创建 GSC 图片" : L"导出文件";
    require(dialog->SetTitle(title));
    require(dialog->SetOptions(common | FOS_NOTESTFILECREATE | FOS_NOREADONLYRETURN));
    const auto pattern = L"*" + ext;
    const COMDLG_FILTERSPEC type{pattern.c_str(), pattern.c_str()};
    if (directory) {
        require(dialog->SetFileNameLabel(L"新文件夹名称"));
        require(dialog->SetOkButtonLabel(L"选择位置"));
    } else if (ext.size() > 1 && ext.find_first_of(L";*?") == std::wstring::npos) {
        require(dialog->SetFileTypes(1, &type));
        require(dialog->SetDefaultExtension(ext.c_str() + 1));
    }
    if (suggestion.has_filename()) require(dialog->SetFileName(suggestion.filename().c_str()));
    ComPtr<IShellItem> initial;
    if (suggestion.has_parent_path() &&
        SUCCEEDED(SHCreateItemFromParsingName(suggestion.parent_path().c_str(), nullptr, IID_PPV_ARGS(&initial))))
        require(dialog->SetFolder(initial.Get()));

    while (show(owner, dialog.Get())) {
        ComPtr<IShellItem> item;
        require(dialog->GetResult(&item));
        auto path = pathOf(item.Get());
        const auto target = shfile::native::outputPath(path);
        if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) return path;
            throw std::runtime_error("无法确认输出位置，请选择可访问的文件夹。");
        }
        MessageBoxW(owner, L"该名称已被占用，请换一个新名称。", title, MB_OK | MB_ICONINFORMATION);
    }
    return {};
}
} // namespace mica::win2
