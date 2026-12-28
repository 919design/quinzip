#include "DragOut.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.h>
#include <objbase.h>

namespace qz {
using namespace winrt;
using namespace Windows::ApplicationModel::DataTransfer;
using namespace Windows::Storage;

namespace {
void clearOldDrops(fs::path const& cache) {
    using namespace std::chrono_literals;
    const auto expired = fs::file_time_type::clock::now() - 24h;
    std::error_code ec;
    for (fs::directory_iterator it(cache, ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        const auto name = path.filename().wstring();
        const auto attributes = GetFileAttributesW(path.c_str());
        GUID id{};
        if (path.parent_path() != cache || name.size() != 38 || FAILED(CLSIDFromString(name.c_str(), &id)) ||
            attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        std::error_code ageError;
        if (it->last_write_time(ageError) < expired && !ageError) {
            std::error_code removeError;
            fs::remove_all(path, removeError);
        }
    }
}

fs::path makeDropFolder() {
    const auto cache = fs::temp_directory_path() / L"QuinZipDrop";
    fs::create_directory(cache);
    const auto attributes = GetFileAttributesW(cache.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
    const auto absolute = fs::canonical(cache);
    clearOldDrops(absolute);
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, ARRAYSIZE(name))) return {};
    const auto folder = absolute / name;
    if (!CreateDirectoryW(folder.c_str(), nullptr)) return {};
    return folder;
}
}

Windows::Foundation::IAsyncAction prepareFileDrop(DataPackage data, Location source, std::vector<Entry> entries,
    DragFailure& failure) {
    co_await resume_background();
    try {
        if (source.archive) {
            auto plan = planArchiveDrag(source, entries);
            if (plan.needsPassword || !plan.error.empty()) {
                failure = {std::move(plan.error), plan.needsPassword};
                co_return;
            }
            const auto folder = makeDropFolder();
            if (folder.empty()) {
                failure.error = L"Could not create a temporary folder for this drop.";
                co_return;
            }
            wstring error;
            if (!extractDragFiles(plan, folder, error)) {
                std::error_code removeError;
                fs::remove_all(folder, removeError);
                failure.error = error.empty() ? L"Could not extract the selected files for this drop." : std::move(error);
                co_return;
            }
            // Explorer can queue the copy and use these files after the drag has completed.
            for (auto& entry : entries) entry.path = folder / archiveRelative(source, entry.path);
        }
        std::vector<IStorageItem> items;
        items.reserve(entries.size());
        for (auto const& entry : entries) {
            if (entry.folder) items.push_back(co_await StorageFolder::GetFolderFromPathAsync(entry.path.c_str()));
            else items.push_back(co_await StorageFile::GetFileFromPathAsync(entry.path.c_str()));
        }
        data.SetStorageItems(items, true);
        data.RequestedOperation(DataPackageOperation::Copy);
    } catch (hresult_error const& error) {
        failure.error = wstring(L"Windows could not access the files for the drop. ") + error.message().c_str();
    } catch (...) {
        failure.error = L"Could not prepare the selected files for the drop.";
    }
}
}
