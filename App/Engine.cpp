#include "Engine.h"
#include <wrl/client.h>
#include <atomic>
#include <sstream>
#include <functional>
#include <map>
#include <algorithm>
#include <unordered_map>
#include <utility>
#include <shlwapi.h>
#include "../CPP/Common/MyInitGuid.h"
#include "../CPP/7zip/Archive/IArchive.h"
#include "../CPP/7zip/IPassword.h"

namespace qz {
using Microsoft::WRL::ComPtr;

fs::path bin() {
    wchar_t path[32768];
    auto count = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return fs::path(wstring(path, count)).parent_path();
}

static wstring extension(fs::path const& file) {
    auto ext = file.extension().wstring();
    if (!ext.empty()) ext.erase(0, 1);
    CharLowerBuffW(ext.data(), (DWORD)ext.size());
    return ext;
}

struct Property : PROPVARIANT {
    Property() { PropVariantInit(this); }
    ~Property() { PropVariantClear(this); }
    Property(Property const&) = delete;
    wstring text() const { return vt == VT_BSTR && bstrVal ? wstring(bstrVal, SysStringLen(bstrVal)) : L""; }
    bool yes() const { return vt == VT_BOOL && boolVal == VARIANT_TRUE; }
    uint64_t number() const { return vt == VT_UI8 ? uhVal.QuadPart : vt == VT_UI4 ? ulVal : 0; }
};

// Bridge a read-only file handle to the upstream 7-Zip stream interface.
class Input final : public IInStream {
    std::atomic<ULONG> refs{1};
    HANDLE handle;
public:
    explicit Input(fs::path const& file) : handle(CreateFileW(file.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~Input() { if (valid()) CloseHandle(handle); }
    bool valid() const { return handle != INVALID_HANDLE_VALUE; }
    STDMETHODIMP QueryInterface(REFIID iid, void** result) noexcept override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid != IID_IUnknown && iid != IID_IInStream && iid != IID_ISequentialInStream) return E_NOINTERFACE;
        *result = static_cast<IInStream*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        auto left = --refs;
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP Read(void* data, UInt32 size, UInt32* processed) noexcept override {
        DWORD count = 0;
        BOOL ok = ReadFile(handle, data, size, &count, nullptr);
        if (processed) *processed = count;
        return ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    STDMETHODIMP Seek(Int64 offset, UInt32 origin, UInt64* pos) noexcept override {
        LARGE_INTEGER distance{}, result{};
        distance.QuadPart = offset;
        if (!SetFilePointerEx(handle, distance, &result, origin)) return HRESULT_FROM_WIN32(GetLastError());
        if (pos) *pos = result.QuadPart;
        return S_OK;
    }
};

struct Handler {
    GUID clsid;
    wstring format;
    std::string signature;
    std::vector<std::string> alternateSignatures;
    uint32_t offset;
};
struct Codecs {
    HMODULE module = LoadLibraryExW((bin() / L"7z.dll").c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    Func_CreateObject create = nullptr;
    std::unordered_map<wstring, std::vector<size_t>> extensions;
    std::vector<Handler> handlers;
    std::vector<ArchiveFormat> writable;
    Codecs() {
        if (!module) return;
        create = reinterpret_cast<Func_CreateObject>(GetProcAddress(module, "CreateObject"));
        auto count = reinterpret_cast<Func_GetNumberOfFormats>(GetProcAddress(module, "GetNumberOfFormats"));
        auto prop = reinterpret_cast<Func_GetHandlerProperty2>(GetProcAddress(module, "GetHandlerProperty2"));
        UInt32 n = 0;
        if (!create || !count || !prop || FAILED(count(&n))) return;
        for (UInt32 i = 0; i < n; ++i) {
            Property ext, id, name, signature, multi, offset, update;
            using namespace NArchive::NHandlerPropID;
            prop(i, kExtension, &ext);
            prop(i, kClassID, &id);
            prop(i, kName, &name);
            prop(i, kSignature, &signature);
            prop(i, kMultiSignature, &multi);
            prop(i, kSignatureOffset, &offset);
            prop(i, kUpdate, &update);
            if (id.vt != VT_BSTR || SysStringByteLen(id.bstrVal) != sizeof(GUID)) continue;
            Handler handler{{}, name.text(), {}, {}, static_cast<uint32_t>(offset.number())};
            memcpy(&handler.clsid, id.bstrVal, sizeof(GUID));
            if (signature.vt == VT_BSTR && signature.bstrVal)
                handler.signature.assign(reinterpret_cast<char const*>(signature.bstrVal), SysStringByteLen(signature.bstrVal));
            if (multi.vt == VT_BSTR && multi.bstrVal) {
                auto data = reinterpret_cast<unsigned char const*>(multi.bstrVal);
                size_t length = SysStringByteLen(multi.bstrVal);
                while (length) {
                    const size_t size = *data++;
                    if (!size || size >= length) break;
                    handler.alternateSignatures.emplace_back(reinterpret_cast<char const*>(data), size);
                    data += size;
                    length -= size + 1;
                }
            }
            std::wistringstream list(ext.text());
            wstring first;
            for (wstring key; list >> key;) {
                if (first.empty()) first = key;
                extensions[key].push_back(handlers.size());
            }
            if (update.yes() && !first.empty()) writable.push_back({handler.format, first});
            handlers.push_back(std::move(handler));
        }
    }
};

static Codecs const& codecs() {
    static Codecs const instance;
    return instance;
}

static bool hashExtension(wstring const& ext) {
    static const std::wstring_view names[] = {L"sha256", L"sha512", L"sha384", L"sha224",
        L"sha512-224", L"sha512-256", L"sha3-224", L"sha3-256", L"sha3-384", L"sha3-512",
        L"sha1", L"sha2", L"sha3", L"sha", L"md5", L"blake2s", L"blake2b", L"blake2sp", L"xxh64",
        L"crc32", L"crc64", L"cksum"};
    return std::find(std::begin(names), std::end(names), ext) != std::end(names);
}

bool isArchive(fs::path const& file) {
    const auto ext = extension(file);
    // Do not treat executables and system binaries as ordinary archives.
    return ext != L"exe" && ext != L"dll" && ext != L"sys" && ext != L"obj"
        && ext != L"pdb" && (codecs().extensions.contains(ext) || hashExtension(ext));
}

std::vector<ArchiveFormat> writableFormats() { return codecs().writable; }

class OpenCallback : public IArchiveOpenCallback, public ICryptoGetTextPassword {
    std::atomic<ULONG> refs{1};
    ArchiveSecret const* secret;
public:
    bool asked = false;
    explicit OpenCallback(ArchiveSecret const* password) : secret(password) {}
    STDMETHODIMP QueryInterface(REFIID id, void** result) noexcept override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (id == IID_IUnknown || id == IID_IArchiveOpenCallback)
            *result = static_cast<IArchiveOpenCallback*>(this);
        else if (id == IID_ICryptoGetTextPassword)
            *result = static_cast<ICryptoGetTextPassword*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto left = --refs;
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP SetTotal(const UInt64*, const UInt64*) noexcept override { return S_OK; }
    STDMETHODIMP SetCompleted(const UInt64*, const UInt64*) noexcept override { return S_OK; }
    STDMETHODIMP CryptoGetTextPassword(BSTR* password) noexcept override {
        if (!password) return E_POINTER;
        asked = true;
        *password = nullptr;
        if (!secret) return E_ABORT;
        *password = SysAllocStringLen(secret->value.data(), static_cast<UINT>(secret->value.size()));
        return *password ? S_OK : E_OUTOFMEMORY;
    }
};

static ComPtr<IInArchive> openArchive(Location const& location, Listing& result) {
    auto const& dll = codecs();
    if (!dll.create) { result.error = L"The archive engine could not be loaded."; return {}; }
    const auto ext = extension(location.disk);
    if (ext == L"001") {
        result.error = L"Split-volume browsing is unavailable. Use Extract or Test on the first volume.";
        return {};
    }
    ComPtr<Input> stream;
    stream.Attach(new Input(location.disk));
    if (!stream->valid()) { result.error = L"Could not read this archive."; return {}; }
    std::vector<bool> tried(dll.handlers.size());
    bool passwordRequested = false;
    auto attempt = [&](size_t index, bool scan = false) -> ComPtr<IInArchive> {
        if (tried[index] || passwordRequested) return {};
        tried[index] = true;
        auto const& handler = dll.handlers[index];
        if (handler.format == L"Split") return {};
        ComPtr<OpenCallback> callback;
        callback.Attach(new OpenCallback(location.secret.get()));
        ComPtr<IInArchive> archive;
        const UInt64 check = scan ? 8ull << 20 : 0;
        stream->Seek(0, FILE_BEGIN, nullptr);
        if (dll.create(&handler.clsid, &IID_IInArchive, reinterpret_cast<void**>(archive.GetAddressOf())) != S_OK)
            return {};
        if (archive->Open(stream.Get(), &check, callback.Get()) == S_OK) {
            result.format = handler.format;
            result.headerEncrypted = callback->asked;
            return archive;
        }
        passwordRequested = callback->asked;
        return {};
    };
    if (isArchive(location.disk) && location.openMode != ArchiveOpenMode::scan) {
        const auto found = dll.extensions.find(ext);
        if (found != dll.extensions.end())
            for (auto index : found->second)
                if (auto archive = attempt(index, location.openMode == ArchiveOpenMode::automatic)) return archive;
    }
    if (!passwordRequested) {
        // Handle renamed archives and embedded signatures in self-extracting files.
        const bool scan = location.openMode != ArchiveOpenMode::container;
        std::string prefix(scan ? 8 << 20 : 64 << 10, '\0');
        UInt32 read = 0;
        stream->Seek(0, FILE_BEGIN, nullptr);
        if (stream->Read(prefix.data(), static_cast<UInt32>(prefix.size()), &read) == S_OK) prefix.resize(read);
        else prefix.clear();
        auto match = [&](std::string const& signature, uint32_t offset, bool embedded) {
            if (signature.empty() || offset > prefix.size() || signature.size() > prefix.size() - offset) return false;
            return embedded ? prefix.find(signature, offset) != std::string::npos
                : prefix.compare(offset, signature.size(), signature) == 0;
        };
        for (const auto embedded : {false, true}) {
            if (embedded && !scan) break;
            for (size_t i = 0; i < dll.handlers.size() && !passwordRequested; ++i) {
                auto const& handler = dll.handlers[i];
                // Prefer known archive signatures over the container of a self-extracting executable.
                if (handler.format == L"PE" || handler.format == L"COFF") continue;
                auto matches = [&](std::string const& signature) { return match(signature, handler.offset, embedded); };
                if (matches(handler.signature) || std::any_of(handler.alternateSignatures.begin(), handler.alternateSignatures.end(), matches))
                    if (auto archive = attempt(i, embedded)) return archive;
            }
        }
        for (size_t i = 0; i < dll.handlers.size() && !passwordRequested; ++i)
            if (auto archive = attempt(i, location.openMode == ArchiveOpenMode::scan)) return archive;
    }
    result.needsPassword = passwordRequested;
    result.error = passwordRequested ? (location.secret ? L"Could not unlock with that password." :
        L"This archive has encrypted file names.") :
        L"Could not read this archive. Check that it is complete and uses a supported format.";
    return {};
}

static void readArchive(Location const& location, Listing& result) {
    if (hashExtension(extension(location.disk))) {
        const auto listing = runCli({L"l", L"-slt", L"-tHash", L"-spd", L"--", location.disk.wstring()},
            location.disk.parent_path());
        if (listing.code == 0) {
            result.format = L"Hash";
            result.packed = fs::file_size(location.disk);
            std::wistringstream lines(listing.output);
            bool files = false;
            for (wstring line; std::getline(lines, line);) {
                if (line.ends_with(L'\r')) line.pop_back();
                if (line == L"----------") files = true;
                else if (files && line.starts_with(L"Path = ")) {
                    fs::path path(line.substr(7));
                    if (!path.has_root_path() && !path.filename().empty())
                        result.entries.push_back({path.wstring(), std::move(path)});
                } else if (files && !result.entries.empty() && line.starts_with(L"Checksum = ")) {
                    result.entries.back().checksum = line.substr(11);
                }
            }
            return;
        }
    }
    auto archive = openArchive(location, result);
    if (!archive) return;
    result.packed = fs::file_size(location.disk);
    UInt32 count = 0;
    if (FAILED(archive->GetNumberOfItems(&count))) { result.error = L"Could not list the archive."; return; }
    std::unordered_map<wstring, size_t> folders;
    const wstring prefix = location.inner.empty() ? L"" : location.inner.wstring() + L"\\";
    for (UInt32 i = 0; i < count; ++i) {
        Property path, dir, size, time, encrypted;
        archive->GetProperty(i, kpidPath, &path);
        archive->GetProperty(i, kpidIsDir, &dir);
        archive->GetProperty(i, kpidSize, &size);
        archive->GetProperty(i, kpidEncrypted, &encrypted);
        result.encrypted |= encrypted.yes();
        if (!dir.yes()) result.unpacked += size.number();
        wstring value = path.text();
        if (value.empty() && count == 1)
            value = (location.nested ? fs::path(location.nested->name) : location.disk).stem().wstring();
        std::replace(value.begin(), value.end(), L'/', L'\\');
        if (!value.starts_with(prefix)) continue;
        if (location.flat) {
            if (value.ends_with(L'\\')) value.pop_back();
            fs::path path(value);
            auto name = path.filename().wstring();
            if (name.empty() || name == L"." || name == L".." || path == location.inner) continue;
            archive->GetProperty(i, kpidMTime, &time);
            result.entries.push_back({std::move(name), std::move(path), dir.yes(), size.number(),
                time.vt == VT_FILETIME ? time.filetime : FILETIME{}, encrypted.yes(), i});
            continue;
        }
        auto rest = value.substr(prefix.size());
        auto slash = rest.find(L'\\');
        auto name = rest.substr(0, slash);
        if (name.empty() || name == L"." || name == L".." || name.find_first_of(L":\r\n") != wstring::npos ||
            name.find(L'\0') != wstring::npos) continue;
        bool folder = dir.yes() || slash != wstring::npos;
        if (folder) {
            auto [it, inserted] = folders.emplace(name, result.entries.size());
            if (inserted) result.entries.push_back({name, location.inner / name, true});
            auto& entry = result.entries[it->second];
            if (!dir.yes()) entry.size += size.number();
            if (slash != wstring::npos) continue;
        }
        archive->GetProperty(i, kpidMTime, &time);
        FILETIME stamp = time.vt == VT_FILETIME ? time.filetime : FILETIME{};
        if (folder) result.entries[folders.at(name)].modified = stamp;
        else result.entries.push_back({name, location.inner / name, false, size.number(), stamp, encrypted.yes(), i});
    }
    archive->Close();
}

namespace {
class NestedOutput : public ISequentialOutStream {
    std::atomic<ULONG> refs{1};
    HANDLE file;
    uint64_t written = 0;
    uint64_t limit;
public:
    explicit NestedOutput(fs::path const& path, uint64_t maximum)
        : file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr)),
          limit(maximum) {}
    ~NestedOutput() { if (valid()) CloseHandle(file); }
    bool valid() const { return file != INVALID_HANDLE_VALUE; }
    STDMETHODIMP QueryInterface(REFIID id, void** result) noexcept override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (id != IID_IUnknown && id != IID_ISequentialOutStream) return E_NOINTERFACE;
        *result = static_cast<ISequentialOutStream*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto left = --refs;
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP Write(const void* data, UInt32 size, UInt32* processed) noexcept override {
        if (processed) *processed = 0;
        if (size > limit - written) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        DWORD count = 0;
        if (!WriteFile(file, data, size, &count, nullptr)) return HRESULT_FROM_WIN32(GetLastError());
        written += count;
        if (processed) *processed = count;
        return S_OK;
    }
};

class EntryExtract : public IArchiveExtractCallback, public ICryptoGetTextPassword {
    std::atomic<ULONG> refs{1};
    ComPtr<ISequentialOutStream> output;
    OpenCallback password;
    UInt32 target;
public:
    Int32 result = -1;
    bool failed = false;
    std::function<HRESULT(UInt32, ISequentialOutStream**)> batch;
    EntryExtract(ISequentialOutStream* stream, ArchiveSecret const* secret, UInt32 index)
        : output(stream), password(secret), target(index) {}
    bool passwordRequested() const { return password.asked; }
    STDMETHODIMP QueryInterface(REFIID id, void** result) noexcept override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (id == IID_IUnknown || id == IID_IProgress || id == IID_IArchiveExtractCallback)
            *result = static_cast<IArchiveExtractCallback*>(this);
        else if (id == IID_ICryptoGetTextPassword)
            *result = static_cast<ICryptoGetTextPassword*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto left = --refs;
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP SetTotal(UInt64) noexcept override { return S_OK; }
    STDMETHODIMP SetCompleted(const UInt64*) noexcept override { return S_OK; }
    STDMETHODIMP GetStream(UInt32 index, ISequentialOutStream** stream, Int32 mode) noexcept override {
        if (!stream) return E_POINTER;
        *stream = nullptr;
        if (batch && mode == NArchive::NExtract::NAskMode::kExtract) {
            try { return batch(index, stream); } catch (...) { return E_FAIL; }
        }
        if (index == target && mode == NArchive::NExtract::NAskMode::kExtract) {
            *stream = output.Get();
            output->AddRef();
        }
        return S_OK;
    }
    STDMETHODIMP PrepareOperation(Int32) noexcept override { return S_OK; }
    STDMETHODIMP SetOperationResult(Int32 value) noexcept override {
        result = value;
        failed |= value != NArchive::NExtract::NOperationResult::kOK;
        return S_OK;
    }
    STDMETHODIMP CryptoGetTextPassword(BSTR* value) noexcept override { return password.CryptoGetTextPassword(value); }
};

bool confirmEntry(IInArchive* archive, Location const& parent, Entry const& entry) {
    const auto index = entry.archiveIndex;
    UInt32 count = 0;
    Property path, directory;
    if (archive->GetNumberOfItems(&count) != S_OK || index >= count ||
        archive->GetProperty(index, kpidPath, &path) != S_OK ||
        archive->GetProperty(index, kpidIsDir, &directory) != S_OK || directory.yes()) return false;
    auto archivedPath = path.text();
    if (archivedPath.empty() && count == 1)
        archivedPath = (parent.nested ? fs::path(parent.nested->name) : parent.disk).stem().wstring();
    std::replace(archivedPath.begin(), archivedPath.end(), L'/', L'\\');
    return archivedPath == entry.path.wstring();
}

class PreviewOutput : public ISequentialOutStream {
    std::atomic<ULONG> refs{1};
    size_t used = 0;
public:
    std::vector<unsigned char> bytes;
    bool truncated = false;
    explicit PreviewOutput(uint32_t limit, uint64_t size) {
        bytes.reserve(static_cast<size_t>(std::min<uint64_t>(limit, size)));
        capacity = limit;
    }
private:
    size_t capacity = 0;
public:
    STDMETHODIMP QueryInterface(REFIID id, void** result) noexcept override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (id != IID_IUnknown && id != IID_ISequentialOutStream) return E_NOINTERFACE;
        *result = static_cast<ISequentialOutStream*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto left = --refs;
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP Write(const void* data, UInt32 size, UInt32* processed) noexcept override {
        const auto count = std::min<size_t>(size, capacity - used);
        try {
            if (count) {
                auto first = static_cast<unsigned char const*>(data);
                bytes.insert(bytes.end(), first, first + count);
            }
        } catch (...) { return E_OUTOFMEMORY; }
        used += count;
        if (processed) *processed = static_cast<UInt32>(count);
        truncated = truncated || count < size;
        return truncated ? E_ABORT : S_OK;
    }
    std::vector<unsigned char> take() {
        return std::move(bytes);
    }
};
}

NestedArchive::~NestedArchive() {
    if (!file.empty()) DeleteFileW(file.c_str());
    if (!directory.empty()) RemoveDirectoryW(directory.c_str());
}

NestedResult openNested(Location const& parent, Entry const& entry, bool detectType) {
    try {
        if (entry.folder || entry.archiveIndex == UINT32_MAX || (!detectType && !isArchive(entry.path)))
            return {{}, false, L"This entry is not a supported nested archive."};
        Listing listing;
        auto archive = openArchive(parent, listing);
        if (!archive) return {{}, listing.needsPassword, listing.error};

        const auto index = entry.archiveIndex;
        if (!confirmEntry(archive.Get(), parent, entry))
            return {{}, false, L"The archive changed. Refresh its contents and try again."};

        wchar_t temporary[32768];
        const auto length = GetTempPathW(ARRAYSIZE(temporary), temporary);
        GUID id{};
        wchar_t token[40]{};
        if (!length || length >= ARRAYSIZE(temporary) || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, token, ARRAYSIZE(token)))
            return {{}, false, L"Could not choose a temporary folder for the nested archive."};
        ULARGE_INTEGER freeSpace{};
        if (!GetDiskFreeSpaceExW(temporary, &freeSpace, nullptr, nullptr) || entry.size > freeSpace.QuadPart)
            return {{}, false, L"There is not enough temporary disk space to open the nested archive."};
        const auto staging = fs::path(temporary) / (L"QuinZip-" + wstring(token));
        auto nested = std::make_shared<NestedArchive>();
        if (!CreateDirectoryW(staging.c_str(), nullptr))
            return {{}, false, L"Could not create a temporary folder for the nested archive."};
        nested->directory = staging;
        auto suffix = extension(entry.path);
        nested->file = staging / (suffix.empty() ? L"Archive" : L"Archive." + suffix);
        nested->name = entry.name;
        nested->parent = parent;
        nested->parentEntry = entry;
        ComPtr<NestedOutput> output;
        output.Attach(new NestedOutput(nested->file, entry.size ? entry.size : freeSpace.QuadPart));
        if (!output->valid()) return {{}, false, L"Could not write the temporary nested archive."};

        ComPtr<EntryExtract> callback;
        callback.Attach(new EntryExtract(output.Get(), parent.secret.get(), index));
        const auto hr = archive->Extract(&index, 1, false, callback.Get());
        const bool ok = hr == S_OK && callback->result == NArchive::NExtract::NOperationResult::kOK;
        const bool asked = callback->passwordRequested();
        archive->Close();
        if (!ok) return {{}, asked, asked ? L"The nested archive could not be decrypted." : L"Could not read the nested archive."};
        return {std::move(nested), false, {}};
    } catch (std::exception const&) {
        return {{}, false, L"Could not open the nested archive."};
    }
}

PreviewData readPreview(Location const& location, Entry const& entry, uint32_t limit) {
    try {
        if (entry.folder)
            return {{}, false, false, L"Select a file to preview it."};
        if (!location.archive) {
            ComPtr<Input> input;
            input.Attach(new Input(entry.path));
            if (!input->valid()) return {{}, false, false, L"Could not read this file."};
            std::vector<unsigned char> data(static_cast<size_t>(limit) + 1);
            size_t offset = 0;
            while (offset < data.size()) {
                UInt32 got = 0;
                if (FAILED(input->Read(data.data() + offset, static_cast<UInt32>(data.size() - offset), &got)))
                    return {{}, false, false, L"Could not read this file."};
                if (!got) break;
                offset += got;
            }
            data.resize(std::min<size_t>(offset, limit));
            return {std::move(data), offset > limit, false, {}};
        }
        if (entry.archiveIndex == UINT32_MAX)
            return {{}, false, false, L"Select a file inside the archive to preview it."};
        Listing listing;
        auto archive = openArchive(location, listing);
        if (!archive) return {{}, false, listing.needsPassword, listing.error};
        if (!confirmEntry(archive.Get(), location, entry))
            return {{}, false, false, L"The archive changed. Refresh its contents and try again."};
        ComPtr<PreviewOutput> output;
        output.Attach(new PreviewOutput(limit, entry.size));
        ComPtr<EntryExtract> callback;
        callback.Attach(new EntryExtract(output.Get(), location.secret.get(), entry.archiveIndex));
        const auto hr = archive->Extract(&entry.archiveIndex, 1, false, callback.Get());
        archive->Close();
        const bool complete = hr == S_OK && callback->result == NArchive::NExtract::NOperationResult::kOK;
        if (complete || output->truncated) return {output->take(), output->truncated, false, {}};
        const bool needsPassword = callback->passwordRequested() ||
            callback->result == NArchive::NExtract::NOperationResult::kWrongPassword;
        return {{}, false, needsPassword, needsPassword ? L"The file could not be decrypted with that password." :
            L"The archive engine could not read this file. The entry may be damaged or use an unsupported method."};
    } catch (std::exception const&) {
        return {{}, false, false, L"QuinZip could not read the selected entry."};
    }
}

namespace {
bool safeDropPath(fs::path const& path) {
    if (path.empty() || path.has_root_path() || path.native().size() >= MAX_PATH) return false;
    for (auto const& part : path) {
        auto name = part.wstring();
        if (name.empty() || name == L"." || name == L".." || name.back() == L' ' || name.back() == L'.' ||
            name.find_first_of(L":*?\"<>|") != wstring::npos ||
            std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; })) return false;
        auto base = name.substr(0, name.find(L'.'));
        while (!base.empty() && base.back() == L' ') base.pop_back();
        CharUpperBuffW(base.data(), static_cast<DWORD>(base.size()));
        if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL" ||
            base == L"CONIN$" || base == L"CONOUT$") return false;
        if (base.size() == 4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
            (base.back() >= L'0' && base.back() <= L'9' ||
             base.back() == L'\u00b9' || base.back() == L'\u00b2' || base.back() == L'\u00b3')) return false;
    }
    return true;
}

struct WindowsNameOrder {
    bool operator()(wstring const& a, wstring const& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};
}

bool validFileName(wstring const& name) {
    const fs::path path(name);
    return path.filename() == path && safeDropPath(path);
}

fs::path archiveRelative(Location const& source, fs::path const& path) {
    return source.inner.empty() ? path : path.lexically_relative(source.inner);
}

DragPlan planArchiveDrag(Location const& location, std::vector<Entry> const& selection) {
    DragPlan plan;
    plan.source = location;
    try {
        std::map<wstring, Entry const*> selected;
        for (auto const& item : selection) {
            auto relative = archiveRelative(location, item.path);
            if (!safeDropPath(relative)) {
                plan.error = L"One of the selected names is unsafe for a Windows folder.";
                return plan;
            }
            selected.emplace(relative.wstring(), &item);
        }
        Listing listing;
        auto archive = openArchive(location, listing);
        if (!archive) {
            plan.error = listing.error;
            plan.needsPassword = listing.needsPassword;
            return plan;
        }
        UInt32 count = 0;
        if (archive->GetNumberOfItems(&count) != S_OK) {
            plan.error = L"Could not read the archive selection.";
            return plan;
        }
        const auto prefix = location.inner.empty() ? wstring{} : location.inner.wstring() + L"\\";
        std::map<wstring, DragEntry, WindowsNameOrder> entries;
        std::map<wstring, bool> matched;
        auto directory = [&](fs::path const& path, FILETIME modified = {}) {
            const auto key = path.wstring();
            auto [item, inserted] = entries.try_emplace(key, DragEntry{path, UINT32_MAX, 0, modified, true});
            return inserted || (item->second.directory && item->first == key);
        };
        for (UInt32 index = 0; index < count; ++index) {
            Property path;
            if (FAILED(archive->GetProperty(index, kpidPath, &path))) continue;
            auto value = path.text();
            if (value.empty() && count == 1)
                value = (location.nested ? fs::path(location.nested->name) : location.disk).stem().wstring();
            std::replace(value.begin(), value.end(), L'/', L'\\');
            if (!value.starts_with(prefix)) continue;
            value.erase(0, prefix.size());
            if (value.ends_with(L'\\')) value.pop_back();
            fs::path relative(value);
            if (relative.has_root_path()) continue;
            bool chosen = false;
            for (auto path = relative; !path.empty(); path = path.parent_path()) {
                auto item = selected.find(path.native());
                if (item == selected.end() || (!item->second->folder && index != item->second->archiveIndex)) continue;
                matched[item->first] = true;
                chosen = true;
            }
            if (!chosen) continue;
            if (!safeDropPath(relative)) {
                plan.error = L"The selection includes a path Windows cannot safely create.";
                return plan;
            }
            Property dir, size, time, encrypted, symlink, hardlink, attrib, posix, alternate;
            archive->GetProperty(index, kpidIsDir, &dir);
            archive->GetProperty(index, kpidSize, &size);
            archive->GetProperty(index, kpidMTime, &time);
            archive->GetProperty(index, kpidEncrypted, &encrypted);
            archive->GetProperty(index, kpidSymLink, &symlink);
            archive->GetProperty(index, kpidHardLink, &hardlink);
            archive->GetProperty(index, kpidAttrib, &attrib);
            archive->GetProperty(index, kpidPosixAttrib, &posix);
            archive->GetProperty(index, kpidIsAltStream, &alternate);
            if (!symlink.text().empty() || !hardlink.text().empty() || (attrib.number() & FILE_ATTRIBUTE_REPARSE_POINT) ||
                (posix.number() & 0170000) == 0120000 || alternate.yes()) {
                plan.error = L"The selection includes a link or alternate stream. Use Extract for this selection.";
                return plan;
            }
            plan.needsPassword |= encrypted.yes() && !location.secret;
            auto stamp = time.vt == VT_FILETIME ? time.filetime : FILETIME{};
            bool valid = true;
            for (auto parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path())
                valid &= directory(parent);
            if (dir.yes()) valid &= directory(relative, stamp);
            else {
                const bool sizeKnown = size.vt == VT_UI8 || size.vt == VT_UI4;
                valid &= entries.try_emplace(value, DragEntry{relative, index, size.number(), stamp, false, sizeKnown}).second;
            }
            if (!valid) {
                plan.error = L"The selection contains names that would conflict in Windows.";
                return plan;
            }
            if (entries.size() > 50000) {
                plan.error = L"This selection is too large for drag and drop. Use Extract.";
                return plan;
            }
        }
        archive->Close();
        if (entries.empty() || matched.size() != selected.size()) {
            plan.error = L"The selection changed. Refresh the archive and drag again.";
            return plan;
        }
        for (auto& [name, entry] : entries) plan.entries.push_back(std::move(entry));
    } catch (...) { plan.error = L"Could not prepare the archive selection."; }
    return plan;
}

bool extractDragFiles(DragPlan const& plan, fs::path const& staging, wstring& error) {
    try {
        Listing listing;
        auto archive = openArchive(plan.source, listing);
        if (!archive) { error = listing.error; return false; }
        std::map<UInt32, DragEntry const*> files;
        for (auto const& entry : plan.entries) {
            if (entry.directory) {
                fs::create_directories(staging / entry.relative);
                continue;
            }
            Entry expected{entry.relative.filename().wstring(), plan.source.inner / entry.relative, false,
                entry.size, entry.modified, false, entry.archiveIndex};
            if (!confirmEntry(archive.Get(), plan.source, expected)) {
                error = L"The archive changed during the drag.";
                return false;
            }
            files.emplace(entry.archiveIndex, &entry);
        }
        std::vector<UInt32> indexes;
        for (auto const& [index, entry] : files) indexes.push_back(index);
        ComPtr<EntryExtract> callback;
        callback.Attach(new EntryExtract(nullptr, plan.source.secret.get(), UINT32_MAX));
        callback->batch = [&](UInt32 index, ISequentialOutStream** stream) -> HRESULT {
            auto found = files.find(index);
            if (found == files.end()) return S_OK;
            const auto entry = found->second;
            auto output = new NestedOutput(staging / entry->relative, entry->sizeKnown ? entry->size : UINT64_MAX);
            if (!output->valid()) { output->Release(); return E_FAIL; }
            *stream = output;
            return S_OK;
        };
        const auto hr = indexes.empty() ? S_OK
            : archive->Extract(indexes.data(), static_cast<UInt32>(indexes.size()), false, callback.Get());
        archive->Close();
        if (hr != S_OK || callback->failed) {
            error = callback->passwordRequested() ? L"The archive password was missing or incorrect."
                : L"The selected files could not be extracted for the drop.";
            return false;
        }
        for (auto const& [index, entry] : files) {
            std::error_code ec;
            const auto actual = fs::file_size(staging / entry->relative, ec);
            if (ec || (entry->sizeKnown && actual != entry->size)) {
                error = L"One of the selected files was incomplete.";
                return false;
            }
        }
        // Directory timestamps must be written after their children.
        for (auto it = plan.entries.rbegin(); it != plan.entries.rend(); ++it) {
            if (!it->modified.dwHighDateTime && !it->modified.dwLowDateTime) continue;
            const auto file = CreateFileW((staging / it->relative).c_str(), FILE_WRITE_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                it->directory ? FILE_FLAG_BACKUP_SEMANTICS : 0, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                SetFileTime(file, nullptr, nullptr, &it->modified);
                CloseHandle(file);
            }
        }
        return true;
    } catch (...) {
        error = L"Could not prepare the dropped files.";
        return false;
    }
}

namespace {
class ZipCommentUpdate final : public IArchiveUpdateCallback {
    std::atomic<ULONG> references{1};
    IInArchive* archive;
    UInt32 changed;
    wstring comment;
public:
    ZipCommentUpdate(IInArchive* source, UInt32 index, wstring value)
        : archive(source), changed(index), comment(std::move(value)) {}
    STDMETHODIMP QueryInterface(REFIID id, void** out) noexcept override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_IArchiveUpdateCallback || id == IID_IProgress)
            *out = static_cast<IArchiveUpdateCallback*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() noexcept override { return ++references; }
    STDMETHODIMP_(ULONG) Release() noexcept override {
        auto remaining = --references;
        if (!remaining) delete this;
        return remaining;
    }
    STDMETHODIMP SetTotal(UInt64) noexcept override { return S_OK; }
    STDMETHODIMP SetCompleted(const UInt64*) noexcept override { return S_OK; }
    STDMETHODIMP GetUpdateItemInfo(UInt32 index, Int32* newData, Int32* newProps, UInt32* original) noexcept override {
        *newData = 0;
        *newProps = index == changed;
        *original = index;
        return S_OK;
    }
    STDMETHODIMP GetProperty(UInt32 index, PROPID prop, PROPVARIANT* value) noexcept override {
        if (index == changed && prop == kpidComment) {
            PropVariantInit(value);
            value->vt = VT_BSTR;
            value->bstrVal = SysAllocStringLen(comment.data(), static_cast<UINT>(comment.size()));
            return value->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        return archive->GetProperty(index, prop, value);
    }
    STDMETHODIMP GetStream(UInt32, ISequentialInStream** stream) noexcept override {
        *stream = nullptr;
        return S_FALSE;
    }
    STDMETHODIMP SetOperationResult(Int32 result) noexcept override {
        return result == NArchive::NUpdate::NOperationResult::kOK ? S_OK : E_FAIL;
    }
};

class ArchiveOutput final : public IOutStream {
    std::atomic<ULONG> references{1};
    HANDLE file;
public:
    explicit ArchiveOutput(fs::path const& path) : file(CreateFileW(path.c_str(), GENERIC_WRITE | GENERIC_READ, 0,
        nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~ArchiveOutput() { if (valid()) CloseHandle(file); }
    bool valid() const { return file != INVALID_HANDLE_VALUE; }
    STDMETHODIMP QueryInterface(REFIID id, void** out) noexcept override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_IOutStream || id == IID_ISequentialOutStream)
            *out = static_cast<IOutStream*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() noexcept override { return ++references; }
    STDMETHODIMP_(ULONG) Release() noexcept override {
        auto remaining = --references;
        if (!remaining) delete this;
        return remaining;
    }
    STDMETHODIMP Write(const void* data, UInt32 size, UInt32* processed) noexcept override {
        DWORD count = 0;
        const auto ok = WriteFile(file, data, size, &count, nullptr);
        if (processed) *processed = count;
        return ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    STDMETHODIMP Seek(Int64 offset, UInt32 origin, UInt64* position) noexcept override {
        LARGE_INTEGER distance{}, result{};
        distance.QuadPart = offset;
        if (!SetFilePointerEx(file, distance, &result, origin)) return HRESULT_FROM_WIN32(GetLastError());
        if (position) *position = result.QuadPart;
        return S_OK;
    }
    STDMETHODIMP SetSize(UInt64 size) noexcept override {
        FILE_END_OF_FILE_INFO end{};
        end.EndOfFile.QuadPart = size;
        return SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof(end)) ? S_OK
            : HRESULT_FROM_WIN32(GetLastError());
    }
};

wstring propertyValue(Property const& property) {
    switch (property.vt) {
    case VT_BSTR: return property.text();
    case VT_UI8:
    case VT_UI4: return std::to_wstring(property.number());
    case VT_BOOL: return property.yes() ? L"Yes" : L"No";
    case VT_FILETIME: {
        SYSTEMTIME date{};
        if (!FileTimeToSystemTime(&property.filetime, &date)) return {};
        wchar_t value[48]{};
        swprintf_s(value, L"%04u-%02u-%02u %02u:%02u:%02u UTC",
            date.wYear, date.wMonth, date.wDay, date.wHour, date.wMinute, date.wSecond);
        return value;
    }
    default: return {};
    }
}
}

wstring zipEntryComment(Location const& location, Entry const& entry) {
    Listing status;
    auto archive = openArchive(location, status);
    if (!archive || !confirmEntry(archive.Get(), location, entry)) return {};
    Property value;
    archive->GetProperty(entry.archiveIndex, kpidComment, &value);
    return value.text();
}

wstring archiveProperties(Location const& location, Entry const* entry) {
    Listing status;
    auto archive = openArchive(location, status);
    if (!archive) return status.error;
    if (entry && !confirmEntry(archive.Get(), location, *entry)) return {};
    static constexpr std::pair<PROPID, const wchar_t*> fields[]{
        {kpidPath, L"Path"}, {kpidSize, L"Size in bytes"}, {kpidPackSize, L"Packed bytes"},
        {kpidMethod, L"Method"}, {kpidCRC, L"CRC"}, {kpidBlock, L"Block"}, {kpidEncrypted, L"Encrypted"},
        {kpidCTime, L"Created"}, {kpidMTime, L"Modified"}, {kpidATime, L"Accessed"}, {kpidComment, L"Comment"},
        {kpidSolid, L"Solid"}, {kpidOffset, L"Offset"}, {kpidHeadersSize, L"Header bytes"},
        {kpidPhySize, L"Physical bytes"}, {kpidUser, L"Owner"}, {kpidGroup, L"Group"}
    };
    wstring output;
    if (!entry) output = L"Format: " + status.format + L"\n";
    for (auto const& [id, name] : fields) {
        Property value;
        const auto hr = entry ? archive->GetProperty(entry->archiveIndex, id, &value) : archive->GetArchiveProperty(id, &value);
        if (FAILED(hr) || value.vt == VT_EMPTY) continue;
        auto formatted = propertyValue(value);
        if (id == kpidCRC && value.vt == VT_UI4) {
            wchar_t hex[12]{};
            swprintf_s(hex, L"%08X", value.ulVal);
            formatted = hex;
        }
        if (!formatted.empty()) output += wstring(name) + L": " + formatted + L"\n";
    }
    return output;
}

CommandResult replaceZipEntryComment(Location const& location, Entry const& entry, wstring const& comment) {
    auto error = CommandResult{ERROR_WRITE_FAULT, L"Could not update the ZIP comment."};
    try {
        if (comment.size() > 16383) return {ERROR_INVALID_DATA, L"The ZIP comment is too long."};
        std::error_code ec;
        const auto timestamp = fs::last_write_time(location.disk, ec);
        if (ec) return error;
        Listing status;
        auto archive = openArchive(location, status);
        if (!archive || status.format != L"zip" || !confirmEntry(archive.Get(), location, entry))
            return {ERROR_INVALID_DATA, L"The selected ZIP entry is unavailable or changed."};
        ComPtr<IOutArchive> updater;
        if (FAILED(archive->QueryInterface(IID_IOutArchive, reinterpret_cast<void**>(updater.GetAddressOf())))) return error;
        UInt32 count = 0;
        if (FAILED(archive->GetNumberOfItems(&count))) return error;
        GUID token{};
        wchar_t key[40]{};
        if (FAILED(CoCreateGuid(&token)) || !StringFromGUID2(token, key, ARRAYSIZE(key))) return error;
        const auto temp = location.disk.parent_path() / (L"QuinZip-" + wstring(key) + L".tmp");
        struct Cleanup {
            fs::path path;
            ~Cleanup() { if (!path.empty()) DeleteFileW(path.c_str()); }
        } cleanup;
        ComPtr<ArchiveOutput> output;
        output.Attach(new ArchiveOutput(temp));
        if (!output->valid()) return error;
        cleanup.path = temp;
        ComPtr<ZipCommentUpdate> callback;
        callback.Attach(new ZipCommentUpdate(archive.Get(), entry.archiveIndex, comment));
        const auto result = updater->UpdateItems(output.Get(), count, callback.Get());
        output.Reset();
        updater.Reset();
        archive->Close();
        archive.Reset();
        if (result != S_OK || fs::last_write_time(location.disk, ec) != timestamp || ec) return error;
        if (!ReplaceFileW(location.disk.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr)) return error;
        return {0, L"ZIP entry comment updated."};
    } catch (...) { return error; }
}
Listing read(Location const& location) {
    Listing result;
    try {
        if (location.archive) {
            readArchive(location, result);
            return result;
        }
        if (location.flat) {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(location.disk, fs::directory_options::skip_permission_denied, ec), end;
                it != end && !ec; it.increment(ec)) {
                WIN32_FILE_ATTRIBUTE_DATA data{};
                const auto& path = it->path();
                if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) continue;
                const auto attrs = data.dwFileAttributes;
                const bool skip = !location.showHidden && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
                if (skip || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) it.disable_recursion_pending();
                if (skip) continue;
                result.entries.push_back({path.filename().wstring(), path, (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0,
                    (uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow, data.ftLastWriteTime});
            }
            if (ec) result.error = L"Some folders could not be listed.";
            return result;
        }
        WIN32_FIND_DATAW data{};
        HANDLE search = FindFirstFileExW((location.disk / L"*").c_str(), FindExInfoBasic, &data,
            FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (search == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND) result.error = L"Folder unavailable. Check the path and access permissions.";
            return result;
        }
        struct Search { HANDLE h; ~Search() { FindClose(h); } } guard{search};
        do {
            if (!location.showHidden && (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
            wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            bool dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            result.entries.push_back({name, location.disk / name, dir,
                (uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow, data.ftLastWriteTime});
        } while (FindNextFileW(search, &data));
    } catch (std::exception const&) {
        result.error = L"Unable to finish reading this location.";
    }
    return result;
}

namespace {
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
    HANDLE release() { return std::exchange(value, nullptr); }
};

struct ProcessAttributes {
    LPPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
    ~ProcessAttributes() { if (value) DeleteProcThreadAttributeList(value); }
};
}

CommandResult runCli(std::vector<wstring> const& args, fs::path const& folder, HANDLE cancel) {
    const auto exe = bin() / L"QuinZipCLI.exe";
    wstring command = L"\"" + exe.wstring() + L"\" -sccUTF-8 -bsp0";
    for (auto const& arg : args) {
        if (arg.find(L'"') != wstring::npos) return {ERROR_INVALID_PARAMETER, L"An argument contains a quotation mark."};
        command += L" \"" + arg;
        for (auto it = arg.rbegin(); it != arg.rend() && *it == L'\\'; ++it) command += L'\\';
        command += L'"';
    }
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle outputRead, outputWrite;
    if (!CreatePipe(&outputRead.value, &outputWrite.value, &security, 0)
        || !SetHandleInformation(outputRead.value, HANDLE_FLAG_INHERIT, 0)) return {};
    Handle input;
    input.value = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, 0, nullptr);
    if (input.value == INVALID_HANDLE_VALUE) { input.value = nullptr; return {}; }

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size) return {};
    std::vector<BYTE> storage(size);
    ProcessAttributes attributes;
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return {};
    attributes.value = list;
    HANDLE inherited[] = {input.value, outputWrite.value};
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited, sizeof(inherited), nullptr, nullptr)) return {};

    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof(info);
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = input.value;
    info.StartupInfo.hStdOutput = info.StartupInfo.hStdError = outputWrite.value;
    info.lpAttributeList = list;
    PROCESS_INFORMATION created{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
        folder.empty() ? nullptr : folder.c_str(), &info.StartupInfo, &created))
        return {GetLastError(), L"Could not start the archive command."};
    CloseHandle(created.hThread);
    Handle process{created.hProcess};
    CloseHandle(outputWrite.release());

    std::string output;
    constexpr size_t maxOutput = 4 << 20;
    char buffer[8192];
    for (;;) {
        if (cancel && WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) {
            TerminateProcess(process.value, 255);
            WaitForSingleObject(process.value, INFINITE);
            return {255, L"Operation canceled."};
        }
        DWORD available = 0;
        if (!PeekNamedPipe(outputRead.value, nullptr, 0, nullptr, &available, nullptr)) break;
        if (available) {
            DWORD count = 0;
            if (!ReadFile(outputRead.value, buffer, std::min<DWORD>(available, sizeof(buffer)), &count, nullptr)) break;
            output.append(buffer, std::min<size_t>(count, maxOutput - output.size()));
        } else if (WaitForSingleObject(process.value, 50) == WAIT_OBJECT_0) {
            if (!PeekNamedPipe(outputRead.value, nullptr, 0, nullptr, &available, nullptr) || !available) break;
        }
    }
    WaitForSingleObject(process.value, INFINITE);
    CommandResult result;
    GetExitCodeProcess(process.value, &result.code);
    if (!output.empty()) {
        auto length = MultiByteToWideChar(CP_UTF8, 0, output.data(), static_cast<int>(output.size()), nullptr, 0);
        result.output.resize(length);
        MultiByteToWideChar(CP_UTF8, 0, output.data(), static_cast<int>(output.size()), result.output.data(), length);
    }
    return result;
}

ArchiveProcess::~ArchiveProcess() {
    if (messages) CloseHandle(messages);
    if (commands) CloseHandle(commands);
    if (cancelEvent) CloseHandle(cancelEvent);
    if (process) CloseHandle(process);
}

bool ArchiveProcess::start(std::vector<wstring> const& args, fs::path const& workingDir) {
    auto exe = bin() / L"QuinZipEngine.exe";
    wstring cmd = L"\"" + exe.wstring() + L"\" " + QuinZipBridge::Switch;
    for (auto const& arg : args) {
        if (arg.find(L'"') != wstring::npos) return false;
        cmd += L" \"" + arg;
        for (auto it = arg.rbegin(); it != arg.rend() && *it == L'\\'; ++it) cmd += L'\\';
        cmd += L'"';
    }
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle outputRead, outputWrite, inputRead, inputWrite, event;
    if (!CreatePipe(&outputRead.value, &outputWrite.value, &security, 0)
        || !CreatePipe(&inputRead.value, &inputWrite.value, &security, 0)
        || !SetHandleInformation(outputRead.value, HANDLE_FLAG_INHERIT, 0)
        || !SetHandleInformation(inputWrite.value, HANDLE_FLAG_INHERIT, 0))
        return false;
    event.value = CreateEventW(&security, TRUE, FALSE, nullptr);
    if (!event.value) return false;

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size) return false;
    std::vector<BYTE> storage(size);
    ProcessAttributes attributes;
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return false;
    attributes.value = list;
    HANDLE inherited[] = {inputRead.value, outputWrite.value, event.value};
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited, sizeof(inherited), nullptr, nullptr)) return false;

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = inputRead.value;
    si.StartupInfo.hStdOutput = outputWrite.value;
    si.StartupInfo.hStdError = event.value;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
        workingDir.empty() ? nullptr : workingDir.c_str(), &si.StartupInfo, &pi)) return false;
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    messages = outputRead.release();
    commands = inputWrite.release();
    cancelEvent = event.release();
    return true;
}

bool ArchiveProcess::next(QuinZipBridge::Packet& packet, wstring& text) {
    wchar_t buffer[QuinZipBridge::MaxText];
    if (!QuinZipBridge::Receive(messages, packet, buffer)) return false;
    text.assign(buffer, packet.length);
    return true;
}

bool ArchiveProcess::reply(QuinZipBridge::Answer answer, wstring const& text) {
    return QuinZipBridge::Send(commands, QuinZipBridge::Reply, text.c_str(), answer);
}

void ArchiveProcess::cancel() {
    if (cancelEvent) SetEvent(cancelEvent);
}

DWORD ArchiveProcess::wait() {
    if (!process) return ERROR_FILE_NOT_FOUND;
    WaitForSingleObject(process, INFINITE);
    DWORD code = 2;
    GetExitCodeProcess(process, &code);
    return code;
}
}
