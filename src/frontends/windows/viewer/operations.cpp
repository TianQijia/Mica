#include "app.hpp"
#include "dialogs.hpp"
#include "../../../engine/platform/windows/gsa_paths.hpp"
#include <shellapi.h>
#include <algorithm>
#include <memory>
#include <set>
#include <utility>

namespace mica::win2 {
namespace {
using gsc::ReadOptions;
namespace native = shfile::native;

// Leave the input unlocked while idle. During each GSC operation keep
// a read-only share open across the core's own opens and publication.
class ImageRead {
    std::unique_ptr<void, decltype(&CloseHandle)> handle{nullptr, CloseHandle};
public:
    BY_HANDLE_FILE_INFORMATION info{};
    explicit ImageRead(const Path& path) {
        auto file = CreateFileW(native::inputPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        gsc::check(file != INVALID_HANDLE_VALUE, "无法读取图片，请重新打开文件。");
        handle.reset(file);
        gsc::check(GetFileInformationByHandle(file, &info), "无法读取文件信息，请重新打开文件。");
    }
    ImageRead(const Path& path, const BY_HANDLE_FILE_INFORMATION& opened,
              const gsc::Inspection& header) : ImageRead(path) {
        gsc::check(info.dwVolumeSerialNumber == opened.dwVolumeSerialNumber &&
                   info.nFileIndexHigh == opened.nFileIndexHigh &&
                   info.nFileIndexLow == opened.nFileIndexLow &&
                   info.nFileSizeHigh == opened.nFileSizeHigh &&
                   info.nFileSizeLow == opened.nFileSizeLow &&
                   !CompareFileTime(&info.ftLastWriteTime, &opened.ftLastWriteTime) &&
                   gsc::inspectJson(gsc::inspect(path)) == gsc::inspectJson(header),
                   "文件已更改，请重新打开。");
    }
};

bool suffix(const Path& path, const wchar_t* extension) {
    return !_wcsicmp(path.extension().c_str(), extension);
}

void legacy(HWND owner, const Path& path) {
    Text executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
    gsc::check(length && length < executable.size(), "无法定位应用程序。");
    executable.resize(length);
    const auto app = Path(executable).parent_path() /
                     (suffix(path, L".shpack") ? L"Mica Archive.exe" : L"Mica Studio.exe");
    gsc::check(fs::is_regular_file(app), "缺少兼容应用。请使用原版 Mica Studio 或 Archive 打开。");
    const auto argument = L"\"" + path.native() + L"\"";
    const auto result = ShellExecuteW(owner, L"open", app.c_str(), argument.c_str(), nullptr, SW_SHOWNORMAL);
    gsc::check(reinterpret_cast<INT_PTR>(result) > 32, "无法启动兼容应用。");
}

// Keep directories as roots for GSA. The explicit GSC image queue needs
// individual files, in user order with each dropped directory sorted.
void addSources(std::vector<Source>& list, const Paths& paths, bool images, const ReadOptions& task) {
    std::set<Text, native::LessPath> seen;
    for (const auto& item : list) {
        task.checkpoint();
        seen.insert(item.path.native());
    }
    for (const auto& input : paths) {
        task.checkpoint();
        auto path = native::absolutePath(input);
        if (!seen.insert(path.native()).second) continue;
        auto real = native::inputPath(path);
        auto status = fs::symlink_status(real);
        if (fs::is_regular_file(status)) {
            gsc::check(!images || imageFile(path), "请选择支持的图片。");
            list.push_back({path, fs::file_size(real), false});
            continue;
        }
        gsc::check(fs::is_directory(status) && path != path.root_path(), "请选择普通文件或文件夹。");
        const size_t start = list.size();
        uint64_t total = 0;
        for (const auto& entry : fs::recursive_directory_iterator(real)) {
            task.checkpoint();
            const auto& child = entry.path();
            native::attributes(child); // reject name-surrogate reparse points before descent
            const auto type = entry.symlink_status();
            if (fs::is_directory(type)) continue;
            gsc::check(fs::is_regular_file(type), "不支持符号链接或特殊文件。");
            if (!_wcsicmp(child.filename().c_str(), L".DS_Store")) continue;
            if (images) {
                if (!imageFile(child)) continue;
                auto file = native::absolutePath(child);
                if (seen.insert(file.native()).second) list.push_back({file, entry.file_size(), false});
            } else {
                const auto bytes = entry.file_size();
                gsc::check(bytes <= UINT64_MAX - total, "文件夹过大。");
                total += bytes;
            }
        }
        if (images) {
            std::sort(list.begin() + start, list.end(), [](const Source& a, const Source& b) {
                return native::LessPath{}(a.path.native(), b.path.native());
            });
        } else list.push_back({path, total, true});
    }
    task.checkpoint();
    gsc::check(!list.empty(), "未找到可添加的图片。");
}
} // namespace

void App::load(Paths paths, bool append) {
    if (paths.empty() || blocking()) return;
    if ((append || sources.empty()) && (encode() || page == Page::create)) {
        collect(std::move(paths));
        return;
    }
    if (paths.size() == 1) {
        const auto& file = paths.front();
        if (suffix(file, L".gsa") || suffix(file, L".gsc") ||
            suffix(file, L".shc") || suffix(file, L".shpack")) {
            openFile(file);
            return;
        }
    }
    reset(std::all_of(paths.begin(), paths.end(), imageFile) ? Page::encode : Page::create);
    collect(std::move(paths));
}

void App::openFile(Path file) {
    reset();
    queue(Work::open, L"读取文件", [this, file = native::absolutePath(file)](const ReadOptions& options) -> Worker::Apply {
        options.checkpoint();
        const auto status = fs::symlink_status(native::inputPath(file));
        if (fs::is_directory(status)) return [this, file] {
            reset(Page::create);
            collect({file});
        };
        gsc::check(fs::is_regular_file(status), "请选择普通文件。");
        if (suffix(file, L".shc") || suffix(file, L".shpack")) {
            return [this, file] {
                legacy(window, file);
                setMessage(L"已在兼容应用中打开");
            };
        }
        if (suffix(file, L".gsa")) {
            auto catalog = Catalog::open(file, options);
            return [this, file, catalog = std::move(catalog)]() mutable {
                doc = file;
                page = Page::archive;
                index = std::move(catalog);
                refresh();
                setMessage(L"就绪 · " + summary());
            };
        }
        const ImageRead source(file);
        auto metadata = gsc::inspect(file);
        options.checkpoint();
        return [this, file, metadata = std::move(metadata), opened = source.info]() mutable {
            doc = file;
            page = Page::image;
            imageFileInfo = opened;
            header = std::move(metadata);
            refresh();
            setMessage(L"内容未校验");
        };
    });
}

void App::collect(Paths paths) {
    if (paths.empty() || blocking()) return;
    queue(Work::scan, L"读取清单", [this, inputs = std::move(paths), list = sources, images = encode()]
          (const ReadOptions& options) mutable {
        addSources(list, inputs, images, options);
        return [this, list = std::move(list)]() mutable {
            const auto previous = focus;
            sources = std::move(list);
            if (!canPixelPack()) pixels = false;
            refresh();
            focus = std::min(previous, sources.size() - 1);
            if (encode()) {
                ensureVisible();
                openPreview();
            }
            else setMessage(L"就绪 · " + summary());
        };
    });
}

void App::choose(bool folders, bool add) {
    if (blocking()) return;
    auto inputs = chooseInputs(window, folders, add, add && encode());
    if (inputs.empty()) return;
    if (!add) { output.clear(); reset(); }
    else if (single()) output.clear();
    load(std::move(inputs), add);
}

void App::openPreview() {
    if (blocking() || !(archive() || encode() || page == Page::image)) return;
    const bool source = encode();
    const auto id = archive() && previewing && pictureId != Catalog::root ? pictureId : current();
    if (source && id >= sources.size()) return;
    if (archive() && (id >= index.rows.size() || !index.rows[id].image)) {
        setMessage(L"请选择可预览的图片");
        return;
    }
    const Path input = source ? sources[id].path : doc;
    const auto member = archive() ? index.rows[id].path : std::string{};
    const auto name = archive() ? index.rows[id].name : folderName(input);
    resetImage();
    pictureId = id;
    previewing = !source;
    touched = Clock::now();
    adjustControls();
    queue(Work::image, L"读取图片", [this, input, member, name, source, opened = imageFileInfo,
                                   expected = header](const ReadOptions& task) {
        bool exact = false;
        Surface image;
        if (source) {
            image = decodeFile(input, task);
        } else {
            std::optional<ImageRead> lock;
            if (member.empty()) lock.emplace(input, opened, expected);
            auto data = member.empty() ? gsc::preview(input, task) : gsc::gsa1::preview(input, member, task);
            exact = data.originalVerified;
            image = decodePreview(std::move(data), task);
        }
        task.checkpoint();
        return [this, image = std::move(image), exact, name, source]() mutable {
            active = std::move(image);
            originalVerified = exact;
            touched = Clock::now();
            setMessage((source ? L"就绪 · 预览 · " : L"预览 · ") + name);
        };
    });
}

void App::nextImage(int step) {
    if (blocking() || !step) return;
    if (encode() && !sources.empty()) {
        const auto count = sources.size();
        focusAt((focus + (step > 0 ? 1 : count - 1)) % count);
        return;
    }
    if (!archive() || !previewing || visible().empty()) return;
    // Keep the list cursor and scroll position intact while browsing B2.
    // Use the requested ID, even while its pixels are still in flight.
    const auto& ids = visible();
    auto it = std::find(ids.begin(), ids.end(), pictureId);
    size_t pos = it == ids.end() ? focus : size_t(it - ids.begin());
    for (size_t i = 0; i < ids.size(); ++i) {
        pos = (pos + (step > 0 ? 1 : ids.size() - 1)) % ids.size();
        if (!index.rows[ids[pos]].image) continue;
        if (pictureId != ids[pos]) {
            pictureId = ids[pos];
            openPreview();
        }
        return;
    }
}

void App::leavePreview() {
    if (!previewing || blocking()) return;
    if (job == Work::image) {
        worker.discard();
        job=Work::idle;
        stopping=false;
        event.reset();
        syncProgress();
    }
    previewing = false;
    resetImage();
    refresh(false);
    showFocus = archive();
}

void App::zoomTo(float value) {
    if (!active.width) return;
    zoom = value <= 0 ? 0 : std::clamp(value, .005f, 64.f);
    panX = panY = 0;
    touched = Clock::now();
    redraw();
}

void App::createOutput(bool exportOne) {
    if (blocking() || page == Page::home) return;
    const auto mode = page;
    const bool singleMember = archive() && (previewing || exportOne);
    const bool selected = singleMember || (archive() && index.selectedCount());
    const bool directory = archive() || (encode() && sources.size() > 1);
    Path suggestion;
    Paths files;
    gsc::gsa1::Selection names;
    if (archive()) {
        if (singleMember) {
            const auto id = previewing ? pictureId : current();
            gsc::check(id < index.rows.size(), "请选择要导出的项目。");
            names.push_back(index.rows[id].path);
        } else names = index.selection();
        suggestion = doc.parent_path() / (doc.stem().wstring() + L" - 提取");
    } else if (page == Page::image) {
        suggestion = doc.parent_path() / doc.stem();
        const Text extension = header.hasOriginal() ? wide(header.extension) : L".png";
        if (!suffix(suggestion, extension.c_str())) suggestion += extension;
    } else {
        if (sources.empty()) return;
        for (const auto& source : sources) files.push_back(source.path);
        const auto& first = files.front();
        if (page == Page::create) {
            suggestion = first.parent_path() / (sources.front().directory ? first.filename() : first.stem());
            suggestion += L".gsa";
        } else if (directory) {
            suggestion = first.parent_path() / L"GSC 图片";
        } else {
            suggestion = first;
            suggestion.replace_extension(L".gsc");
        }
    }
    const Path dest = output.empty() ? chooseOutput(window, suggestion, directory) : std::exchange(output, Path{});
    if (dest.empty()) return;
    lastSaved.clear();
    const auto imageMode = pixels ? gsc::ImageMode::pixels : gsc::ImageMode::original;
    queue(Work::save, L"准备保存", [this, mode, selected, dest, input = doc, imageMode, quick = fast,
                                   opened = imageFileInfo, expected = header,
                                   files = std::move(files), names = std::move(names)](const ReadOptions& task) {
        if (mode == Page::archive) {
            auto options = task;
            options.requireSelection = selected;
            gsc::gsa1::restoreSelected(input, dest, names, options);
        } else if (mode == Page::image) {
            const ImageRead lock(input, opened, expected);
            gsc::unpackImage(input, dest, task);
        } else if (mode == Page::create) {
            std::vector<std::string> utf8;
            utf8.reserve(files.size());
            for (const auto& file : files) utf8.push_back(file.u8string());
            gsc::gsa1::pack(dest, utf8, task, quick);
        } else if (files.size() == 1) {
            gsc::packImage(files.front(), dest, task, imageMode, quick);
        } else {
            gsc::packImages(files, dest, task, imageMode, quick);
        }
        return [this, dest, mode] {
            lastSaved = dest;
            if (mode == Page::image) verified = true;
            setMessage(L"完成 · " + dest.wstring());
        };
    });
}

void App::verify() {
    if (blocking() || !(archive() || page == Page::image)) return;
    const bool bundle = archive();
    const bool selected = bundle && index.selectedCount();
    auto names = bundle ? index.selection() : gsc::gsa1::Selection{};
    verified = false;
    queue(Work::verify, L"正在校验", [this, input = doc, bundle, selected, opened = imageFileInfo,
                                     expected = header, names = std::move(names)](const ReadOptions& task) {
        if (bundle) {
            auto options = task;
            options.requireSelection = selected;
            gsc::gsa1::restoreSelected(input, {}, names, options);
        } else {
            const ImageRead lock(input, opened, expected);
            gsc::verifyImage(input, task);
        }
        return [this, selected] {
            verified = !selected;
            setMessage(selected ? L"所选项目校验通过" : L"校验通过");
        };
    });
}
} // namespace mica::win2
