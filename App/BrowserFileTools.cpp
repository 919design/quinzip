#include "pch.h"
#include "Browser.h"
#include <winrt/Microsoft.UI.Xaml.Data.h>
#include <winioctl.h>
#include <robuffer.h>
#include <commctrl.h>

namespace qz {
namespace {
bool safeEntryPath(fs::path const& path) {
    if (path.empty() || path.has_root_path()) return false;
    return std::all_of(path.begin(), path.end(), [](auto const& part) { return validFileName(part.wstring()); });
}

fs::path editorProgram(wchar_t const* key) {
    auto saved = loadPaths(key);
    if (!saved.empty()) return saved.front();
    if (wstring(key) != L"FileEditor") return {};
    wchar_t system[MAX_PATH]{};
    if (GetSystemDirectoryW(system, ARRAYSIZE(system)))
        return fs::path(system) / L"notepad.exe";
    return {};
}

bool launchProgram(HWND owner, fs::path const& program, Paths const& arguments) {
    if (program.empty()) return false;
    wstring cmd;
    for (auto const& arg : arguments) {
        if (!cmd.empty()) cmd += L' ';
        if (arg.native().find(L'"') != wstring::npos) return false;
        cmd += L"\"" + arg.wstring();
        for (auto it = arg.native().rbegin(); it != arg.native().rend() && *it == L'\\'; ++it) cmd += L'\\';
        cmd += L'"';
    }
    return (INT_PTR)ShellExecuteW(owner, L"open", program.c_str(), cmd.empty() ? nullptr : cmd.c_str(),
        nullptr, SW_SHOWNORMAL) > 32;
}

uint64_t parseSize(wstring value) {
    if (value.empty()) return 0;
    const auto suffix = towlower(value.back());
    uint64_t factor = 1;
    if (suffix == L'k' || suffix == L'm' || suffix == L'g' || suffix == L't') {
        factor <<= 10 * (wstring(L"kmgt").find(suffix) + 1);
        value.pop_back();
    }
    if (value.empty() || value.find_first_not_of(L"0123456789") != wstring::npos) return 0;
    try {
        auto count = std::stoull(value);
        return count > UINT64_MAX / factor ? 0 : count * factor;
    } catch (...) { return 0; }
}
}

winrt::Windows::Foundation::IAsyncAction Browser::askText(wstring heading, wstring caption, wstring& value, bool& accepted) {
    if (modal) co_return;
    modal = true;
    try {
        auto view = dialog(heading, L"Continue");
        TextBox input;
        input.Header(box_value(caption));
        input.Text(value);
        input.MinWidth(320);
        Automation::AutomationProperties::SetAutomationId(input, L"FileCommandText");
        view.Content(input);
        accepted = co_await view.ShowAsync() == ContentDialogResult::Primary;
        if (accepted) value = input.Text();
    } catch (...) {}
    modal = false;
}

winrt::Windows::Foundation::IAsyncAction Browser::confirmAction(wstring heading, wstring description, wstring action,
    bool& accepted) {
    if (modal) co_return;
    modal = true;
    try {
        auto view = dialog(heading, action);
        view.DefaultButton(ContentDialogButton::Close);
        auto body = text(description);
        body.TextWrapping(TextWrapping::Wrap);
        view.Content(body);
        accepted = co_await view.ShowAsync() == ContentDialogResult::Primary;
    } catch (...) {}
    modal = false;
}

void Browser::openInside(ArchiveOpenMode mode) {
    auto items = selected();
    if (items.size() != 1 || items.front().folder) return;
    if (place().archive) browseNested(std::move(items.front()), false, mode, true);
    else {
        Location source{items.front().path, true};
        source.openMode = mode;
        navigate(std::move(source));
    }
}

void Browser::archiveUpdate(Location source, Listing const& properties, wstring name, wstring command,
    Paths paths, std::shared_ptr<WorkFolder> workspace, bool beforeQueued) {
    std::vector<wstring> args{std::move(command), L"-spd", L"-sae"};
    if (!properties.format.empty()) args.push_back(L"-t" + properties.format);
    if (properties.encrypted || properties.headerEncrypted) {
        args.push_back(L"-p");
        if (properties.headerEncrypted && properties.format == L"7z") args.push_back(L"-mhe=on");
    }
    args.insert(args.end(), {L"--", source.disk.wstring()});
    for (auto const& path : paths) args.push_back(path.wstring());
    const auto folder = workspace ? workspace->path : source.disk.parent_path();
    operation(std::move(name), std::move(args), folder, {}, std::move(source), std::move(workspace), true, beforeQueued);
}

winrt::Windows::Foundation::IAsyncAction Browser::saveNestedChanges(Location source) {
    auto child = source.nested;
    if (!child || !safeEntryPath(child->parentEntry.path)) co_return;
    std::shared_ptr<WorkFolder> work;
    Listing parentProperties;
    apartment_context ui;
    try {
        co_await resume_background();
        auto const& parent = child->parent;
        parentProperties = read(parent);
        if (parentProperties.error.empty()) {
            work = WorkFolder::create();
            if (work) {
                const auto target = work->path / child->parentEntry.path;
                fs::create_directories(target.parent_path());
                fs::copy_file(child->file, target);
            }
        }
    } catch (...) { work.reset(); }
    co_await ui;
    if (work) {
        archiveUpdate(child->parent, parentProperties, L"Update parent archive", L"a",
            {child->parentEntry.path}, std::move(work), true);
    } else info(L"Parent archive needs an update", L"The nested archive was updated. QuinZip could not write the change back to its parent.");
}

fire_and_forget Browser::renameSelection() {
    auto items = selected();
    if (items.size() != 1 || modal) co_return;
    const auto source = place();
    const auto id = generation;
    const auto item = std::move(items.front());
    auto name = item.name;
    bool accepted = false;
    co_await askText(L"Rename", L"New name", name, accepted);
    if (!accepted || generation != id || name == item.name) co_return;
    if (!validFileName(name)) {
        info(L"Invalid file name", L"Enter a name Windows can use for a file or folder.");
        co_return;
    }
    const auto target = item.path.parent_path() / name;
    if (source.archive) {
        if (!safeEntryPath(item.path)) co_return;
        archiveUpdate(source, listing, L"Rename entry", L"rn", {item.path, target});
    } else if (MoveFileExW(item.path.c_str(), target.c_str(), 0)) {
        refresh();
        if (split) loadDestination(destinationDir);
    } else info(L"Could not rename", L"Check whether the name is in use or the file is open in another app.");
}

fire_and_forget Browser::createItem(bool folder) {
    if (modal || loading || place().disk.empty()) co_return;
    const auto source = place();
    const auto id = generation;
    wstring name;
    bool accepted = false;
    co_await askText(folder ? L"Create folder" : L"Create file", L"Name", name, accepted);
    if (!accepted || generation != id) co_return;
    if (!validFileName(name)) {
        info(L"Invalid file name", L"Enter a name Windows can use for a file or folder.");
        co_return;
    }
    if (std::any_of(listing.entries.begin(), listing.entries.end(), [&](auto const& item) {
        return CompareStringOrdinal(item.name.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL;
    })) {
        info(L"Name already exists", L"Choose a different name.");
        co_return;
    }
    std::shared_ptr<WorkFolder> work;
    fs::path target = source.disk / name;
    fs::path relative = source.inner / name;
    try {
        if (source.archive) {
            if (!safeEntryPath(relative)) co_return;
            work = WorkFolder::create();
            if (!work) throw std::runtime_error("temporary workspace");
            target = work->path / relative;
            fs::create_directories(target.parent_path());
        }
        if (folder) {
            if (!CreateDirectoryW(target.c_str(), nullptr)) throw std::runtime_error("folder creation");
        } else {
            const DiskHandle file{CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
            if (!file) throw std::runtime_error("file creation");
        }
        if (source.archive) archiveUpdate(source, listing, L"Add entry", L"a", {relative}, std::move(work));
        else {
            refresh();
            if (split) loadDestination(destinationDir);
        }
    } catch (...) { info(L"Could not create item", L"Check the folder permissions and choose a name that is available."); }
}

fire_and_forget Browser::deleteEntries() {
    auto items = selected();
    if (items.empty() || !place().archive || modal) co_return;
    const auto id = generation;
    const auto source = place();
    bool accepted = false;
    co_await confirmAction(L"Delete from archive?",
        (items.size() == 1 ? items.front().name : std::to_wstring(items.size()) + L" selected items")
        + L" will be removed from " + title(source) + L".", L"Delete", accepted);
    if (!accepted || id != generation) co_return;
    Paths paths;
    for (auto const& item : items) {
        if (!safeEntryPath(item.path)) {
            info(L"Could not delete selection", L"A selected archive path cannot be passed to the archive updater.");
            co_return;
        }
        paths.push_back(item.path);
    }
    archiveUpdate(source, listing, L"Delete entries", L"d", std::move(paths));
}

fire_and_forget Browser::useExternalFile(bool edit, bool viewer) {
    auto items = selected();
    if (items.size() != 1 || items.front().folder || modal) co_return;
    auto source = place();
    const auto id = generation;
    const auto item = items.front();
    fs::path path = item.path;
    std::shared_ptr<WorkFolder> work;
    std::error_code stampError;
    const auto archiveStamp = source.archive ? fs::last_write_time(source.disk, stampError) : fs::file_time_type{};
    if (source.archive) {
        if (!safeEntryPath(item.path) || stampError) co_return;
        apartment_context ui;
        DragPlan plan;
        for (int attempt = 0; attempt < 2; ++attempt) {
            co_await resume_background();
            plan = planArchiveDrag(source, items);
            co_await ui;
            if (generation != id) co_return;
            if (!plan.needsPassword || attempt != 0) break;
            std::shared_ptr<ArchiveSecret> secret;
            co_await requestArchiveSecret(item.name, secret);
            if (!secret || generation != id) co_return;
            source.secret = std::move(secret);
        }
        if (plan.needsPassword || !plan.error.empty()) {
            info(L"Could not prepare the file", plan.error.empty() ? L"Unlock the archive and try again." : plan.error);
            co_return;
        }
        wstring error;
        co_await resume_background();
        try {
            work = WorkFolder::create();
            if (work) {
                auto staging = work->path / source.inner;
                fs::create_directories(staging);
                if (!extractDragFiles(plan, staging, error)) work.reset();
            }
        } catch (...) { work.reset(); }
        co_await ui;
        if (generation != id) co_return;
        if (!work) {
            info(L"Could not prepare the file", error.empty() ? L"The temporary file could not be created." : error);
            co_return;
        }
        path = work->path / item.path;
    }
    const bool opened = edit || viewer ? launchProgram(hwnd, editorProgram(edit ? L"FileEditor" : L"FileViewer"), {path})
        : (INT_PTR)ShellExecuteW(hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
    if (!opened) {
        info(L"Could not open file", L"Check the file association or choose an editor in Tools.");
        co_return;
    }
    if (!work) co_return;
    if (!edit) {
        externalFiles.push_back(std::move(work));
        co_return;
    }
    bool accepted = false;
    co_await confirmAction(L"Update the archive?", L"Save and close the file in your editor, then choose Update. The edited copy is "
        + path.wstring() + L".", L"Update", accepted);
    if (!accepted || generation != id) {
        externalFiles.push_back(std::move(work));
        co_return;
    }
    if (fs::last_write_time(source.disk, stampError) != archiveStamp || stampError) {
        info(L"Archive changed during editing", L"The edited copy is available at " + path.wstring() + L".");
        externalFiles.push_back(std::move(work));
        co_return;
    }
    archiveUpdate(source, listing, L"Update edited file", L"a", {item.path}, std::move(work));
}

fire_and_forget Browser::fileUtility(wstring name, std::function<CommandResult(HANDLE)> job, bool refreshAfter,
    std::optional<Location> updatedArchive) {
    if (jobs || modal) {
        info(L"Another operation is running", L"Wait for the current operation to finish before starting this tool.");
        co_return;
    }
    utilityCancel.attach(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!utilityCancel) co_return;
    const auto cancel = utilityCancel.get();
    const auto id = ++nextJob;
    ++jobs;
    activity[id] = name + L"  \u00b7  Running";
    feedback = name + L"\u2026";
    field(L"JobStatus").Text(feedback);
    get<ProgressBar>(L"JobMeter").IsIndeterminate(true);
    button(L"CancelJob").IsEnabled(true);
    drawJobs();
    update();
    apartment_context ui;
    co_await resume_background();
    CommandResult result;
    try { result = job(cancel); }
    catch (...) { result.output = L"QuinZip could not complete the operation."; }
    co_await ui;
    if (result.code == 0 && updatedArchive && updatedArchive->nested) co_await saveNestedChanges(*updatedArchive);
    utilityCancel.close();
    --jobs;
    feedback = name + (result.code == 0 ? L" completed" : result.code == 255 ? L" canceled" : L" failed");
    activity[id] = feedback;
    if (!result.output.empty()) activity[id] += L"\n" + result.output.substr(0, 7000);
    drawJobs();
    if (result.code == 0 && refreshAfter) {
        auto report = feedback;
        refresh();
        feedback = std::move(report);
        if (split) loadDestination(destinationDir);
    }
    update();
    if (result.code != 255) info(feedback, result.output.empty() ? L"See the operation status for details." : result.output);
    runNextJob();
}

fire_and_forget Browser::splitSelection(bool combine) {
    auto items = selected();
    if (modal || place().archive || items.size() != 1 || items.front().folder) co_return;
    const auto source = items.front().path;
    const auto choice = pick(true);
    if (choice.empty()) co_return;
    const auto folder = choice.front();
    if (combine) {
        fileUtility(L"Combine files", [source, folder](HANDLE cancel) { return combineFiles(source, folder, cancel); }, true);
        co_return;
    }
    wstring size = L"100M";
    bool accepted = false;
    co_await askText(L"Split file", L"Volume size, for example 100M", size, accepted);
    if (!accepted) co_return;
    const auto volumeSize = parseSize(size);
    if (!volumeSize) { info(L"Invalid volume size", L"Enter a number of bytes or add K, M, G, or T."); co_return; }
    fileUtility(L"Split file", [source, folder, volumeSize](HANDLE cancel) {
        return splitFile(source, folder, volumeSize, cancel);
    }, true);
}

fire_and_forget Browser::checksum(wstring method) {
    auto items = selected();
    if (items.empty() || modal) co_return;
    auto source = place();
    const auto id = generation;
    if (source.archive && listing.encrypted && !source.secret) {
        co_await requestArchiveSecret(title(source), source.secret);
        if (!source.secret || generation != id) co_return;
    }
    fileUtility(L"Checksum", [source, items = std::move(items), method = std::move(method)](HANDLE cancel) {
        fs::path directory = source.disk;
        std::shared_ptr<WorkFolder> work;
        if (source.archive) {
            const auto plan = planArchiveDrag(source, items);
            if (plan.needsPassword || !plan.error.empty())
                return CommandResult{ERROR_ACCESS_DENIED, plan.error.empty() ? L"Unlock the archive first." : plan.error};
            work = WorkFolder::create();
            wstring error;
            if (!work || !extractDragFiles(plan, work->path, error))
                return CommandResult{ERROR_READ_FAULT, error.empty() ? L"Could not stage the selected files." : error};
            directory = work->path;
        }
        std::vector<wstring> args{L"h", L"-scrc" + method, L"-r", L"-spd", L"--"};
        for (auto const& item : items) args.push_back(source.archive ? archiveRelative(source, item.path).wstring() : item.path.wstring());
        return runCli(args, directory, cancel);
    });
}

fire_and_forget Browser::benchmark() {
    if (modal) co_return;
    modal = true;
    int32_t choice = 0;
    bool accepted = false;
    try {
        auto view = dialog(L"Benchmark", L"Run benchmark");
        auto type = options(L"Test", {L"Compression and decompression", L"All methods"});
        view.Content(type);
        accepted = co_await view.ShowAsync() == ContentDialogResult::Primary;
        choice = type.SelectedIndex();
    } catch (...) {}
    modal = false;
    if (!accepted) co_return;
    fileUtility(L"Benchmark", [choice](HANDLE cancel) {
        return runCli(choice == 1 ? std::vector<wstring>{L"b", L"1", L"-mm=*"}
            : std::vector<wstring>{L"b", L"1"}, {}, cancel);
    });
}

fire_and_forget Browser::compareSelection() {
    auto items = selected();
    if (modal || items.size() != 2 || items[0].folder || items[1].folder) co_return;
    const auto compare = editorProgram(L"CompareProgram");
    if (compare.empty()) {
        info(L"Choose a comparison tool", L"Enter the path to a comparison program in Tool settings.");
        co_return;
    }
    auto source = place();
    Paths paths{items[0].path, items[1].path};
    std::shared_ptr<WorkFolder> work;
    if (source.archive) {
        if (listing.encrypted && !source.secret) {
            co_await requestArchiveSecret(title(source), source.secret);
            if (!source.secret) co_return;
        }
        apartment_context ui;
        wstring error;
        co_await resume_background();
        try {
            auto plan = planArchiveDrag(source, items);
            error = plan.error;
            if (error.empty() && !plan.needsPassword) {
                work = WorkFolder::create();
                if (work && !extractDragFiles(plan, work->path, error)) work.reset();
            }
        } catch (...) { work.reset(); }
        co_await ui;
        if (!work) {
            info(L"Could not compare files", error.empty() ? L"Could not prepare the archive entries." : error);
            co_return;
        }
        paths = {work->path / archiveRelative(source, items[0].path), work->path / archiveRelative(source, items[1].path)};
    }
    if (launchProgram(hwnd, compare, paths)) {
        if (work) externalFiles.push_back(std::move(work));
    } else info(L"Could not start comparison", L"Check the comparison program in Tool settings.");
}

namespace {
bool setLinkData(fs::path const& link, DWORD tag, std::vector<BYTE> const& body, bool directory) {
    const auto size = static_cast<WORD>(body.size());
    if (body.size() > 0x3ff0) return false;
    std::vector<BYTE> payload(8 + size);
    memcpy(payload.data(), &tag, sizeof(tag));
    memcpy(payload.data() + 4, &size, sizeof(size));
    memcpy(payload.data() + 8, body.data(), size);
    if (directory && !CreateDirectoryW(link.c_str(), nullptr)) return false;
    bool ok = false;
    bool created = directory;
    {
        const DiskHandle handle{CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr,
            directory ? OPEN_EXISTING : CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr)};
        if (handle) {
            created = true;
            DWORD ignored = 0;
            ok = DeviceIoControl(handle.value, FSCTL_SET_REPARSE_POINT, payload.data(),
                static_cast<DWORD>(payload.size()), nullptr, 0, &ignored, nullptr) != FALSE;
        }
    }
    if (!ok && created) {
        if (directory) RemoveDirectoryW(link.c_str());
        else DeleteFileW(link.c_str());
    }
    return ok;
}

bool makeJunction(fs::path const& link, fs::path const& target) {
    if (target.root_name().native().size() != 2) return false;
    const auto print = target.wstring();
    const auto substitute = L"\\??\\" + print;
    const size_t substituteSize = substitute.size() * sizeof(wchar_t);
    const size_t printSize = print.size() * sizeof(wchar_t);
    if (substituteSize + printSize + 12 > 0x3ff0) return false;
    WORD fields[] = {0, static_cast<WORD>(substituteSize),
        static_cast<WORD>(substituteSize + sizeof(wchar_t)), static_cast<WORD>(printSize)};
    std::vector<BYTE> body(sizeof(fields) + substituteSize + printSize + 2 * sizeof(wchar_t));
    memcpy(body.data(), fields, sizeof(fields));
    memcpy(body.data() + sizeof(fields), substitute.data(), substituteSize);
    memcpy(body.data() + sizeof(fields) + fields[2], print.data(), printSize);
    return setLinkData(link, IO_REPARSE_TAG_MOUNT_POINT, body, true);
}

bool makeWslLink(fs::path const& link, wstring const& target) {
    const auto count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, target.c_str(),
        static_cast<int>(target.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0 || count + 4 > 0x3ff0) return false;
    const DWORD version = 2;
    std::vector<BYTE> body(sizeof(version) + count);
    memcpy(body.data(), &version, sizeof(version));
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, target.c_str(), static_cast<int>(target.size()),
        reinterpret_cast<char*>(body.data() + sizeof(version)), count, nullptr, nullptr);
    return setLinkData(link, 0xA000001D, body, false);
}
}

fire_and_forget Browser::createLink() {
    auto items = selected();
    if (items.size() != 1 || modal || place().archive) co_return;
    const auto original = items.front();
    auto parent = place().disk;
    wstring name, target = original.path.wstring();
    int32_t kind = 0;
    bool accepted = false;
    modal = true;
    try {
        auto view = dialog(L"Create link", L"Create");
        StackPanel body;
        body.Spacing(8);
        TextBox linkName, linkTarget;
        linkName.Header(box_value(L"Link name"));
        linkName.Text(original.name + L" link");
        linkTarget.Header(box_value(L"Target"));
        linkTarget.Text(target);
        auto types = options(L"Link type", {L"Symbolic link", L"Hard link", L"Directory junction", L"WSL symbolic link"});
        body.Children().Append(linkName);
        body.Children().Append(linkTarget);
        body.Children().Append(types);
        view.Content(body);
        accepted = co_await view.ShowAsync() == ContentDialogResult::Primary;
        name = linkName.Text();
        target = linkTarget.Text();
        kind = types.SelectedIndex();
    } catch (...) {}
    modal = false;
    if (!accepted) co_return;
    if (!validFileName(name) || target.empty()) { info(L"Invalid link", L"Enter a valid link name and target."); co_return; }
    const auto link = parent / name;
    const auto resolved = fs::path(target).is_absolute() ? fs::path(target) : parent / target;
    std::error_code filesystemError;
    const bool directory = fs::is_directory(resolved, filesystemError);
    bool result = false;
    if (kind == 1) result = CreateHardLinkW(link.c_str(), resolved.c_str(), nullptr) != FALSE;
    else if (kind == 2) result = directory && makeJunction(link, resolved.lexically_normal());
    else if (kind == 3) {
        if (resolved.root_name().native().size() == 2 && fs::path(target).is_absolute() && target[1] == L':') {
            target = L"/mnt/" + wstring(1, towlower(target.front())) + target.substr(2);
            std::replace(target.begin(), target.end(), L'\\', L'/');
        }
        result = makeWslLink(link, target);
    } else {
        const DWORD flags = directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
        result = CreateSymbolicLinkW(link.c_str(), target.c_str(), flags | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != FALSE;
        if (!result && GetLastError() == ERROR_INVALID_PARAMETER)
            result = CreateSymbolicLinkW(link.c_str(), target.c_str(), flags) != FALSE;
    }
    if (result) refresh();
    else info(L"Could not create link", L"Check whether the destination exists and whether Windows allows this link type at the selected location.");
}

fire_and_forget Browser::alternateStreams() {
    auto items = selected();
    if (items.size() != 1 || modal || place().archive) co_return;
    const auto file = items.front().path;
    WIN32_FIND_STREAM_DATA stream{};
    auto find = FindFirstStreamW(file.c_str(), FindStreamInfoStandard, &stream, 0);
    std::vector<wstring> names, labels;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            wstring name = stream.cStreamName;
            if (!name.starts_with(L":") || !name.ends_with(L":$DATA") || name == L"::$DATA") continue;
            names.push_back(name);
            labels.push_back(name + L"  \u00b7  " + bytes(stream.StreamSize.QuadPart));
        } while (FindNextStreamW(find, &stream));
        FindClose(find);
    }
    int32_t index = -1, action = -1;
    bool accepted = false;
    modal = true;
    try {
        auto view = dialog(L"Alternate streams", L"Continue");
        StackPanel body;
        body.Spacing(10);
        ComboBox streamList;
        streamList.Header(box_value(L"Data stream"));
        for (auto const& label : labels) streamList.Items().Append(box_value(label));
        if (labels.empty()) streamList.IsEnabled(false);
        else streamList.SelectedIndex(0);
        auto actions = options(L"Action", {L"Export data", L"Edit data", L"Rename stream", L"Delete stream", L"Create stream"},
            labels.empty() ? 4 : 0);
        body.Children().Append(streamList);
        body.Children().Append(actions);
        view.Content(body);
        accepted = co_await view.ShowAsync() == ContentDialogResult::Primary;
        index = streamList.SelectedIndex();
        action = actions.SelectedIndex();
    } catch (...) {}
    modal = false;
    if (!accepted) co_return;
    if (action == 4) {
        wstring name;
        bool create = false;
        co_await askText(L"Create a data stream", L"Stream name", name, create);
        if (!create) co_return;
        if (!validFileName(name)) { info(L"Invalid stream name", L"Choose a valid name for the data stream."); co_return; }
        const auto destination = file.wstring() + L":" + name;
        DiskHandle result{CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!result) info(L"Could not create stream", L"Check write permissions, existing names, and filesystem support.");
        else info(L"Stream created", name);
        co_return;
    }
    if (index < 0) co_return;
    const auto& name = names.at(index);
    const auto data = file.wstring() + name;
    auto streamName = name.substr(1, name.size() - 7);
    if (action == 3) {
        bool remove = false;
        co_await confirmAction(L"Delete this data stream?", streamName, L"Delete", remove);
        if (remove) {
            if (DeleteFileW(data.c_str())) info(L"Stream deleted", streamName);
            else info(L"Could not delete stream", L"Check the write permissions and whether the stream is open.");
        }
        co_return;
    }
    if (action == 2) {
        auto changed = streamName;
        bool rename = false;
        co_await askText(L"Rename data stream", L"New name", changed, rename);
        if (!rename || changed == streamName) co_return;
        if (!validFileName(changed)) { info(L"Invalid stream name", L"Choose a valid name for the data stream."); co_return; }
        const auto newStream = file.wstring() + L":" + changed;
        if (!copyFileData(data, newStream)) {
            info(L"Could not rename stream", L"The new stream could not be created.");
        } else if (!DeleteFileW(data.c_str())) {
            info(L"Stream copied", L"The new stream was created. The original stream is still present.");
        } else info(L"Stream renamed", changed);
        co_return;
    }
    if (!validFileName(streamName)) streamName = L"stream";
    if (action == 1) {
        std::shared_ptr<WorkFolder> work;
        try { work = WorkFolder::create(); } catch (...) {}
        if (!work) { info(L"Could not edit stream", L"Could not allocate an editing folder."); co_return; }
        const auto target = work->path / (streamName + L".txt");
        const auto backup = work->path / L"stream-backup.bin";
        if (!copyFileData(data, backup) || !copyFileData(backup, target) ||
            !launchProgram(hwnd, editorProgram(L"FileEditor"), {target})) {
            info(L"Could not edit stream", L"Could not open the data stream in your editor.");
            co_return;
        }
        bool save = false;
        co_await confirmAction(L"Update this data stream?", L"Save and close the edited copy, then choose Update.", L"Update", save);
        if (!save) {
            externalFiles.push_back(std::move(work));
        } else if (!copyFileData(target, data, true)) {
            const bool restored = copyFileData(backup, data, true);
            info(L"Could not update stream", (restored ? L"The original stream was restored. " :
                L"A backup of the original stream is at " + backup.wstring() + L". ") +
                L"The edited file is available at " + target.wstring() + L".");
            externalFiles.push_back(std::move(work));
        } else info(L"Stream updated", streamName);
        co_return;
    }
    auto out = pick(true);
    if (out.empty()) co_return;
    const auto target = out.front() / (file.filename().wstring() + L"." + streamName);
    if (!copyFileData(data, target))
        info(L"Could not export stream", L"Choose a writable folder without an existing file named " + target.filename().wstring() + L".");
    else info(L"Stream exported", target.wstring());
}
fire_and_forget Browser::selectPattern(bool mark) {
    wstring pattern = L"*";
    bool accepted = false;
    const auto id = generation;
    co_await askText(mark ? L"Select by pattern" : L"Deselect by pattern", L"File name pattern", pattern, accepted);
    if (!accepted || id != generation || pattern.empty()) co_return;
    for (uint32_t index = 0; index < rows.size(); ++index) {
        if (!PathMatchSpecW(listing.entries[rows[index]].name.c_str(), pattern.c_str())) continue;
        if (mark) list.SelectRange({static_cast<int32_t>(index), 1});
        else list.DeselectRange({static_cast<int32_t>(index), 1});
    }
}

void Browser::selectByType(bool mark) {
    const auto items = selected();
    if (items.empty()) return;
    const auto folder = items.front().folder;
    const auto ext = items.front().path.extension().wstring();
    for (uint32_t index = 0; index < rows.size(); ++index) {
        auto const& row = listing.entries[rows[index]];
        if (folder != row.folder || (!folder && CompareStringOrdinal(row.path.extension().c_str(), -1,
            ext.c_str(), -1, TRUE) != CSTR_EQUAL)) continue;
        if (mark) list.SelectRange({static_cast<int32_t>(index), 1});
        else list.DeselectRange({static_cast<int32_t>(index), 1});
    }
}

void Browser::invertSelection() {
    std::vector<bool> wasSelected(rows.size());
    for (auto const& item : list.SelectedItems()) {
        auto index = unbox_value<uint32_t>(item);
        if (index < wasSelected.size()) wasSelected[index] = true;
    }
    list.SelectedItems().Clear();
    for (uint32_t index = 0; index < wasSelected.size(); ++index)
        if (!wasSelected[index]) list.SelectRange({static_cast<int32_t>(index), 1});
}

fire_and_forget Browser::showFolderHistory() {
    if (modal) co_return;
    std::vector<Location> locations{tab().back.rbegin(), tab().back.rend()};
    for (auto const& location : tab().forward)
        if (std::find(locations.begin(), locations.end(), location) == locations.end()) locations.push_back(location);
    for (auto const& path : folderHistory) {
        Location folder{path};
        if (folder != place() && std::find(locations.begin(), locations.end(), folder) == locations.end())
            locations.push_back(std::move(folder));
    }
    if (locations.empty()) { info(L"Folder history", L"Navigate to another folder to add it to history."); co_return; }
    int32_t index = -1;
    modal = true;
    try {
        auto view = dialog(L"Folder history", L"Open");
        ListView list;
        list.SelectionMode(ListViewSelectionMode::Single);
        list.MaxHeight(410);
        for (auto const& location : locations) {
            auto caption = location.disk.empty() ? L"Home" : location.disk.wstring();
            if (!location.inner.empty()) caption += L"\\" + location.inner.wstring();
            list.Items().Append(box_value(caption));
        }
        list.SelectedIndex(0);
        view.Content(list);
        if (co_await view.ShowAsync() == ContentDialogResult::Primary) index = list.SelectedIndex();
    } catch (...) {}
    modal = false;
    if (index >= 0) navigate(locations[index]);
}

MenuFlyoutItem Browser::menuCommand(wchar_t const* label, std::function<void()> action, bool enabled) {
    MenuFlyoutItem item;
    item.Text(label);
    item.IsEnabled(enabled);
    item.Click([action = std::move(action)](auto&&, auto&&) { action(); });
    return item;
}

MenuFlyoutSubItem Browser::fileToolsMenu() {
    auto items = selected();
    const bool disk = !place().archive;
    const bool one = items.size() == 1;
    auto canCreate = !place().disk.empty() && !loading && (disk || listing.error.empty());
    MenuFlyoutSubItem tools;
    tools.Text(L"File tools");
    tools.Items().Append(menuCommand(L"Create folder (F7)", [this] { createItem(true); }, canCreate));
    tools.Items().Append(menuCommand(L"Create file", [this] { createItem(false); }, canCreate));
    tools.Items().Append(menuCommand(L"Split file", [this] { splitSelection(false); }, disk && one && !items.front().folder));
    tools.Items().Append(menuCommand(L"Combine files", [this] { splitSelection(true); },
        disk && one && !items.front().folder && items.front().path.extension() == L".001"));
    tools.Items().Append(menuCommand(L"Create link", [this] { createLink(); }, disk && one));
    tools.Items().Append(menuCommand(L"Alternate streams", [this] { alternateStreams(); }, disk && one));
    tools.Items().Append(menuCommand(L"Edit ZIP entry comment", [this] { editEntryComment(); },
        !disk && one && listing.format == L"zip" && items.front().archiveIndex != UINT32_MAX));
    tools.Items().Append(menuCommand(L"Windows properties", [this] {
        const auto files = selected();
        if (files.size() != 1 || place().archive) return;
        SHELLEXECUTEINFOW command{sizeof(command)};
        command.hwnd = hwnd;
        command.fMask = SEE_MASK_INVOKEIDLIST;
        command.lpVerb = L"properties";
        command.lpFile = files.front().path.c_str();
        command.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&command)) info(L"Properties unavailable", L"Windows could not open the file properties.");
    }, disk && one));
    tools.Items().Append(menuCommand(L"Compare files", [this] { compareSelection(); },
        items.size() == 2 && !items[0].folder && !items[1].folder));
    MenuFlyoutSubItem hashes;
    hashes.Text(L"Checksums");
    hashes.IsEnabled(!items.empty());
    for (auto method : {L"CRC32", L"CRC64", L"XXH64", L"MD5", L"SHA1", L"SHA256", L"SHA384", L"SHA512", L"SHA3-256", L"BLAKE2sp"})
        hashes.Items().Append(menuCommand(method, [this, method] { checksum(method); }));
    hashes.Items().Append(menuCommand(L"All algorithms", [this] { checksum(L"*"); }));
    tools.Items().Append(hashes);
    return tools;
}

MenuFlyoutSubItem Browser::selectToolsMenu() {
    MenuFlyoutSubItem tools;
    tools.Text(L"Selection");
    tools.Items().Append(menuCommand(L"Select all", [this] { list.SelectAll(); }, !rows.empty()));
    tools.Items().Append(menuCommand(L"Deselect all", [this] { list.SelectedItems().Clear(); }, !selected().empty()));
    tools.Items().Append(menuCommand(L"Invert selection", [this] { invertSelection(); }, !rows.empty()));
    tools.Items().Append(menuCommand(L"Select by pattern", [this] { selectPattern(true); }, !rows.empty()));
    tools.Items().Append(menuCommand(L"Deselect by pattern", [this] { selectPattern(false); }, !rows.empty()));
    tools.Items().Append(menuCommand(L"Select by type", [this] { selectByType(true); }, !selected().empty()));
    tools.Items().Append(menuCommand(L"Deselect by type", [this] { selectByType(false); }, !selected().empty()));
    return tools;
}

void Browser::manageTools() {
    MenuFlyout tools;
    tools.Items().Append(fileToolsMenu());
    tools.Items().Append(selectToolsMenu());
    tools.Items().Append(viewToolsMenu());
    tools.Items().Append(menuCommand(L"Folder history", [this] { showFolderHistory(); }));
    tools.Items().Append(menuCommand(L"Benchmark", [this] { benchmark(); }));
    tools.Items().Append(menuCommand(L"Tool settings", [this] { settings(SettingsPage::tools); }));
    tools.Items().Append(menuCommand(L"Explorer commands", [this] { settings(SettingsPage::windows); }));
    tools.Items().Append(menuCommand(L"Clean up temporary files", [this] { temporaryFiles(); }));
    tools.Items().Append(menuCommand(L"Help and about", [this] { help(); }));
    tools.ShowAt(button(L"Tools"));
}

void Browser::updateListingView() {
    auto xaml = L"<ItemsPanelTemplate xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\">";
    wstring content = xaml;
    if (listingView == 3) content += L"<ItemsStackPanel/>";
    else if (listingView == 0) content += L"<ItemsWrapGrid Orientation=\"Horizontal\" ItemWidth=\"132\" ItemHeight=\"72\"/>";
    else if (listingView == 1) content += L"<ItemsWrapGrid Orientation=\"Horizontal\" ItemWidth=\"176\" ItemHeight=\"38\"/>";
    else content += L"<ItemsWrapGrid Orientation=\"Vertical\" ItemWidth=\"212\" ItemHeight=\"38\"/>";
    content += L"</ItemsPanelTemplate>";
    list.ItemsPanel(Markup::XamlReader::Load(content).as<ItemsPanelTemplate>());
    ScrollViewer::SetHorizontalScrollMode(list, listingView == 2 ? ScrollMode::Enabled : ScrollMode::Disabled);
    ScrollViewer::SetHorizontalScrollBarVisibility(list, listingView == 2 ? ScrollBarVisibility::Auto : ScrollBarVisibility::Hidden);
    ScrollViewer::SetVerticalScrollMode(list, listingView == 2 ? ScrollMode::Disabled : ScrollMode::Enabled);
    ScrollViewer::SetVerticalScrollBarVisibility(list, listingView == 2 ? ScrollBarVisibility::Disabled : ScrollBarVisibility::Auto);
    show(get<Grid>(L"FileColumns"), listingView == 3);
    updateVisibleRows(list, false);
}

void Browser::setListingView(int view) {
    if (listingView == view) return;
    listingView = view;
    saveDisplayPreference(L"ListingView", view);
    updateListingView();
}

void Browser::updateToolbar() {
    for (auto name : {L"Add", L"Open", L"Extract", L"Test"}) show(button(name), showArchiveToolbar);
    show(get<UIElement>(L"ArchiveToolbarSeparator"), showArchiveToolbar);
    show(get<Border>(L"NavigationToolbar"), showNavigationToolbar);
    for (auto name : {L"AddLabel", L"OpenLabel", L"ExtractLabel", L"TestLabel"}) show(field(name), toolbarLabels);
    for (auto name : {L"Hamburger", L"Back", L"Forward", L"Up", L"Add", L"Open", L"Extract", L"Test",
        L"More", L"Split", L"PreviewToggle", L"Pin", L"Details", L"Refresh"})
        button(name).MinHeight(largeButtons ? 34 : 28);
}

void Browser::toggleAutoRefresh() {
    autoRefresh = !autoRefresh;
    saveDisplayPreference(L"AutoRefresh", autoRefresh);
    if (autoRefresh) refreshTimer.Start();
    else refreshTimer.Stop();
}

void Browser::useFavorite(size_t slot, bool save) {
    const auto key = L"Favorite" + std::to_wstring(slot);
    if (save) {
        auto source = place();
        if (!source.disk.empty()) {
            Paths favorite{archiveSource(source)};
            if (!source.nested && !source.inner.empty()) favorite.push_back(source.inner);
            savePaths(key.c_str(), favorite);
        }
    } else {
        auto files = loadPaths(key.c_str());
        if (files.size() > 1) navigate({files.front(), true, files[1]});
        else if (!files.empty()) openPath(std::move(files.front()));
    }
}

MenuFlyoutSubItem Browser::viewToolsMenu() {
    MenuFlyoutSubItem menu;
    menu.Text(L"View");
    const wchar_t* layouts[]{L"Large icons", L"Small icons", L"List", L"Details"};
    for (int index = 0; index < 4; ++index) {
        ToggleMenuFlyoutItem item;
        item.Text(layouts[index]);
        item.IsChecked(listingView == index);
        item.Click([this, index](auto&&, auto&&) { setListingView(index); });
        menu.Items().Append(item);
    }
    menu.Items().Append(MenuFlyoutSeparator());
    const wchar_t* columns[]{L"Name", L"Type", L"Size", L"Date modified", L"Unsorted"};
    MenuFlyoutSubItem sort;
    sort.Text(L"Sort by");
    for (int index = 0; index < 5; ++index) {
        sort.Items().Append(menuCommand(columns[index], [this, index] {
            tab().column = index == 4 ? -1 : index;
            tab().descending = false;
            render();
        }));
    }
    menu.Items().Append(sort);
    MenuFlyoutSubItem times;
    times.Text(L"Date and time");
    const wchar_t* timeModes[]{L"Local time", L"Local time with seconds", L"UTC with seconds", L"Date only"};
    for (int index = 0; index < 4; ++index) {
        ToggleMenuFlyoutItem item;
        item.Text(timeModes[index]);
        item.IsChecked(timeDisplay == index);
        item.Click([this, index](auto&&, auto&&) {
            timeDisplay = index;
            saveDisplayPreference(L"TimeDisplay", index);
            render();
            if (split) loadDestination(destinationDir);
        });
        times.Items().Append(item);
    }
    menu.Items().Append(times);
    auto toggle = [&](wchar_t const* name, bool enabled, std::function<void()> action) {
        ToggleMenuFlyoutItem item;
        item.Text(name);
        item.IsChecked(enabled);
        item.Click([action = std::move(action)](auto&&, auto&&) { action(); });
        menu.Items().Append(item);
    };
    toggle(L"Flat view", tab().flat, [this] { tab().flat = !tab().flat; refresh(); });
    toggle(L"Hidden and system files", showHidden, [this] {
        showHidden = !showHidden;
        saveDisplayPreference(L"ShowHidden", showHidden);
        refresh();
        if (split) loadDestination(destinationDir);
    });
    toggle(L"Auto refresh", autoRefresh, [this] { toggleAutoRefresh(); });
    toggle(L"Archive toolbar", showArchiveToolbar, [this] {
        saveDisplayPreference(L"ShowArchiveToolbar", showArchiveToolbar = !showArchiveToolbar);
        updateToolbar();
    });
    toggle(L"Navigation toolbar", showNavigationToolbar, [this] {
        saveDisplayPreference(L"ShowNavigationToolbar", showNavigationToolbar = !showNavigationToolbar);
        updateToolbar();
    });
    toggle(L"Large toolbar buttons", largeButtons, [this] {
        saveDisplayPreference(L"LargeToolbarButtons", largeButtons = !largeButtons);
        updateToolbar();
    });
    toggle(L"Toolbar button labels", toolbarLabels, [this] {
        saveDisplayPreference(L"ToolbarLabels", toolbarLabels = !toolbarLabels);
        updateToolbar();
    });
    menu.Items().Append(menuCommand(L"Open root folder", [this] {
        auto source = place();
        if (source.archive) { source.inner.clear(); navigate(std::move(source)); }
        else if (!source.disk.empty()) navigate({source.disk.root_path()});
    }, !place().disk.empty()));
    MenuFlyoutSubItem favorites;
    favorites.Text(L"Favorites");
    MenuFlyoutSubItem save;
    save.Text(L"Save current location");
    save.IsEnabled(!place().disk.empty());
    for (int i = 0; i < 10; ++i) {
        const auto index = std::to_wstring(i);
        save.Items().Append(menuCommand(index.c_str(), [this, i]{ useFavorite(i, true); }));
        const auto stored = loadPaths((L"Favorite" + index).c_str());
        const auto title = index + (stored.empty() ? L"  Empty slot" : L"  " + label(stored.front()));
        favorites.Items().Append(menuCommand(title.c_str(), [this, i]{ useFavorite(i, false); }, !stored.empty()));
    }
    favorites.Items().Append(save);
    menu.Items().Append(favorites);
    return menu;
}

fire_and_forget Browser::editEntryComment() {
    const auto items = selected();
    if (modal || jobs || items.size() != 1 || !place().archive || listing.format != L"zip"
        || items.front().archiveIndex == UINT32_MAX) co_return;
    const auto source = place();
    const auto item = items.front();
    const auto id = generation;
    apartment_context ui;
    co_await resume_background();
    auto comment = zipEntryComment(source, item);
    co_await ui;
    if (id != generation) co_return;
    const auto previous = comment;
    bool accepted = false;
    co_await askText(L"ZIP entry comment", item.name, comment, accepted);
    if (!accepted || generation != id || comment == previous) co_return;
    fileUtility(L"ZIP entry comment", [source, item, comment = std::move(comment)](HANDLE cancel) {
        if (fileTaskCanceled(cancel)) return CommandResult{255, L"Canceled."};
        return replaceZipEntryComment(source, item, comment);
    }, true, source);
}

fire_and_forget Browser::showArchiveDetails(std::optional<Entry> entry) {
    const auto source = place();
    const auto id = generation;
    auto heading = entry ? entry->name : title(source);
    auto basic = entry ? entry->path.wstring() + L"\n" : archiveSource(source).wstring() + L"\n\n" + archiveStats();
    apartment_context ui;
    co_await resume_background();
    auto report = archiveProperties(source, entry ? &*entry : nullptr);
    co_await ui;
    if (generation == id) info(std::move(heading), std::move(basic) + L"\n\n" + report);
}

Media::ImageSource Browser::fileIcon(Entry const& entry) {
    const auto key = entry.folder ? L"folder" : entry.path.extension().wstring();
    auto cached = fileIcons.find(key);
    if (cached != fileIcons.end()) return cached->second;
    Media::ImageSource icon{nullptr};
    SHFILEINFOW info{};
    const auto name = entry.folder ? L"folder" : (L"file" + key);
    if (SHGetFileInfoW(name.c_str(), entry.folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
        &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES) && info.hIcon) {
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth = 32;
        bitmap.bmiHeader.biHeight = -32;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        auto dc = CreateCompatibleDC(nullptr);
        auto dib = dc ? CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
        if (dib) {
            const auto previous = SelectObject(dc, dib);
            if (DrawIconEx(dc, 0, 0, info.hIcon, 32, 32, 0, nullptr, DI_NORMAL)) {
                try {
                    Media::Imaging::WriteableBitmap result(32, 32);
                    auto byteAccess = result.PixelBuffer().as<::Windows::Storage::Streams::IBufferByteAccess>();
                    BYTE* output = nullptr;
                    check_hresult(byteAccess->Buffer(&output));
                    memcpy(output, pixels, 32 * 32 * 4);
                    result.Invalidate();
                    icon = result;
                } catch (...) {}
            }
            SelectObject(dc, previous);
            DeleteObject(dib);
        }
        if (dc) DeleteDC(dc);
        DestroyIcon(info.hIcon);
    }
    if (fileIcons.size() < 256) fileIcons.emplace(key, icon);
    return icon;
}

void Browser::help() {
    info(L"QuinZip help",
        L"QuinZip uses the 7-Zip 26.06 archive engine on Windows x64. Based on 7-Zip by Igor Pavlov.\n\n"
        L"Browse with Enter, Backspace, Alt+Left and Alt+Right. Ctrl+L edits the path and Ctrl+F filters the list.\n\n"
        L"Use Ctrl+N for a new archive, Ctrl+O to open an archive, Ctrl+E to extract, F3 for Preview and F9 for Destination.\n\n"
        L"F2 renames, F4 opens the editor, F7 creates a folder, and Alt+Enter opens details. The file menu also has "
        L"archive comments, checksums, split and combine, and other file tools.\n\n"
        L"Ctrl+1 through Ctrl+4 switch views. Alt+Shift+0 through Alt+Shift+9 save favorites, and Alt+0 through Alt+9 open them.");
}

fire_and_forget Browser::temporaryFiles() {
    bool accepted = false;
    co_await confirmAction(L"Clean up temporary files?",
        L"QuinZip will clear its temporary work folders that have been inactive for more than one day.", L"Clean up", accepted);
    if (!accepted) co_return;
    fileUtility(L"Temporary files", [](HANDLE cancel) {
        std::error_code error;
        const auto temp = fs::canonical(fs::temp_directory_path(), error);
        if (error) return CommandResult{ERROR_PATH_NOT_FOUND, L"Could not read the temporary folder."};
        uint64_t removed = 0;
        const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24);
        for (auto name : {L"QuinZipWork", L"QuinZipDrop"}) {
            const auto root = temp / name;
            const auto attr = GetFileAttributesW(root.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
                if (fileTaskCanceled(cancel)) return CommandResult{255, L"Canceled."};
                const auto directory = it->path();
                const auto tag = directory.filename().wstring();
                const auto attrs = GetFileAttributesW(directory.c_str());
                GUID id{};
                if (tag.size() != 38 || FAILED(CLSIDFromString(tag.c_str(), &id)) ||
                    attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
                    (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                std::error_code check;
                const auto absolute = fs::canonical(directory, check);
                if (check || absolute.parent_path() != root || it->last_write_time(check) >= cutoff || check) continue;
                fs::remove_all(absolute, check);
                if (!check) ++removed;
            }
            error.clear();
        }
        return CommandResult{0, L"Removed " + std::to_wstring(removed) + L" old QuinZip work folders."};
    });
}

namespace {
LRESULT CALLBACK shellMenuMessages(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    if (message == WM_INITMENUPOPUP || message == WM_DRAWITEM || message == WM_MEASUREITEM || message == WM_MENUCHAR) {
        auto context = reinterpret_cast<IContextMenu3*>(data);
        LRESULT result = 0;
        if (context->HandleMenuMsg2(message, wParam, lParam, &result) == S_OK) return result;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}
}

void Browser::showWindowsMenu() {
    auto entries = selected();
    if (entries.empty() || place().archive || modal) return;
    struct ShellItems {
        std::vector<PIDLIST_ABSOLUTE> values;
        ~ShellItems() { for (auto path : values) CoTaskMemFree(path); }
    } ids;
    std::vector<PCUITEMID_CHILD> children;
    com_ptr<IShellFolder> parent;
    const auto folder = entries.front().path.parent_path();
    for (auto const& entry : entries) {
        if (entry.path.parent_path() != folder) {
            info(L"Windows context menu", L"Select items in the same folder.");
            return;
        }
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (FAILED(SHParseDisplayName(entry.path.c_str(), nullptr, &pidl, 0, nullptr))) return;
        ids.values.push_back(pidl);
        PCUITEMID_CHILD child = nullptr;
        if (!parent) {
            if (FAILED(SHBindToParent(pidl, IID_PPV_ARGS(parent.put()), &child))) return;
        } else child = ILFindLastID(pidl);
        children.push_back(child);
    }
    com_ptr<IContextMenu> context;
    if (FAILED(parent->GetUIObjectOf(hwnd, static_cast<UINT>(children.size()), children.data(),
        IID_IContextMenu, nullptr, context.put_void()))) return;
    const auto menu = CreatePopupMenu();
    if (!menu) return;
    const auto messages = context.try_as<IContextMenu3>();
    const UINT_PTR subclass = 0x515A;
    UINT selected = 0;
    POINT cursor{};
    if (SUCCEEDED(context->QueryContextMenu(menu, 0, 1, 0x7FFF, CMF_NORMAL)) && GetCursorPos(&cursor)) {
        if (messages) SetWindowSubclass(hwnd, shellMenuMessages, subclass, reinterpret_cast<DWORD_PTR>(messages.get()));
        selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, hwnd, nullptr);
        if (messages) RemoveWindowSubclass(hwnd, shellMenuMessages, subclass);
    }
    if (selected) {
        CMINVOKECOMMANDINFO command{};
        command.cbSize = sizeof(command);
        command.hwnd = hwnd;
        command.lpVerb = MAKEINTRESOURCEA(selected - 1);
        command.nShow = SW_SHOWNORMAL;
        context->InvokeCommand(&command);
    }
    DestroyMenu(menu);
}

fire_and_forget Browser::addToArchive() {
    auto source = place();
    if (!source.archive || modal || loading || !listing.error.empty()) co_return;
    const auto id = generation;
    const auto properties = listing;
    auto files = pick(false, true);
    if (files.empty() || id != generation) co_return;
    for (auto const& file : files) {
        std::error_code error;
        if (fs::equivalent(file, archiveSource(source), error)) {
            info(L"Choose different files", L"The archive cannot be added to itself.");
            co_return;
        }
    }
    if (source.inner.empty()) {
        archiveUpdate(source, properties, L"Add files to archive", L"a", std::move(files));
        co_return;
    }
    if (!safeEntryPath(source.inner)) co_return;
    apartment_context ui;
    Paths relative;
    std::shared_ptr<WorkFolder> work;
    try {
        co_await resume_background();
        work = WorkFolder::create();
        if (work) {
            fs::create_directories(work->path / source.inner);
            for (auto const& file : files) {
                relative.push_back(source.inner / file.filename());
                if (!safeEntryPath(relative.back())) throw std::runtime_error("invalid file name");
                fs::copy_file(file, work->path / relative.back());
            }
        }
    } catch (...) { work.reset(); }
    co_await ui;
    if (!work) info(L"Could not add files", L"The selected files could not be copied to the archive workspace.");
    else if (id == generation) archiveUpdate(source, properties, L"Add files to archive", L"a", std::move(relative), std::move(work));
}

fire_and_forget Browser::applyExplorerCommands(wstring actions, Button apply, InfoBar status) {
    apply.IsEnabled(false);
    status.IsOpen(false);
    apartment_context ui;
    const auto folder = bin();
    co_await resume_background();
    auto registerCommands = [&]() -> CommandResult {
        wchar_t windows[MAX_PATH]{};
        if (!GetSystemDirectoryW(windows, ARRAYSIZE(windows))) return CommandResult{};
        const auto program = fs::path(windows) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
        const auto script = folder / L"register-explorer.ps1";
        auto command = L"\"" + program.wstring() + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \""
            + script.wstring() + L"\" -AppDirectory \"" + folder.wstring() + L"\"";
        if (actions.empty()) command += L" -Remove";
        else command += L" -Actions " + actions;
        STARTUPINFOW info{sizeof(info)};
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, folder.c_str(), &info, &process)) return CommandResult{GetLastError(), L"Could not start the registration tool."};
        CloseHandle(process.hThread);
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = ERROR_GEN_FAILURE;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        return CommandResult{code, code ? L"Windows could not update the context menu." :
            L"Updated the QuinZip commands in File Explorer for this Windows account."};
    };
    CommandResult result;
    try { result = registerCommands(); }
    catch (...) { result.output = L"Windows could not update the context menu."; }
    co_await ui;
    status.Severity(result.code ? InfoBarSeverity::Error : InfoBarSeverity::Success);
    status.Message(result.output);
    status.IsOpen(true);
    apply.IsEnabled(true);
}
}
