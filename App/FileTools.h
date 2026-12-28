#pragma once

#include "Engine.h"
#include <algorithm>
#include <map>
#include <objbase.h>

namespace qz {
struct WorkFolder {
    fs::path path;

    static std::shared_ptr<WorkFolder> create() {
        auto base = fs::temp_directory_path() / L"QuinZipWork";
        fs::create_directory(base);
        const auto attributes = GetFileAttributesW(base.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
        base = fs::canonical(base);
        GUID id{};
        wchar_t name[40]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, ARRAYSIZE(name))) return {};
        const auto path = base / name;
        if (!CreateDirectoryW(path.c_str(), nullptr)) return {};
        auto folder = std::make_shared<WorkFolder>();
        folder->path = path;
        return folder;
    }

    ~WorkFolder() {
        if (path.empty()) return;
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return;
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

struct DiskHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~DiskHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    explicit operator bool() const { return value != INVALID_HANDLE_VALUE; }
};

inline bool fileTaskCanceled(HANDLE cancel) {
    return cancel && WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0;
}

inline bool copyFileData(fs::path const& from, fs::path const& to, bool replace = false) {
    const DiskHandle source{CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (!source) return false;
    std::vector<BYTE> buffer(1 << 16);
    bool complete = false;
    {
        const DiskHandle target{CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr,
            replace ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!target) return false;
        for (;;) {
            DWORD bytes = 0, written = 0;
            if (!ReadFile(source.value, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr)) break;
            if (!bytes) { complete = FlushFileBuffers(target.value) != FALSE; break; }
            if (!WriteFile(target.value, buffer.data(), bytes, &written, nullptr) || bytes != written) break;
        }
    }
    if (!complete && !replace) DeleteFileW(to.c_str());
    return complete;
}

inline wstring volumeSuffix(uint64_t part) {
    auto suffix = std::to_wstring(part);
    return L"." + wstring(suffix.size() < 3 ? 3 - suffix.size() : 0, L'0') + suffix;
}

inline CommandResult splitFile(fs::path const& input, fs::path const& folder, uint64_t volumeSize, HANDLE cancel) {
    const DiskHandle source{CreateFileW(input.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    LARGE_INTEGER length{};
    if (!source || !GetFileSizeEx(source.value, &length) || length.QuadPart <= 0 || !volumeSize)
        return {ERROR_INVALID_DATA, L"Choose a readable nonempty source file and a positive volume size."};
    const auto total = static_cast<uint64_t>(length.QuadPart);
    const auto count = (total - 1) / volumeSize + 1;
    if (count > 100000) return {ERROR_INVALID_DATA, L"Choose a larger volume size."};
    std::vector<fs::path> written;
    auto removePartial = [&] { for (auto const& part : written) DeleteFileW(part.c_str()); };
    std::vector<BYTE> buffer(1 << 20);
    uint64_t remaining = total;
    for (uint64_t part = 1; part <= count; ++part) {
        const auto file = folder / (input.filename().wstring() + volumeSuffix(part));
        DWORD error = ERROR_SUCCESS;
        {
            const DiskHandle destination{CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
            if (!destination) error = GetLastError();
            else {
                written.push_back(file);
                auto bytesInPart = std::min(remaining, volumeSize);
                while (bytesInPart && !error) {
                    if (fileTaskCanceled(cancel)) { error = ERROR_CANCELLED; break; }
                    DWORD got = 0, put = 0;
                    const auto read = static_cast<DWORD>(std::min<uint64_t>(bytesInPart, buffer.size()));
                    if (!ReadFile(source.value, buffer.data(), read, &got, nullptr) || got != read ||
                        !WriteFile(destination.value, buffer.data(), got, &put, nullptr) || put != got)
                        error = ERROR_WRITE_FAULT;
                    else bytesInPart -= got;
                }
            }
        }
        if (error) {
            removePartial();
            if (error == ERROR_CANCELLED) return {255, L"Split canceled."};
            return {error, L"Could not write " + file.wstring() + L". Choose an empty output location."};
        }
        remaining -= std::min(remaining, volumeSize);
    }
    return {0, L"Created " + std::to_wstring(count) + L" volumes in " + folder.wstring() + L"."};
}

inline CommandResult combineFiles(fs::path const& first, fs::path const& folder, HANDLE cancel) {
    if (first.extension() != L".001") return {ERROR_INVALID_DATA, L"Select the first volume, which ends in .001."};
    const auto stem = first.stem().wstring();
    std::map<uint64_t, fs::path> parts;
    for (auto const& item : fs::directory_iterator(first.parent_path())) {
        const auto name = item.path().filename().wstring();
        if (!name.starts_with(stem + L".")) continue;
        auto suffix = name.substr(stem.size() + 1);
        if (suffix.size() < 3 || suffix.size() > 12 || suffix.find_first_not_of(L"0123456789") != wstring::npos) continue;
        const auto index = std::stoull(suffix);
        if (volumeSuffix(index) != L"." + suffix || !item.is_regular_file()) continue;
        parts.emplace(index, item.path());
    }
    if (parts.size() < 2 || parts.begin()->first != 1 || parts.rbegin()->first != parts.size())
        return {ERROR_FILE_NOT_FOUND, L"At least two consecutively numbered volumes are required. Check for missing parts."};
    const auto output = folder / stem;
    DWORD error = ERROR_SUCCESS;
    {
        const DiskHandle destination{CreateFileW(output.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!destination) return {GetLastError(), L"Could not create " + output.wstring() + L". Choose a different output folder."};
        std::vector<BYTE> buffer(1 << 20);
        for (auto const& [index, part] : parts) {
            const DiskHandle source{CreateFileW(part.c_str(), GENERIC_READ, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
            if (!source) { error = GetLastError(); break; }
            for (;;) {
                if (fileTaskCanceled(cancel)) { error = ERROR_CANCELLED; break; }
                DWORD got = 0, put = 0;
                if (!ReadFile(source.value, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
                    error = ERROR_READ_FAULT;
                    break;
                }
                if (!got) break;
                if (!WriteFile(destination.value, buffer.data(), got, &put, nullptr) || put != got) {
                    error = ERROR_WRITE_FAULT;
                    break;
                }
            }
            if (error) break;
        }
    }
    if (error) {
        DeleteFileW(output.c_str());
        if (error == ERROR_CANCELLED) return {255, L"Combine canceled."};
        return {error, L"Could not combine the selected volumes."};
    }
    return {0, L"Combined file saved to " + output.wstring() + L"."};
}
}
