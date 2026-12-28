#pragma once
#include <windows.h>
#include <filesystem>
#include <memory>
#include <vector>
#include <string>
#include "../CPP/7zip/UI/Common/QuinZipBridge.h"

namespace qz {
namespace fs = std::filesystem;
using std::wstring;

struct Entry {
    wstring name;
    fs::path path;  // relative to the archive when browsing inside one
    bool folder = false;
    uint64_t size = 0;
    FILETIME modified{};
    bool encrypted = false;
    uint32_t archiveIndex = UINT32_MAX;
    bool parent = false;
    wstring checksum;
};

struct ArchiveSecret {
    wstring value;
    explicit ArchiveSecret(wstring password) : value(std::move(password)) {}
    ~ArchiveSecret() { if (!value.empty()) SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t)); }
    ArchiveSecret(ArchiveSecret const&) = delete;
    ArchiveSecret& operator=(ArchiveSecret const&) = delete;
};

struct NestedArchive;
enum class ArchiveOpenMode { automatic, container, scan };

struct Location {
    fs::path disk;
    bool archive = false;
    fs::path inner;
    std::shared_ptr<ArchiveSecret> secret;
    std::shared_ptr<NestedArchive> nested;
    ArchiveOpenMode openMode = ArchiveOpenMode::automatic;
    bool showHidden = false;
    bool flat = false;
    bool operator==(Location const&) const = default;
};

struct NestedArchive {
    fs::path directory;
    fs::path file;
    wstring name;
    Location parent;
    Entry parentEntry;
    ~NestedArchive();
};

struct Listing {
    std::vector<Entry> entries;
    wstring error;
    wstring format;
    uint64_t unpacked = 0;
    uint64_t packed = 0;
    bool encrypted = false;
    bool needsPassword = false;
    bool headerEncrypted = false;
};

struct ArchiveFormat {
    wstring name;
    wstring extension;
};

struct CommandResult {
    DWORD code = ERROR_GEN_FAILURE;
    wstring output;
};

struct NestedResult {
    std::shared_ptr<NestedArchive> archive;
    bool needsPassword = false;
    wstring error;
};

struct PreviewData {
    std::vector<unsigned char> bytes;
    bool truncated = false;
    bool needsPassword = false;
    wstring error;
};

fs::path bin();
bool isArchive(fs::path const&);
std::vector<ArchiveFormat> writableFormats();
bool validFileName(wstring const&);
fs::path archiveRelative(Location const&, fs::path const&);
CommandResult runCli(std::vector<wstring> const&, fs::path const& folder = {}, HANDLE cancel = nullptr);
wstring zipEntryComment(Location const&, Entry const&);
CommandResult replaceZipEntryComment(Location const&, Entry const&, wstring const&);
wstring archiveProperties(Location const&, Entry const*);
Listing read(Location const&);
NestedResult openNested(Location const&, Entry const&, bool detectType = false);
constexpr uint32_t textPreviewLimit = 2 * 1024 * 1024;
PreviewData readPreview(Location const&, Entry const&, uint32_t limit = textPreviewLimit);
struct DragEntry {
    fs::path relative;
    uint32_t archiveIndex = UINT32_MAX;
    uint64_t size = 0;
    FILETIME modified{};
    bool directory = false;
    bool sizeKnown = false;
};
struct DragPlan {
    Location source;
    std::vector<DragEntry> entries;
    bool needsPassword = false;
    wstring error;
};
DragPlan planArchiveDrag(Location const&, std::vector<Entry> const&);
bool extractDragFiles(DragPlan const&, fs::path const& staging, wstring& error);
class ArchiveProcess {
    HANDLE process = nullptr;
    HANDLE messages = nullptr;
    HANDLE commands = nullptr;
    HANDLE cancelEvent = nullptr;
public:
    ArchiveProcess() = default;
    ArchiveProcess(ArchiveProcess const&) = delete;
    ArchiveProcess& operator=(ArchiveProcess const&) = delete;
    ~ArchiveProcess();

    bool start(std::vector<wstring> const& args, fs::path const& workingDir);
    bool next(QuinZipBridge::Packet& packet, wstring& text);
    bool reply(QuinZipBridge::Answer answer, wstring const& text);
    void cancel();
    DWORD wait();
};
}
