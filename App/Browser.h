// The UI owns navigation state only. Filesystem and archive reads run off the UI thread.
#pragma once
#include "Engine.h"
#include "Explorer.h"
#include "TextPreview.h"
#include "DragOut.h"
#include "FileTools.h"
#include <shcore.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Storage.FileProperties.h>

namespace qz {
using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Input;
using namespace Windows::ApplicationModel::DataTransfer;
using Key = Windows::System::VirtualKey;
using Mods = Windows::System::VirtualKeyModifiers;
using Paths = std::vector<fs::path>;

static fs::path known(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path))) return {};
    fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

static wstring bytes(uint64_t value) {
    wchar_t text[64]{};
    StrFormatByteSizeW(static_cast<LONGLONG>(value), text, ARRAYSIZE(text));
    return text;
}

static constexpr wchar_t preferencesKey[] = L"Software\\QuinZip\\Preferences";
static constexpr wchar_t previousPreferencesKey[] = L"Software\\QuinZip\\Modern";

static DWORD displayPreference(wchar_t const* name, DWORD fallback) {
    DWORD value = 0, size = sizeof(value);
    auto result = RegGetValueW(HKEY_CURRENT_USER, preferencesKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (result == ERROR_FILE_NOT_FOUND)
        result = RegGetValueW(HKEY_CURRENT_USER, previousPreferencesKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return result == ERROR_SUCCESS ? value : fallback;
}

static void saveDisplayPreference(wchar_t const* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, preferencesKey,
        name, REG_DWORD, &value, sizeof(value));
}

static constexpr wchar_t const* columnPreferences[] = {L"TypeColumnWidth", L"SizeColumnWidth", L"DateColumnWidth"};
static constexpr double columnDefaults[] = {96, 94, 170};
static constexpr double columnMinimums[] = {68, 62, 106};

static wstring when(FILETIME const& utc, int mode = 0) {
    SYSTEMTIME local{};
    FILETIME time = utc;
    if ((!utc.dwLowDateTime && !utc.dwHighDateTime) || (mode != 2 && !FileTimeToLocalFileTime(&utc, &time)) ||
        !FileTimeToSystemTime(&time, &local)) return L"\u2014";
    wchar_t date[64]{}, clock[64]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    if (mode == 3) return date;
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, mode == 0 ? TIME_NOSECONDS : 0, &local, nullptr, clock, 64);
    return wstring(date) + L"  " + clock + (mode == 2 ? L" UTC" : L"");
}

static wstring label(fs::path const& path) {
    return (path.filename().empty() ? path : path.filename()).wstring();
}

static wstring title(Location const& place) {
    if (place.disk.empty()) return L"Home";
    if (place.nested && place.inner.empty()) return place.nested->name;
    return label(place.inner.empty() ? place.disk : place.inner);
}

static fs::path archiveSource(Location const& place) {
    auto current = &place;
    while (current->nested) current = &current->nested->parent;
    return current->disk;
}

static wstring type(Entry const& file) {
    if (file.folder) return L"Folder";
    if (file.encrypted) return L"Encrypted";
    wstring ext = file.path.extension().wstring();
    if (ext.empty()) return L"File";
    ext.erase(0, 1);
    CharUpperBuffW(ext.data(), (DWORD)ext.size());
    return ext + (isArchive(file.path) ? L" archive" : L" file");
}

static Media::SolidColorBrush brush(unsigned rgb) {
    return Media::SolidColorBrush(Windows::UI::Color{255, BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb)});
}

static FontIcon icon(wchar_t glyph, unsigned color = 0xACBACE, float size = 16) {
    FontIcon result;
    result.Glyph(wstring(1, glyph));
    result.FontSize(size);
    result.Foreground(brush(color));
    return result;
}

static TextBlock text(wstring const& content, unsigned color = 0xE2E7F0) {
    TextBlock view;
    view.Text(content);
    view.Foreground(brush(color));
    view.VerticalAlignment(VerticalAlignment::Center);
    view.TextTrimming(TextTrimming::CharacterEllipsis);
    return view;
}

static void show(UIElement const& el, bool visible) {
    el.Visibility(visible ? Visibility::Visible : Visibility::Collapsed);
}

static Paths loadPaths(wchar_t const* key) {
    DWORD size = 0;
    Paths paths;
    auto source = preferencesKey;
    auto status = RegGetValueW(HKEY_CURRENT_USER, source, key, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size);
    if (status == ERROR_FILE_NOT_FOUND) {
        source = previousPreferencesKey;
        status = RegGetValueW(HKEY_CURRENT_USER, source, key, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size);
    }
    if (status != ERROR_SUCCESS || size > 1024 * 1024) return paths;
    std::vector<wchar_t> buffer(size / sizeof(wchar_t) + 2);
    if (RegGetValueW(HKEY_CURRENT_USER, source, key, RRF_RT_REG_MULTI_SZ,
          nullptr, buffer.data(), &size) == ERROR_SUCCESS)
        for (const wchar_t* p = buffer.data(); *p; p += wcslen(p) + 1) paths.emplace_back(p);
    return paths;
}

static void savePaths(wchar_t const* key, Paths const& paths) {
    wstring data;
    for (auto const& path : paths) {
        data += path.wstring();
        data.push_back(0);
    }
    if (data.empty()) data.push_back(0);
    RegSetKeyValueW(HKEY_CURRENT_USER, preferencesKey, key, REG_MULTI_SZ,
        data.c_str(), static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
}

static Listing home(Paths recent) {
    auto downloads = read({known(FOLDERID_Downloads)});
    Listing list;
    std::set<fs::path> seen;
    for (auto const& path : recent) {
        WIN32_FILE_ATTRIBUTE_DATA file{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file) && seen.insert(path).second)
            list.entries.push_back({label(path), path, false, (uint64_t(file.nFileSizeHigh) << 32) | file.nFileSizeLow, file.ftLastWriteTime});
    }
    for (auto& file : downloads.entries)
        if (!file.folder && isArchive(file.path) && seen.insert(file.path).second) list.entries.push_back(std::move(file));
    return list;
}

struct Tab {
    Location place;
    std::vector<Location> back, forward;
    wstring query;
    int column = 0;
    bool descending = false;
    bool flat = false;
};

struct ArchiveJob {
    uint64_t id;
    wstring name;
    wstring source;
    std::vector<wstring> args;
    fs::path folder;
    fs::path destination;
    Location origin;
    std::shared_ptr<WorkFolder> workspace;
    bool changesArchive = false;
};

struct Browser {
    Window window;
    Grid root;
    HWND hwnd{};
    ListView list{nullptr};
    TextBox search{nullptr}, address{nullptr};
    std::vector<Tab> tabs{1};
    size_t current = 0;
    Tab& tab() { return tabs.at(current); }
    Location place() { return tab().place; }
    Listing listing;
    std::vector<size_t> rows;
    Paths pins = loadPaths(L"Pinned"), recent = loadPaths(L"Recent");
    Paths folderHistory = loadPaths(L"FolderHistory");
    uint64_t generation = 0;
    bool loading = false, sidebar = true, changing = false, modal = false;
    ListViewItem outgoingDrag{nullptr};
    struct FileMarquee {
        Grid surface;
        ListView view;
        Border box;
        ScrollViewer scroll;
        Pointer pointer;
        Windows::Foundation::Point anchor, cursor;
        std::set<uint32_t> initial, current;
        std::map<uint32_t, Windows::Foundation::Rect> bounds;
        bool destination, toggle, add, moved;
    };
    struct FileDragPress {
        ListViewItem row;
        std::vector<Entry> items;
        uint64_t viewId;
    };
    std::optional<FileMarquee> marquee;
    std::optional<FileDragPress> dragPress;
    Microsoft::UI::Dispatching::DispatcherQueueTimer marqueeTimer{nullptr};
    bool applyingMarquee = false;
    bool previewOpen = displayPreference(L"PreviewPaneOpen", 0) != 0;
    double previewWidth = displayPreference(L"PreviewPaneWidth", 0);
    static constexpr double minimumPreviewWidth = 286;
    static constexpr double minimumFileListWidth = 280;
    struct PreviewResize {
        uint32_t pointer;
        double startX;
        double startWidth;
        bool changed = false;
    };
    std::optional<PreviewResize> previewResize;
    bool previewControlsReady = false, settingPreviewControls = false;
    uint64_t previewTicket = 0;
    std::optional<Entry> paneEntry;
    std::optional<PreviewData> paneData;
    Windows::Data::Pdf::PdfDocument panePdf{nullptr};
    uint32_t panePage = 0;
    void setSidebar(bool visible) {
        sidebar = visible;
        saveDisplayPreference(L"Sidebar", visible);
        layout();
    }
    unsigned jobs = 0;
    std::shared_ptr<ArchiveProcess> activeProcess;
    winrt::handle utilityCancel;
    std::vector<std::shared_ptr<WorkFolder>> externalFiles;
    std::deque<ArchiveJob> pending;
    bool cancelRequested = false;
    wstring feedback;
    bool split = false;
    bool comfortable = displayPreference(L"ComfortableRows", 0) != 0;
    bool showTypeColumn = displayPreference(L"ShowTypeColumn", 0) != 0;
    int listingView = std::clamp(static_cast<int>(displayPreference(L"ListingView", 3)), 0, 3);
    int timeDisplay = std::clamp(static_cast<int>(displayPreference(L"TimeDisplay", 0)), 0, 3);
    bool showHidden = displayPreference(L"ShowHidden", 0) != 0;
    bool autoRefresh = displayPreference(L"AutoRefresh", 0) != 0;
    bool showParent = displayPreference(L"ShowParent", 0) != 0;
    bool showGrid = displayPreference(L"ShowGridLines", 0) != 0;
    bool fullRow = displayPreference(L"FullRowSelection", 1) != 0;
    Media::SolidColorBrush selectedRow = brush(0x27364A);
    Media::SolidColorBrush selectedRowPointer = brush(0x2E415B);
    Media::SolidColorBrush selectedRowPressed = brush(0x263347);
    Media::SolidColorBrush selectedName = brush(0x8FC2FF);
    Media::SolidColorBrush transparentRow{Windows::UI::Color{}};
    bool useFileIcons = displayPreference(L"UseFileIcons", 0) != 0;
    bool useCodeIcons = displayPreference(L"UseCodeFileIcons", 1) != 0;
    bool singleClick = displayPreference(L"SingleClick", 0) != 0;
    bool alternativeSelection = displayPreference(L"AlternativeSelection", 0) != 0;
    bool showSystemMenu = displayPreference(L"ShowSystemMenu", 1) != 0;
    bool showArchiveToolbar = displayPreference(L"ShowArchiveToolbar", 1) != 0;
    bool showNavigationToolbar = displayPreference(L"ShowNavigationToolbar", 1) != 0;
    bool largeButtons = displayPreference(L"LargeToolbarButtons", 0) != 0;
    bool toolbarLabels = displayPreference(L"ToolbarLabels", 1) != 0;
    std::map<wstring, Media::ImageSource> fileIcons;
    enum class SettingsPage { appearance, fileManager, archives, windows, tools, shortcuts };
    Window settingsWindow{nullptr};
    NavigationView settingsNavigation{nullptr};
    Microsoft::UI::Dispatching::DispatcherQueueTimer refreshTimer{nullptr};
    FILETIME refreshStamp{};
    double columnWidths[3]{columnDefaults[0], columnDefaults[1], columnDefaults[2]};
    double renderedWidths[3]{0, columnDefaults[1], columnDefaults[2]};
    struct ColumnDrag {
        int index;
        uint32_t pointer;
        double startX;
        double startWidth;
    };
    std::optional<ColumnDrag> columnDrag;
    fs::path destinationDir;
    Listing destinationItems;
    uint64_t destinationId = 0;
    std::map<uint64_t, wstring> activity;
    uint64_t nextJob = 0;
    StackPanel jobPanel{nullptr};

    template<class T> T get(wchar_t const* name) const { return root.FindName(name).as<T>(); }
    Button button(wchar_t const* name) const { return get<Button>(name); }
    TextBlock field(wchar_t const* name) const { return get<TextBlock>(name); }
    Style style(wchar_t const* key) { return root.Resources().Lookup(box_value(hstring(key))).as<Style>(); }
    StackPanel panel(wchar_t const* name) const { return get<StackPanel>(name); }

    Button control(wchar_t const* key, std::function<void()> action) {
        Button b;
        b.Style(style(key));
        b.Click([action](auto&&, auto&&) { action(); });
        return b;
    }

    void sidebarItem(wstring const& name, wchar_t glyph, Location where, unsigned color = 0xA6B7CD) {
        bool active = where == place();
        auto b = control(L"Nav", [this, where] { navigate(where); });
        b.MinHeight(comfortable ? 34 : 27);
        b.HorizontalAlignment(HorizontalAlignment::Stretch);
        b.HorizontalContentAlignment(HorizontalAlignment::Left);
        if (active) b.Background(brush(0x283B5B));
        StackPanel line;
        line.Orientation(Orientation::Horizontal);
        line.Spacing(12);
        line.Children().Append(icon(glyph, active ? 0x8EC0FF : color, 17));
        auto caption = text(name, active ? 0xC3DEFF : 0xD0D7E3);
        caption.MaxWidth(137);
        line.Children().Append(caption);
        b.Content(line);
        Automation::AutomationProperties::SetName(b, name);
        ToolTipService::SetToolTip(b, box_value(where.disk.empty() ? name : where.disk.wstring()));
        panel(L"Places").Children().Append(b);
    }

    void group(wchar_t const* name) {
        auto heading = text(name, 0x95A1B5);
        heading.Style(style(L"Heading"));
        if (comfortable) heading.Margin({9, 15, 0, 5});
        panel(L"Places").Children().Append(heading);
    }

    void places() {
        panel(L"Places").Children().Clear();
        sidebarItem(L"Home", 0xE80F, {});
        group(L"Quick access");
        sidebarItem(L"Desktop", 0xE7F4, {known(FOLDERID_Desktop)}, 0x94B9FA);
        sidebarItem(L"Downloads", 0xE896, {known(FOLDERID_Downloads)}, 0x69D6B3);
        sidebarItem(L"Documents", 0xE8A5, {known(FOLDERID_Documents)}, 0x97BDF3);
        sidebarItem(L"Pictures", 0xE91B, {known(FOLDERID_Pictures)}, 0xC5A6FE);
        sidebarItem(L"Music", 0xE189, {known(FOLDERID_Music)}, 0xF097AE);
        if (!pins.empty()) group(L"Pinned");
        for (auto const& path : pins) sidebarItem(label(path), 0xE718, {path, isArchive(path)});
        group(L"This PC");
        DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) if ((drives >> i) & 1) {
            wstring path = L"A:\\";
            path[0] += wchar_t(i);
            auto drive = GetDriveTypeW(path.c_str());
            if (drive == DRIVE_FIXED || drive == DRIVE_REMOVABLE || drive == DRIVE_REMOTE)
                sidebarItem((drive == DRIVE_FIXED ? L"Local disk (" : L"Drive (") + path.substr(0,2) + L")", 0xEDA2, {path});
        }
        bool pinned = std::find(pins.begin(), pins.end(), place().disk) != pins.end();
        button(L"Pin").Foreground(brush(pinned ? 0x80BFFF : 0xE6E9F0));
        button(L"Pin").IsEnabled(!place().disk.empty() && !place().nested);
    }

    void togglePin() {
        auto path = place().disk;
        if (path.empty() || place().nested) return;
        if (!std::erase(pins, path)) pins.insert(pins.begin(), path);
        savePaths(L"Pinned", pins);
        places();
    }

    void drawTabs() {
        auto bar = panel(L"Tabs");
        bar.Children().Clear();
        for (size_t i = 0; i < tabs.size(); ++i) {
            auto location = tabs[i].place;
            StackPanel stack;
            stack.Orientation(Orientation::Horizontal);
            stack.CornerRadius({8,8,8,8});
            if (i == current) stack.Background(brush(0x292D36));
            auto b = control(L"Tool", [this, i] { if (current != i) { current = i; refresh(); } });
            StackPanel header;
            header.Orientation(Orientation::Horizontal);
            header.Spacing(6);
            header.Children().Append(icon(location.disk.empty() ? 0xE80F : location.archive ? 0xF012 : 0xE8B7,
                i == current ? 0x83B8FF : 0xAAB4C5));
            auto name = text(title(location));
            name.MaxWidth(169);
            header.Children().Append(name);
            b.Content(header);
            Automation::AutomationProperties::SetName(b, title(location));
            if (i == current) Automation::AutomationProperties::SetAutomationId(b, L"Title");
            ToolTipService::SetToolTip(b, box_value(title(location)));
            stack.Children().Append(b);
            if (tabs.size() > 1) {
                auto close = control(L"Tool", [this, i] { closeTab(i); });
                Automation::AutomationProperties::SetName(close, L"Close tab");
                close.Content(icon(0xE711, 0xAEB8C9, 11));
                ToolTipService::SetToolTip(close, box_value(L"Close tab"));
                stack.Children().Append(close);
            }
            bar.Children().Append(stack);
            if (i == current) stack.Loaded([](auto const& sender, auto&&) { sender.template as<FrameworkElement>().StartBringIntoView(); });
        }
    }

    void newTab(Location to = {}) {
        tabs.push_back({to});
        current = tabs.size() - 1;
        refresh();
    }
    void closeTab(size_t i) {
        if (tabs.size() == 1) { window.Close(); return; }
        tabs.erase(tabs.begin() + i);
        if (current > i || current == tabs.size()) --current;
        refresh();
    }
    void navigate(Location to) {
        auto& t = tab();
        if (to != t.place) {
            t.back.push_back(t.place);
            t.forward.clear();
            t.place = std::move(to);
            t.query.clear();
        }
        refresh();
    }
    void history(bool back) {
        auto& t = tab();
        auto& from = back ? t.back : t.forward;
        if (from.empty()) return;
        (back ? t.forward : t.back).push_back(t.place);
        t.place = from.back();
        from.pop_back();
        t.query.clear();
        refresh();
    }
    void up() {
        auto p = place();
        if (!p.inner.empty()) p.inner = p.inner.parent_path();
        else if (p.nested) p = p.nested->parent;
        else p = {p.disk == p.disk.root_path() ? fs::path{} : p.disk.parent_path()};
        navigate(p);
    }

    void crumbs() {
        auto bar = panel(L"Crumbs");
        bar.Children().Clear();
        auto add = [&](wstring const& name, Location to) {
            if (bar.Children().Size()) bar.Children().Append(icon(0xE76C, 0x8290A5, 10));
            auto link = control(L"Tool", [this, to] { navigate(to); });
            auto caption = text(name);
            caption.MaxWidth(200);
            link.Content(caption);
            bar.Children().Append(link);
        };
        auto p = place();
        if (p.disk.empty()) add(L"Home", {});
        else {
            std::vector<Location> chain;
            while (p.nested) {
                chain.push_back(p);
                p = p.nested->parent;
            }
            chain.push_back(p);
            fs::path path = p.disk.root_path();
            add(path.root_name().wstring(), {path});
            for (auto const& piece : p.disk.relative_path()) {
                path /= piece;
                if (p.archive && path == p.disk) {
                    auto archiveRoot = p;
                    archiveRoot.inner.clear();
                    add(piece.wstring(), archiveRoot);
                } else add(piece.wstring(), {path});
            }
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                auto view = *it;
                view.inner.clear();
                if (view.nested) add(view.nested->name, view);
                for (auto const& piece : it->inner) {
                    view.inner /= piece;
                    add(piece.wstring(), view);
                }
            }
        }
        bar.Children().GetAt(bar.Children().Size()-1).as<FrameworkElement>().Loaded(
            [](auto const& sender, auto&&) { sender.template as<FrameworkElement>().StartBringIntoView(); });
        button(L"Back").IsEnabled(!tab().back.empty());
        button(L"Forward").IsEnabled(!tab().forward.empty());
        button(L"Up").IsEnabled(!p.disk.empty());
    }

    void editPath(bool edit) {
        show(get<Border>(L"CrumbBar"), !edit);
        show(address, edit);
        if (edit) {
            address.Text(archiveSource(place()).wstring());
            address.Focus(FocusState::Programmatic);
            address.SelectAll();
        }
    }

    fire_and_forget refresh() {
        auto id = ++generation;
        auto where = place();
        where.flat = tab().flat;
        where.showHidden = showHidden;
        WIN32_FILE_ATTRIBUTE_DATA stamp{};
        refreshStamp = GetFileAttributesExW(where.disk.c_str(), GetFileExInfoStandard, &stamp)
            ? stamp.ftLastWriteTime : FILETIME{};
        auto historyCopy = recent;
        changing = true;
        search.Text(tab().query);
        editPath(false);
        crumbs();
        drawTabs();
        places();
        changing = false;
        loading = true;
        feedback.clear();
        listing = {};
        window.Title(title(where) + L"  \u2014  QuinZip");
        get<ProgressRing>(L"Spinner").IsActive(true);
        render();
        apartment_context ui;
        co_await resume_background();
        auto data = where.disk.empty() ? home(std::move(historyCopy)) : read(where);
        co_await ui;
        if (generation != id) co_return;
        listing = std::move(data);
        if (showParent && !where.disk.empty() && (where.archive || where.disk != where.disk.root_path())) {
            Entry parent{L"..", {}, true};
            parent.parent = true;
            listing.entries.insert(listing.entries.begin(), std::move(parent));
        }
        loading = false;
        get<ProgressRing>(L"Spinner").IsActive(false);
        if (where.archive && !where.nested && listing.error.empty()) {
            std::erase(recent, where.disk);
            recent.insert(recent.begin(), where.disk);
            if (recent.size() > 25) recent.resize(25);
            savePaths(L"Recent", recent);
        } else if (!where.archive && !where.disk.empty() && listing.error.empty() &&
            (folderHistory.empty() || folderHistory.front() != where.disk)) {
            std::erase(folderHistory, where.disk);
            folderHistory.insert(folderHistory.begin(), where.disk);
            if (folderHistory.size() > 64) folderHistory.resize(64);
            savePaths(L"FolderHistory", folderHistory);
        }
        render();
    }

    void applyRowLayout(FrameworkElement const& item, Grid const& grid, bool right) {
        const bool large = !right && listingView == 0;
        const bool details = right || listingView == 3;
        auto height = large ? 68.0 : comfortable ? 36.0 : 25.0;
        item.MinHeight(height);
        grid.Height(height);
        auto cells = grid.Children();
        auto iconCell = cells.GetAt(0).as<Grid>();
        auto glyph = iconCell.Children().GetAt(0).as<FontIcon>();
        auto image = iconCell.Children().GetAt(1).as<Image>();
        glyph.FontSize(large ? 30 : comfortable ? 17 : 14);
        iconCell.HorizontalAlignment(large ? HorizontalAlignment::Center : HorizontalAlignment::Left);
        image.Width(large ? 30 : 16);
        image.Height(large ? 30 : 16);
        if (iconCell.Children().Size() > 2) {
            auto code = iconCell.Children().GetAt(2).as<Viewbox>();
            code.Width(large ? 36 : 18);
            code.Height(large ? 36 : 18);
        }
        auto name = cells.GetAt(1).as<TextBlock>();
        auto row = item.as<ListViewItem>();
        name.TextAlignment(large ? TextAlignment::Center : TextAlignment::Left);
        if (large && grid.RowDefinitions().Size() == 0) {
            RowDefinition iconRow;
            iconRow.Height({42, GridUnitType::Pixel});
            grid.RowDefinitions().Append(iconRow);
            grid.RowDefinitions().Append(RowDefinition());
        } else if (!large) grid.RowDefinitions().Clear();
        Grid::SetColumnSpan(iconCell, large ? 2 : 1);
        Grid::SetColumn(name, large ? 0 : 1);
        Grid::SetColumnSpan(name, large ? 2 : 1);
        Grid::SetRow(name, large ? 1 : 0);
        row.Padding({0, 0, details ? 28.0 : 0.0, 0});
        if (Media::VisualTreeHelper::GetChildrenCount(row) > 0)
            if (auto presenter = Media::VisualTreeHelper::GetChild(row, 0).try_as<Primitives::ListViewItemPresenter>()) {
                presenter.SelectedBackground(fullRow ? selectedRow : transparentRow);
                presenter.SelectedPointerOverBackground(fullRow ? selectedRowPointer : transparentRow);
                presenter.SelectedPressedBackground(fullRow ? selectedRowPressed : transparentRow);
            }
        updateRowSelection(row, grid);
        grid.BorderThickness({0, 0, 0, details && showGrid ? 1.0 : 0.0});
        if (showGrid) grid.BorderBrush(brush(0x343944));
        auto columns = grid.ColumnDefinitions();
        columns.GetAt(0).Width({large ? 0 : comfortable ? 27.0 : 24.0, GridUnitType::Pixel});
        columns.GetAt(2).Width({!details || right ? 0.0 : renderedWidths[0], GridUnitType::Pixel});
        columns.GetAt(3).Width({!details ? 0.0 : right ? 77.0 : renderedWidths[1], GridUnitType::Pixel});
        columns.GetAt(4).Width({!details || right ? 0.0 : renderedWidths[2], GridUnitType::Pixel});
        show(cells.GetAt(2), details && !right && showTypeColumn);
        show(cells.GetAt(3), details);
        show(cells.GetAt(4), details && !right);
    }

    void updateRowSelection(ListViewItem const& row, Grid const& grid) {
        const auto cells = grid.Children();
        const bool selected = row.IsSelected();
        show(cells.GetAt(5).as<Border>(), selected);
        auto name = cells.GetAt(1).as<TextBlock>();
        if (selected && !fullRow) name.Foreground(selectedName);
        else name.ClearValue(TextBlock::ForegroundProperty());
    }

    void updateVisibleSelection(ListView const& view) {
        const auto itemsPanel = view.ItemsPanelRoot();
        if (!itemsPanel) return;
        for (auto child : itemsPanel.Children())
            if (auto row = child.try_as<ListViewItem>())
                if (auto grid = row.ContentTemplateRoot().try_as<Grid>()) updateRowSelection(row, grid);
    }

    void updateVisibleRows(ListView const& view, bool right) {
        auto itemsPanel = view.ItemsPanelRoot();
        if (!itemsPanel) return;
        for (auto child : itemsPanel.Children()) {
            if (auto item = child.try_as<ListViewItem>())
                if (auto grid = item.ContentTemplateRoot().try_as<Grid>())
                    applyRowLayout(item, grid, right);
        }
    }

    void layoutColumns() {
        auto header = get<Grid>(L"FileColumns");
        // Protect the flexible name column as the window or destination pane narrows.
        auto available = std::max(0.0, header.ActualWidth() - 148);
        auto reserved = columnMinimums[1] + columnMinimums[2];
        auto requested = columnWidths[1] + columnWidths[2];
        if (showTypeColumn) {
            reserved += columnMinimums[0];
            requested += columnWidths[0];
        }
        const auto scale = requested > reserved
            ? std::clamp((available - reserved) / (requested - reserved), 0.0, 1.0) : 0.0;
        for (int i = 0; i < 3; ++i) {
            renderedWidths[i] = i == 0 && !showTypeColumn
                ? 0.0 : columnMinimums[i] + (columnWidths[i] - columnMinimums[i]) * scale;
            header.ColumnDefinitions().GetAt(i + 1).Width({renderedWidths[i], GridUnitType::Pixel});
        }
        show(button(L"Sort1"), showTypeColumn);
        show(get<Grid>(L"Resize1"), showTypeColumn);
        updateVisibleRows(list, false);
    }

    void connectColumnGrip(Grid const& header, Grid const& grip, int index) {
        auto headerRef = make_weak(header);
        grip.PointerEntered([](auto&&, auto&&) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); });
        grip.PointerPressed([this, headerRef, index](auto const& sender, PointerRoutedEventArgs const& e) {
            auto parent = headerRef.get();
            if (columnDrag || !parent) return;
            auto point = e.GetCurrentPoint(parent);
            if (point.Properties().IsRightButtonPressed()) return;
            if (sender.template as<UIElement>().CapturePointer(e.Pointer())) {
                columnDrag = ColumnDrag{index, e.Pointer().PointerId(), point.Position().X, renderedWidths[index]};
                e.Handled(true);
            }
        });
        grip.PointerMoved([this, headerRef, index](auto&&, PointerRoutedEventArgs const& e) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            auto parent = headerRef.get();
            if (!parent || !columnDrag || columnDrag->index != index ||
                columnDrag->pointer != e.Pointer().PointerId()) return;
            auto delta = columnDrag->startX - e.GetCurrentPoint(parent).Position().X;
            columnWidths[index] = std::clamp(columnDrag->startWidth + delta, columnMinimums[index], 450.0);
            layoutColumns();
            e.Handled(true);
        });
        grip.PointerReleased([this](auto const& sender, PointerRoutedEventArgs const& e) {
            if (!columnDrag || columnDrag->pointer != e.Pointer().PointerId()) return;
            sender.template as<UIElement>().ReleasePointerCapture(e.Pointer());
            e.Handled(true);
        });
        grip.PointerCaptureLost([this, index](auto&&, PointerRoutedEventArgs const& e) {
            if (!columnDrag || columnDrag->index != index ||
                columnDrag->pointer != e.Pointer().PointerId()) return;
            saveDisplayPreference(columnPreferences[index], static_cast<DWORD>(columnWidths[index] + 0.5));
            columnDrag.reset();
        });
    }

    void showColumnOptions() {
        MenuFlyout menu;
        auto typeColumn = ToggleMenuFlyoutItem();
        typeColumn.Text(L"Type");
        typeColumn.IsChecked(showTypeColumn);
        Automation::AutomationProperties::SetAutomationId(typeColumn, L"ShowTypeColumn");
        typeColumn.Click([this](auto const& sender, auto&&) {
            showTypeColumn = sender.template as<ToggleMenuFlyoutItem>().IsChecked();
            saveDisplayPreference(L"ShowTypeColumn", showTypeColumn);
            layoutColumns();
        });
        menu.Items().Append(typeColumn);
        MenuFlyoutItem reset;
        reset.Text(L"Reset column widths");
        reset.Click([this](auto&&, auto&&) {
            for (int i = 0; i < 3; ++i) {
                columnWidths[i] = columnDefaults[i];
                saveDisplayPreference(columnPreferences[i], static_cast<DWORD>(columnWidths[i]));
            }
            layoutColumns();
        });
        menu.Items().Append(reset);
        menu.ShowAt(button(L"ColumnOptions"));
    }

    void setDensity(bool roomy) {
        comfortable = roomy;
        saveDisplayPreference(L"ComfortableRows", comfortable);
        auto height = comfortable ? 34.0 : 27.0;
        button(L"Tools").MinHeight(height);
        button(L"Settings").MinHeight(height);
        places();
        updateVisibleRows(list, false);
        updateVisibleRows(get<ListView>(L"DestList"), true);
    }

    wstring archiveStats() const {
        if (listing.format.empty()) return listing.error;
        auto format = listing.format;
        if (_wcsicmp(format.c_str(), L"zip") == 0) format = L"ZIP";
        wstring stats = format + L"  \u00b7  " + bytes(listing.packed) + L" packed  \u00b7  " +
            bytes(listing.unpacked) + L" unpacked";
        if (listing.unpacked) {
            const auto saved = std::max(0.0, 100.0 * (1.0 - double(listing.packed) / listing.unpacked));
            stats += L"  \u00b7  " + std::to_wstring(int(saved + 0.5)) + L"% saved";
        }
        if (listing.encrypted) stats += L"  \u00b7  Encrypted";
        return stats;
    }

    void fillRow(ContainerContentChangingEventArgs const& args, bool right = false) {
        auto idx = (size_t)args.ItemIndex();
        if (args.InRecycleQueue() || idx >= (right ? destinationItems.entries.size() : rows.size())) return;
        auto row = args.ItemContainer().try_as<ListViewItem>();
        auto grid = row ? row.ContentTemplateRoot().try_as<Grid>() : nullptr;
        if (!grid) return;
        if (!row.Tag()) {
            row.AddHandler(UIElement::PointerPressedEvent(),
                box_value(PointerEventHandler([this, right](auto const& sender, auto const& e) {
                    rememberDragSelection(sender.template as<ListViewItem>(), e, right);
                })), true);
            row.DragStarting([this, right](auto const& sender, auto const& event) {
                startFileDrag(sender.template as<ListViewItem>(), event, right);
            });
            row.DropCompleted([this](auto const& sender, auto const& event) {
                if (outgoingDrag != sender) return;
                outgoingDrag = nullptr;
                feedback = event.DropResult() == DataPackageOperation::Copy
                    ? L"Selection handed to the drop destination." : L"No destination accepted the drop.";
                update();
            });
            row.Tag(box_value(true));
        }
        row.CanDrag(true);
        auto controls = grid.Children();
        auto const& item = right ? destinationItems.entries[idx] : listing.entries[rows[idx]];
        setRowIcon(controls.GetAt(0).as<Grid>(), item);
        auto set = [controls](int i, wstring const& value) { controls.GetAt(i).as<TextBlock>().Text(value); };
        set(1, !item.parent && !right && tab().flat
            ? (place().archive ? archiveRelative(place(), item.path) : item.path.lexically_relative(place().disk)).wstring()
            : item.name);
        set(2, type(item));
        set(3, item.folder && (right || !place().archive) ? L"\u2014" : bytes(item.size));
        set(4, when(item.modified, timeDisplay));
        applyRowLayout(args.ItemContainer(), grid, right);
        ToolTipService::SetToolTip(grid, box_value(item.path.wstring()));
        Automation::AutomationProperties::SetName(args.ItemContainer(), item.name);
        args.Handled(true);
    }

    void render() {
        if (marquee && !marquee->destination) finishMarquee();
        dragPress.reset();
        changing = true;
        list.ItemsSource(nullptr);
        rows.clear();
        auto const& t = tab();
        for (size_t i = 0; i < listing.entries.size(); ++i)
            if (t.query.empty() || StrStrIW(listing.entries[i].name.c_str(), t.query.c_str())) rows.push_back(i);
        if (t.column >= 0) std::sort(rows.begin(), rows.end(), [&](size_t a, size_t b) {
            auto const& x = listing.entries[a];
            auto const& y = listing.entries[b];
            if (x.parent != y.parent) return x.parent;
            if (x.folder != y.folder) return x.folder;
            int diff = 0;
            if (t.column == 1) diff = StrCmpLogicalW(type(x).c_str(), type(y).c_str());
            if (t.column == 2) diff = (x.size > y.size) - (x.size < y.size);
            if (t.column == 3) diff = CompareFileTime(&x.modified, &y.modified);
            if (!diff) diff = StrCmpLogicalW(x.name.c_str(), y.name.c_str());
            return t.descending ? diff > 0 : diff < 0;
        });
        std::vector<Windows::Foundation::IInspectable> ids;
        ids.reserve(rows.size());
        for (uint32_t i = 0; i < rows.size(); ++i) ids.push_back(box_value(i));
        list.ItemsSource(single_threaded_vector(std::move(ids)));
        wchar_t const* names[] = {L"Name", L"Type", L"Size", L"Date modified"};
        for (int i = 0; i < 4; ++i) {
            wstring caption = names[i];
            if (t.column == i) caption += t.descending ? L"  \u2193" : L"  \u2191";
            button((L"Sort" + std::to_wstring(i)).c_str()).Content(box_value(caption));
        }
        show(panel(L"Empty"), !loading && rows.empty());
        show(button(L"UnlockArchive"), !loading && listing.needsPassword);
        field(L"EmptyText").Text(!listing.error.empty() ? listing.error :
            !t.query.empty() ? L"No items match your search." :
            t.place.disk.empty() ? L"Open an archive or drop files here to get started." : L"This folder is empty.");
        changing = false;
        update();
        if (previewVisible()) loadPreview();
    }

    std::vector<Entry> selected() {
        std::vector<Entry> result;
        for (auto const& item : list.SelectedItems()) {
            size_t index = unbox_value<uint32_t>(item);
            if (index < rows.size() && !listing.entries[rows[index]].parent) result.push_back(listing.entries[rows[index]]);
        }
        return result;
    }

    std::vector<Entry> selectedForDrag(ListViewItem const& row, bool destination);
    void rememberDragSelection(ListViewItem const&, PointerRoutedEventArgs const&, bool destination);
    void connectMarquee(Grid const&, ListView const&, Border const&, bool destination);
    void beginMarquee(Grid const&, ListView const&, Border const&, PointerRoutedEventArgs const&, bool destination);
    void updateMarquee(bool scrollAtEdge);
    void applyMarqueeSelection(std::set<uint32_t> const&);
    void finishMarquee(bool restore = false);

    fs::path target() {
        if (place().archive) return place().disk;
        auto chosen = selected();
        if (chosen.size() == 1 && !chosen[0].folder && isArchive(chosen[0].path)) return chosen[0].path;
        return {};
    }

    void update() {
        if (changing) return;
        auto chosen = selected();
        bool available = !loading && (place().archive || (chosen.size() == 1 && !chosen.front().folder && isArchive(chosen.front().path)));
        button(L"Add").IsEnabled(true);
        button(L"Extract").IsEnabled(available);
        button(L"Test").IsEnabled(available);
        button(L"Transfer").Content(box_value(place().archive ? L"Extract here" : L"Copy here"));
        button(L"Transfer").IsEnabled(!loading && destinationItems.error.empty() && !destinationDir.empty()
            && (place().archive ? available : (!chosen.empty() && destinationDir != place().disk)));
        button(L"Details").IsEnabled(!chosen.empty() || place().archive);
        field(L"Activity").Text(!pending.empty() ? std::to_wstring(pending.size()) + L" queued" : jobs ? L"Active" : L"Ready");
        show(field(L"Status"), !jobs);
        auto stats = field(L"ArchiveStats");
        const bool hasStats = !jobs && !loading && place().archive && !listing.format.empty() && listing.error.empty();
        show(stats, hasStats);
        if (hasStats) {
            auto summary = archiveStats();
            stats.Text(summary);
            ToolTipService::SetToolTip(stats, box_value(summary));
        }
        show(get<Grid>(L"ActiveJob"), jobs != 0);
        wstring status = std::to_wstring(rows.size()) + (rows.size() == 1 ? L" item" : L" items");
        if (!chosen.empty()) {
            uint64_t total = 0;
            for (auto const& item : chosen) total += item.size;
            status += L"   \u00b7   " + std::to_wstring(chosen.size()) + L" selected";
            if (total) status += L"   \u00b7   " + bytes(total);
        }
        auto footer = field(L"Status");
        footer.Text(feedback.empty() ? status : feedback);
        ToolTipService::SetToolTip(footer, box_value(footer.Text()));
    }

    void openPath(fs::path file) {
        if (file.empty()) return;
        std::error_code ec;
        file = fs::absolute(file, ec).lexically_normal();
        if (!ec && fs::is_directory(file, ec)) {
            if (file != file.root_path() && file.filename().empty()) file = file.parent_path();
            navigate({file});
        } else if (!ec && fs::is_regular_file(file, ec)) {
            if (isArchive(file)) navigate({file, true});
            else if ((INT_PTR)ShellExecuteW(hwnd, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
                info(L"Open file", L"Windows could not open this file.");
        } else info(L"Location unavailable", L"Check the path and try again.");
    }

    void openSelection() {
        const auto index = static_cast<size_t>(list.SelectedIndex());
        if (index < rows.size() && listing.entries[rows[index]].parent) { up(); return; }
        auto chosen = selected();
        if (chosen.size() != 1) return;
        activateEntry(chosen.front());
    }

    void activateEntry(Entry const& item) {
        if (item.parent) { up(); return; }
        if (!place().archive) openPath(item.path);
        else if (item.folder) {
            auto destination = place();
            destination.inner = item.path;
            navigate(std::move(destination));
        } else if (isArchive(item.path)) browseNested(item);
        else showPreviewPane(true);
    }

    void previewSelection(bool useConfiguredViewer = false) {
        auto items = selected();
        if (items.size() != 1 || items.front().folder) return;
        if (useConfiguredViewer && !loadPaths(L"FileViewer").empty()) useExternalFile(false, true);
        else showPreviewPane(true);
    }

    void resetPreview(wstring const& message = L"Select one file to preview it.") {
        paneData.reset();
        panePdf = nullptr;
        get<Image>(L"PreviewVisual").Source(nullptr);
        show(get<Image>(L"PreviewVisual"), false);
        show(get<RichEditBox>(L"PreviewText"), false);
        show(get<Grid>(L"PreviewControls"), false);
        show(button(L"PreviewWindow"), false);
        show(button(L"PreviewUnlock"), false);
        show(button(L"PreviewPrevPage"), false);
        show(button(L"PreviewNextPage"), false);
        field(L"PreviewStatus").Text(L"");
        field(L"PreviewMessage").Text(message);
        show(panel(L"PreviewEmpty"), true);
    }

    bool previewVisible() const { return previewOpen && !split; }

    double limitPreviewWidth(double width) const {
        const auto available = get<Grid>(L"BrowserPanes").ActualWidth() - get<ContentControl>(L"PreviewDivider").Width();
        const auto maximum = std::max(minimumPreviewWidth, available - minimumFileListWidth);
        return std::clamp(width, minimumPreviewWidth, maximum);
    }

    void layoutPreviewWidth() {
        if (!previewVisible()) return;
        const auto windowWidth = root.ActualWidth();
        const auto defaultWidth = windowWidth > 1160 ? 382.0 : windowWidth > 950 ? 320.0 : minimumPreviewWidth;
        get<Grid>(L"PreviewPane").Width(limitPreviewWidth(previewWidth > 0 ? previewWidth : defaultWidth));
    }

    void connectPreviewDivider() {
        auto divider = get<ContentControl>(L"PreviewDivider");
        auto grip = get<Border>(L"PreviewGrip");
        auto idle = grip.Background();
        auto active = selectedName;
        auto resizeCursor = LoadCursorW(nullptr, IDC_SIZEWE);
        divider.PointerEntered([grip, active, resizeCursor](auto&&, auto&&) {
            grip.Background(active);
            SetCursor(resizeCursor);
        });
        divider.PointerExited([this, grip, idle](auto&&, auto&&) {
            if (!previewResize) grip.Background(idle);
        });
        divider.PointerPressed([this](auto const& sender, PointerRoutedEventArgs const& e) {
            auto point = e.GetCurrentPoint(root);
            if (previewResize || !point.IsInContact() || point.Properties().IsRightButtonPressed() ||
                (point.PointerDeviceType() == Microsoft::UI::Input::PointerDeviceType::Mouse &&
                    !point.Properties().IsLeftButtonPressed())) return;
            if (sender.template as<ContentControl>().CapturePointer(e.Pointer())) {
                previewResize = PreviewResize{e.Pointer().PointerId(), point.Position().X, get<Grid>(L"PreviewPane").ActualWidth()};
                e.Handled(true);
            }
        });
        divider.PointerMoved([this, resizeCursor](auto&&, PointerRoutedEventArgs const& e) {
            SetCursor(resizeCursor);
            if (!previewResize || previewResize->pointer != e.Pointer().PointerId()) return;
            const auto requested = previewResize->startWidth + previewResize->startX - e.GetCurrentPoint(root).Position().X;
            const auto next = limitPreviewWidth(requested);
            if (next != get<Grid>(L"PreviewPane").Width()) {
                previewWidth = next;
                previewResize->changed = true;
                layoutPreviewWidth();
            }
            e.Handled(true);
        });
        divider.PointerReleased([this](auto const& sender, PointerRoutedEventArgs const& e) {
            if (!previewResize || previewResize->pointer != e.Pointer().PointerId()) return;
            sender.template as<ContentControl>().ReleasePointerCapture(e.Pointer());
            e.Handled(true);
        });
        divider.PointerCaptureLost([this, grip, idle](auto&&, PointerRoutedEventArgs const& e) {
            if (!previewResize || previewResize->pointer != e.Pointer().PointerId()) return;
            if (previewResize->changed) saveDisplayPreference(L"PreviewPaneWidth", static_cast<DWORD>(previewWidth + 0.5));
            previewResize.reset();
            grip.Background(idle);
        });
        divider.KeyDown([this](auto&&, KeyRoutedEventArgs const& e) {
            if (e.Key() != Key::Left && e.Key() != Key::Right) return;
            const auto width = get<Grid>(L"PreviewPane").Width();
            const auto next = limitPreviewWidth(width + (e.Key() == Key::Left ? 24 : -24));
            if (next != width) {
                previewWidth = next;
                layoutPreviewWidth();
                saveDisplayPreference(L"PreviewPaneWidth", static_cast<DWORD>(previewWidth + 0.5));
            }
            e.Handled(true);
        });
        get<Grid>(L"BrowserPanes").SizeChanged([this](auto&&, auto&&) { layoutPreviewWidth(); });
    }

    void updatePreviewPane() {
        layout();
        if (previewVisible()) loadPreview();
        else {
            ++previewTicket;
            paneEntry.reset();
            resetPreview();
        }
    }

    void showPreviewPane(bool open) {
        if (open) split = false;
        if (open != previewOpen) {
            previewOpen = open;
            saveDisplayPreference(L"PreviewPaneOpen", previewOpen);
        }
        updatePreviewPane();
    }

    void applyPaneText(PaneText const& formatted) {
        if (formatted.rtf.empty()) {
            show(get<RichEditBox>(L"PreviewText"), false);
            field(L"PreviewMessage").Text(L"No readable text in this encoding.");
            show(panel(L"PreviewEmpty"), true);
            return;
        }
        auto editor = get<RichEditBox>(L"PreviewText");
        show(panel(L"PreviewEmpty"), false);
        show(editor, true);
        std::string rtf(formatted.rtf.begin(), formatted.rtf.end());
        com_ptr<IStream> storage;
        storage.attach(SHCreateMemStream(reinterpret_cast<BYTE const*>(rtf.data()), static_cast<UINT>(rtf.size())));
        if (!storage) throw std::bad_alloc();
        Windows::Storage::Streams::IRandomAccessStream stream{nullptr};
        check_hresult(CreateRandomAccessStreamOverStream(storage.get(), BSOS_DEFAULT,
            guid_of<Windows::Storage::Streams::IRandomAccessStream>(), put_abi(stream)));
        editor.IsReadOnly(false);
        try {
            editor.Document().LoadFromStream(Microsoft::UI::Text::TextSetOptions::FormatRtf, stream);
        } catch (...) {
            editor.IsReadOnly(true);
            throw;
        }
        editor.IsReadOnly(true);
        field(L"PreviewStatus").Text(formatted.description);
    }

    void fillPreviewChoices() {
        if (previewControlsReady) return;
        previewControlsReady = true;
        auto syntax = get<ComboBox>(L"PreviewSyntax");
        auto encoding = get<ComboBox>(L"PreviewEncoding");
        for (auto const& name : previewSyntaxChoices()) syntax.Items().Append(box_value(name));
        for (auto const& name : previewEncodingChoices()) encoding.Items().Append(box_value(name));
        syntax.SelectedIndex(0);
        encoding.SelectedIndex(0);
    }

    void changePaneText() {
        if (settingPreviewControls || !paneData || !paneEntry) return;
        try {
            applyPaneText(formatPaneText(hwnd, paneEntry->name, *paneData,
                get<ComboBox>(L"PreviewSyntax").SelectedIndex(), get<ComboBox>(L"PreviewEncoding").SelectedIndex()));
        } catch (...) {
            field(L"PreviewStatus").Text(L"Could not change the text preview.");
        }
    }

    fire_and_forget showPdfPage(uint32_t pageIndex, uint64_t ticket) {
        if (!panePdf || pageIndex >= panePdf.PageCount()) co_return;
        const auto pdf = panePdf;
        panePage = pageIndex;
        try {
            Windows::Storage::Streams::InMemoryRandomAccessStream stream;
            auto page = pdf.GetPage(pageIndex);
            Windows::Data::Pdf::PdfPageRenderOptions settings;
            settings.DestinationWidth(880);
            co_await page.RenderToStreamAsync(stream, settings);
            if (ticket != previewTicket || panePage != pageIndex) co_return;
            stream.Seek(0);
            Media::Imaging::BitmapImage picture;
            co_await picture.SetSourceAsync(stream);
            if (ticket != previewTicket || panePage != pageIndex) co_return;
            auto visual = get<Image>(L"PreviewVisual");
            visual.Source(picture);
            show(visual, true);
            show(panel(L"PreviewEmpty"), false);
            show(button(L"PreviewPrevPage"), true);
            show(button(L"PreviewNextPage"), true);
            button(L"PreviewPrevPage").IsEnabled(pageIndex > 0);
            button(L"PreviewNextPage").IsEnabled(pageIndex + 1 < pdf.PageCount());
            field(L"PreviewStatus").Text(L"Page " + std::to_wstring(pageIndex + 1) + L" of " + std::to_wstring(pdf.PageCount()));
        } catch (...) {
            if (ticket == previewTicket) field(L"PreviewMessage").Text(L"Could not render this PDF page.");
        }
    }

    fire_and_forget loadPreview() {
        if (!previewVisible()) co_return;
        const auto ticket = ++previewTicket;
        paneEntry.reset();
        const auto selection = selected();
        if (loading || selection.size() != 1 || selection.front().folder) {
            field(L"PreviewTitle").Text(L"Preview");
            resetPreview();
            co_return;
        }
        const auto entry = selection.front();
        const auto source = place();
        paneEntry = entry;
        field(L"PreviewTitle").Text(entry.name);
        resetPreview(L"Loading preview\u2026");
        auto ext = entry.path.extension().wstring();
        CharLowerBuffW(ext.data(), static_cast<DWORD>(ext.size()));
        const bool image = ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" ||
            ext == L".gif" || ext == L".webp" || ext == L".tif" || ext == L".tiff" || ext == L".ico" ||
            ext == L".heic" || ext == L".avif";
        const bool pdf = ext == L".pdf";
        apartment_context ui;
        co_await resume_background();
        auto data = readPreview(source, entry, image || pdf ? 32 * 1024 * 1024 : textPreviewLimit);
        co_await ui;
        if (ticket != previewTicket) co_return;
        if (!data.error.empty()) {
            field(L"PreviewMessage").Text(data.needsPassword ? L"Enter the archive password to preview this file." : data.error);
            show(button(L"PreviewUnlock"), data.needsPassword);
            co_return;
        }
        try {
            if ((image || pdf) && !data.truncated) {
                using namespace Windows::Storage::Streams;
                InMemoryRandomAccessStream stream;
                DataWriter writer(stream);
                writer.WriteBytes(data.bytes);
                co_await writer.StoreAsync();
                writer.DetachStream();
                stream.Seek(0);
                if (ticket != previewTicket) co_return;
                if (pdf) {
                    auto document = co_await Windows::Data::Pdf::PdfDocument::LoadFromStreamAsync(stream);
                    if (ticket != previewTicket) co_return;
                    panePdf = document;
                    if (panePdf.PageCount()) showPdfPage(0, ticket);
                    else field(L"PreviewMessage").Text(L"This PDF has no pages.");
                } else {
                    Media::Imaging::BitmapImage picture;
                    picture.DecodePixelWidth(1200);
                    co_await picture.SetSourceAsync(stream);
                    if (ticket != previewTicket) co_return;
                    auto visual = get<Image>(L"PreviewVisual");
                    visual.Source(picture);
                    show(visual, true);
                    show(panel(L"PreviewEmpty"), false);
                    field(L"PreviewStatus").Text(bytes(entry.size));
                }
                co_return;
            }
            if (!image && !pdf) {
                auto formatted = formatPaneText(hwnd, entry.name, data);
                if (!formatted.rtf.empty()) {
                    settingPreviewControls = true;
                    fillPreviewChoices();
                    get<ComboBox>(L"PreviewSyntax").SelectedIndex(0);
                    get<ComboBox>(L"PreviewEncoding").SelectedIndex(0);
                    settingPreviewControls = false;
                    paneData = std::move(data);
                    show(get<Grid>(L"PreviewControls"), true);
                    show(button(L"PreviewWindow"), true);
                    applyPaneText(formatted);
                    co_return;
                }
            }
            if (!source.archive) {
                auto file = co_await Windows::Storage::StorageFile::GetFileFromPathAsync(entry.path.wstring());
                auto thumb = co_await file.GetThumbnailAsync(Windows::Storage::FileProperties::ThumbnailMode::SingleItem, 800);
                if (ticket != previewTicket) co_return;
                if (thumb && thumb.Type() == Windows::Storage::FileProperties::ThumbnailType::Image) {
                    Media::Imaging::BitmapImage picture;
                    co_await picture.SetSourceAsync(thumb);
                    if (ticket != previewTicket) co_return;
                    auto visual = get<Image>(L"PreviewVisual");
                    visual.Source(picture);
                    show(visual, true);
                    show(panel(L"PreviewEmpty"), false);
                    field(L"PreviewStatus").Text(L"Windows thumbnail \u00b7 " + bytes(entry.size));
                    co_return;
                }
            }
        } catch (...) {
            settingPreviewControls = false;
            if (ticket != previewTicket) co_return;
        }
        field(L"PreviewMessage").Text((image || pdf) && data.truncated
            ? L"This document is larger than the 32 MiB preview limit."
            : L"No preview is available for this file.");
        field(L"PreviewStatus").Text(type(entry) + L" \u00b7 " + bytes(entry.size));
    }

    fire_and_forget unlockPane() {
        if (!paneEntry || !place().archive) co_return;
        const auto ticket = previewTicket;
        std::shared_ptr<ArchiveSecret> secret;
        co_await requestArchiveSecret(paneEntry->name, secret);
        if (!secret || ticket != previewTicket) co_return;
        tab().place.secret = std::move(secret);
        loadPreview();
    }

    Windows::Foundation::IAsyncAction requestArchiveSecret(wstring const& title,
        std::shared_ptr<ArchiveSecret>& result) {
        if (modal) co_return;
        modal = true;
        try {
            auto view = dialog(L"Unlock archive", L"Unlock");
            StackPanel body;
            body.Spacing(10);
            body.Children().Append(text(title, 0xACBACE));
            PasswordBox password;
            password.Header(box_value(L"Password"));
            Automation::AutomationProperties::SetAutomationId(password, L"BrowseArchivePassword");
            body.Children().Append(password);
            view.Content(body);
            if (co_await view.ShowAsync() == ContentDialogResult::Primary)
                result = std::make_shared<ArchiveSecret>(wstring(password.Password()));
            password.Password(L"");
        } catch (...) {}
        modal = false;
    }

    fire_and_forget unlockArchive() {
        if (!listing.needsPassword || modal) co_return;
        const auto id = generation;
        std::shared_ptr<ArchiveSecret> password;
        co_await requestArchiveSecret(title(place()), password);
        if (id != generation || !password) co_return;
        tab().place.secret = std::move(password);
        refresh();
    }

    fire_and_forget browseNested(Entry entry, bool inNewTab = false, ArchiveOpenMode mode = ArchiveOpenMode::automatic,
        bool detectType = false) {
        if (modal) co_return;
        auto source = place();
        const auto id = generation;
        apartment_context ui;
        bool retried = false;
        for (;;) {
            feedback = L"Opening " + entry.name + L"\u2026";
            update();
            co_await resume_background();
            auto result = openNested(source, entry, detectType);
            co_await ui;
            if (generation != id) co_return;
            feedback.clear();
            update();
            if (result.archive) {
                Location next{result.archive->file, true, {}, {}, result.archive};
                next.openMode = mode;
                if (inNewTab) newTab(std::move(next));
                else navigate(std::move(next));
                co_return;
            }
            if (!result.needsPassword || retried) {
                info(L"Could not open nested archive", result.error);
                co_return;
            }
            std::shared_ptr<ArchiveSecret> secret;
            co_await requestArchiveSecret(entry.name, secret);
            if (!secret || generation != id) co_return;
            source.secret = std::move(secret);
            retried = true;
        }
    }

    Paths pick(bool folders, bool multiple = false, HWND owner = nullptr, const wchar_t* title = nullptr) {
        com_ptr<IFileOpenDialog> picker;
        Paths result;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(picker.put())))) return result;
        DWORD flags = FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | FOS_FILEMUSTEXIST;
        if (folders) flags |= FOS_PICKFOLDERS;
        if (multiple) flags |= FOS_ALLOWMULTISELECT;
        picker->SetOptions(flags);
        picker->SetTitle(title ? title : folders ? L"Choose destination" : multiple ? L"Select files to compress" : L"Open archive");
        if (!folders && !multiple) {
            COMDLG_FILTERSPEC filters[] = {{L"Archives",L"*.zip;*.7z;*.rar;*.gz;*.bz2;*.tar;*.xz;*.zst;*.wim;*.iso;*.cab;*.jar;*.tgz;*.001"}, {L"All files",L"*.*"}};
            if (title) filters[0] = {L"Executables", L"*.exe"};
            picker->SetFileTypes(2, filters);
        }
        if (picker->Show(owner ? owner : hwnd) != S_OK) return result;
        com_ptr<IShellItemArray> items;
        if (FAILED(picker->GetResults(items.put()))) return result;
        DWORD count = 0;
        items->GetCount(&count);
        for (DWORD i = 0; i < count; ++i) {
            com_ptr<IShellItem> item;
            PWSTR value = nullptr;
            if (SUCCEEDED(items->GetItemAt(i, item.put())) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &value))) {
                result.emplace_back(value);
                CoTaskMemFree(value);
            }
        }
        return result;
    }

    void openPicker() {
        auto paths = pick(false);
        if (!paths.empty()) navigate({paths.front(), true});
    }

    Windows::Foundation::IAsyncAction askText(wstring heading, wstring label, wstring& value, bool& accepted);
    Windows::Foundation::IAsyncAction confirmAction(wstring heading, wstring description, wstring button, bool& accepted);
    void openInside(ArchiveOpenMode mode);
    fire_and_forget renameSelection();
    fire_and_forget createItem(bool folder);
    fire_and_forget addToArchive();
    fire_and_forget deleteEntries();
    fire_and_forget editEntryComment();
    fire_and_forget showArchiveDetails(std::optional<Entry>);
    fire_and_forget useExternalFile(bool edit, bool viewer = false);
    fire_and_forget compareSelection();
    fire_and_forget splitSelection(bool combine);
    fire_and_forget checksum(wstring method);
    fire_and_forget benchmark();
    fire_and_forget createLink();
    fire_and_forget alternateStreams();
    void manageTools();
    void settings(SettingsPage page = SettingsPage::appearance);
    fire_and_forget applyExplorerCommands(wstring actions, Button apply, InfoBar status);
    fire_and_forget temporaryFiles();
    void showWindowsMenu();
    void help();
    Media::ImageSource fileIcon(Entry const&);
    void setRowIcon(Grid const& cell, Entry const& entry);
    void updateFileIcons();
    Viewbox makeCodeIcon(wchar_t const* abbreviation, unsigned color);
    void colorCodeIcon(Viewbox const& view, wchar_t const* abbreviation, unsigned color);
    fire_and_forget selectPattern(bool mark);
    void selectByType(bool mark);
    void invertSelection();
    fire_and_forget showFolderHistory();
    MenuFlyoutItem menuCommand(wchar_t const* label, std::function<void()> action, bool enabled = true);
    MenuFlyoutSubItem fileToolsMenu();
    MenuFlyoutSubItem selectToolsMenu();
    MenuFlyoutSubItem viewToolsMenu();
    void updateListingView();
    void updateToolbar();
    void setListingView(int view);
    void toggleAutoRefresh();
    void useFavorite(size_t slot, bool save);
    fire_and_forget fileUtility(wstring name, std::function<CommandResult(HANDLE)> job, bool refreshAfter = false,
        std::optional<Location> updatedArchive = {});
    void archiveUpdate(Location source, Listing const& properties, wstring name, wstring command, Paths paths,
        std::shared_ptr<WorkFolder> workspace = {}, bool beforeQueued = false);
    Windows::Foundation::IAsyncAction saveNestedChanges(Location source);

    ContentDialog dialog(wstring const& title, wstring const& action = L"") {
        ContentDialog view;
        view.XamlRoot(root.XamlRoot());
        view.RequestedTheme(ElementTheme::Dark);
        view.Title(box_value(title));
        view.CloseButtonText(action.empty() ? L"Close" : L"Cancel");
        if (!action.empty()) {
            view.PrimaryButtonText(action);
            view.DefaultButton(ContentDialogButton::Primary);
        }
        return view;
    }

    fire_and_forget info(wstring heading, wstring description) {
        if (modal) co_return;
        modal = true;
        try {
            auto view = dialog(heading);
            auto body = text(description);
            body.TextWrapping(TextWrapping::Wrap);
            body.IsTextSelectionEnabled(true);
            ScrollViewer scroll;
            scroll.MaxHeight(460);
            scroll.Content(body);
            view.Content(scroll);
            co_await view.ShowAsync();
        } catch (...) {}
        modal = false;
    }

    void details() {
        auto chosen = selected();
        if (chosen.empty() && place().archive) {
            showArchiveDetails({});
        } else if (chosen.size() == 1 && place().archive && chosen.front().archiveIndex != UINT32_MAX) {
            showArchiveDetails(chosen.front());
        } else if (chosen.size() == 1) {
            auto item = chosen.front();
            wstring description = item.path.wstring() + L"\n\n" + type(item) + L"\n";
            if (!item.folder || place().archive) description += bytes(item.size) + L"\n";
            description += L"Modified  " + when(item.modified, timeDisplay);
            if (!item.checksum.empty()) description += L"\nChecksum  " + item.checksum;
            if (place().archive && !item.folder) description += L"\n\nChoose Extract to unpack this file.";
            info(item.name, description);
        } else if (!chosen.empty()) info(L"Selection", field(L"Status").Text().c_str());
    }

    Windows::Foundation::IAsyncAction answerPrompt(
        QuinZipBridge::Packet const& request, wstring const& message,
        QuinZipBridge::Answer& answer, wstring& reply) {
        using namespace QuinZipBridge;
        apartment_context ui;
        while (modal && !cancelRequested) {
            co_await resume_after(std::chrono::milliseconds(100));
            co_await ui;
        }
        if (cancelRequested) co_return;
        modal = true;
        try {
            if (request.kind == Password) {
                const bool creating = request.completed != 0;
                auto view = dialog(creating ? L"Set archive password" : L"Enter archive password", L"Continue");
                StackPanel body;
                body.Spacing(12);
                PasswordBox password;
                password.Header(box_value(L"Password"));
                Automation::AutomationProperties::SetAutomationId(password, L"ArchivePassword");
                body.Children().Append(password);
                PasswordBox confirmation;
                if (creating) {
                    confirmation.Header(box_value(L"Confirm password"));
                    Automation::AutomationProperties::SetAutomationId(confirmation, L"ConfirmArchivePassword");
                    body.Children().Append(confirmation);
                    view.IsPrimaryButtonEnabled(false);
                    auto validate = [viewRef = make_weak(view), passwordRef = make_weak(password),
                                     confirmationRef = make_weak(confirmation)](auto&&, auto&&) {
                        auto currentView = viewRef.get();
                        auto first = passwordRef.get();
                        auto second = confirmationRef.get();
                        if (currentView && first && second)
                            currentView.IsPrimaryButtonEnabled(!first.Password().empty() &&
                                first.Password() == second.Password());
                    };
                    password.PasswordChanged(validate);
                    confirmation.PasswordChanged(validate);
                }
                view.Content(body);
                if (co_await view.ShowAsync() == ContentDialogResult::Primary) {
                    reply = password.Password();
                    answer = Accept;
                }
                password.Password(L"");
                confirmation.Password(L"");
            } else if (request.kind == Overwrite) {
                auto view = dialog(L"A file with this name already exists", L"Replace");
                view.SecondaryButtonText(L"Skip");
                view.DefaultButton(ContentDialogButton::None);
                StackPanel body;
                body.Spacing(12);
                const auto lineBreak = message.find(L'\n');
                auto description = text(message.substr(0, lineBreak), 0xBAC7D9);
                description.TextWrapping(TextWrapping::Wrap);
                body.Children().Append(description);
                if (request.completed != UINT64_MAX && request.total != UINT64_MAX)
                    body.Children().Append(text(L"Existing: " + bytes(request.completed) +
                        L"   \u00b7   Incoming: " + bytes(request.total), 0xBAC7D9));
                CheckBox all;
                all.Content(box_value(L"Apply to all conflicts"));
                Automation::AutomationProperties::SetAutomationId(all, L"AllConflicts");
                body.Children().Append(all);
                view.Content(body);
                const auto choice = co_await view.ShowAsync();
                const auto applyAll = all.IsChecked();
                if (choice == ContentDialogResult::Primary)
                    answer = applyAll && applyAll.Value() ? ReplaceAll : Replace;
                if (choice == ContentDialogResult::Secondary)
                    answer = applyAll && applyAll.Value() ? SkipAll : Skip;
            } else if (request.kind == Memory) {
                auto view = dialog(L"Archive requires more memory", L"Continue");
                auto explanation = text(L"This archive needs " + bytes(request.completed) +
                    L" of memory. The current limit is " + bytes(request.total) + L".");
                explanation.TextWrapping(TextWrapping::Wrap);
                view.Content(explanation);
                if (co_await view.ShowAsync() == ContentDialogResult::Primary) answer = Accept;
            }
        } catch (...) {}
        modal = false;
    }

    void cancelOperation() {
        if (utilityCancel) {
            SetEvent(utilityCancel.get());
            return;
        }
        if (!activeProcess) return;
        cancelRequested = true;
        activeProcess->cancel();
        button(L"CancelJob").IsEnabled(false);
        field(L"JobStatus").Text(L"Canceling\u2026");
    }

    void showProgress(wstring const& name, QuinZipBridge::Packet const& packet,
                      wstring const& detail, std::chrono::steady_clock::time_point start) {
        if (cancelRequested) return;
        auto progress = get<ProgressBar>(L"JobMeter");
        const bool hasTotal = packet.total > 0 && packet.total != UINT64_MAX;
        progress.IsIndeterminate(!hasTotal);
        wstring line = name;
        if (hasTotal) {
            const double fraction = std::min(1.0, static_cast<double>(packet.completed) / packet.total);
            progress.Value(fraction * 100);
            line += L"   \u00b7   " + std::to_wstring(static_cast<int>(fraction * 100)) + L"%";
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (seconds >= 1 && packet.completed && packet.completed < packet.total) {
                const double speed = packet.completed / seconds;
                const auto remaining = static_cast<uint64_t>((packet.total - packet.completed) / speed);
                line += L"   \u00b7   " + bytes(static_cast<uint64_t>(speed)) + L"/s";
                if (remaining >= 60) line += L"   \u00b7   " + std::to_wstring(remaining / 60) + L" min left";
                else line += L"   \u00b7   " + std::to_wstring(remaining) + L" sec left";
            }
        }
        if (!detail.empty()) {
            auto singleLine = detail;
            std::replace(singleLine.begin(), singleLine.end(), L'\n', L' ');
            line += L"   \u00b7   " + singleLine;
        }
        field(L"JobStatus").Text(line);
    }

    void operation(wstring name, std::vector<wstring> args, fs::path folder, fs::path destination = {},
        std::optional<Location> origin = {}, std::shared_ptr<WorkFolder> workspace = {}, bool changesArchive = false,
        bool beforeQueued = false) {
        auto job = ++nextJob;
        auto switches = std::next(args.begin());
        if (displayPreference(L"LargePages", 0)) switches = std::next(args.insert(switches, L"-slp"));
        if (args.front() == L"x" || args.front() == L"e" || args.front() == L"t") {
            const auto maxMemory = displayPreference(L"ExtractionMemoryGiB", 0);
            if (maxMemory) args.insert(switches, L"-smemx" + std::to_wstring(maxMemory) + L"G");
        } else {
            const auto work = loadPaths(L"ArchiveWorkDirectory");
            if (!work.empty()) args.insert(switches, L"-w" + work.front().wstring());
        }
        auto separator = std::find(args.begin(), args.end(), L"--");
        auto source = separator != args.end() && ++separator != args.end() ? label(*separator) : label(args.back());
        activity[job] = name + L"  \u00b7  " + source + L"  \u00b7  Queued";
        ArchiveJob request{job, std::move(name), std::move(source), std::move(args),
            std::move(folder), std::move(destination), origin ? std::move(*origin) : place(), std::move(workspace),
            changesArchive};
        if (beforeQueued) pending.push_front(std::move(request));
        else pending.push_back(std::move(request));
        drawJobs();
        update();
        if (!jobs) runNextJob();
    }

    fire_and_forget runNextJob() {
        if (jobs) co_return;
        std::shared_ptr<ArchiveProcess> process;
        ArchiveJob request;
        while (!pending.empty()) {
            request = std::move(pending.front());
            pending.pop_front();
            process = std::make_shared<ArchiveProcess>();
            if (process->start(request.args, request.folder)) break;
            const auto error = request.name + L"  \u00b7  " + request.source + L"  \u00b7  Could not start";
            activity[request.id] = error;
            feedback = error;
            process.reset();
        }
        if (!process) {
            drawJobs();
            update();
            co_return;
        }
        activeProcess = process;
        cancelRequested = false;
        const auto& [job, name, source, args, folder, destination, origin, workspace, changesArchive] = request;
        ++jobs;
        activity[job] = name + L"  \u00b7  " + source + L"  \u00b7  Running";
        drawJobs();
        feedback = name + L"\u2026";
        field(L"JobStatus").Text(feedback);
        get<ProgressBar>(L"JobMeter").IsIndeterminate(true);
        button(L"CancelJob").IsEnabled(true);
        update();
        apartment_context ui;
        const auto start = std::chrono::steady_clock::now();
        wstring report;
        co_await resume_background();
        QuinZipBridge::Packet packet{};
        wstring message;
        while (process->next(packet, message)) {
            if (packet.kind == QuinZipBridge::Report) {
                if (report.size() < 7000) {
                    if (!report.empty()) report += L"\n";
                    report += message.substr(0, 7000 - report.size());
                }
            } else if (packet.kind == QuinZipBridge::Progress) {
                co_await ui;
                showProgress(name, packet, message, start);
                co_await resume_background();
            } else {
                co_await ui;
                if (!cancelRequested) field(L"JobStatus").Text(L"Waiting for your response\u2026");
                QuinZipBridge::Answer answer = QuinZipBridge::Cancel;
                wstring reply;
                auto sep = std::find(args.begin(), args.end(), L"--");
                if (packet.kind == QuinZipBridge::Password && !packet.completed && !cancelRequested &&
                    name != L"Compression" && origin.secret && sep != args.end() &&
                    ++sep != args.end() && fs::path(*sep) == origin.disk) {
                    reply = origin.secret->value;
                    answer = QuinZipBridge::Accept;
                } else co_await answerPrompt(packet, message, answer, reply);
                co_await resume_background();
                const bool sent = process->reply(answer, reply);
                if (!reply.empty()) SecureZeroMemory(reply.data(), reply.size() * sizeof(wchar_t));
                if (!sent) process->cancel();
            }
        }
        const DWORD code = process->wait();
        co_await ui;
        activeProcess.reset();
        if (code == 0 && changesArchive && origin.nested) co_await saveNestedChanges(origin);
        --jobs;
        feedback = name + (code == 0 ? L" completed" : code == 255 ? L" canceled" : code == 1 ? L" completed with warnings" : L" failed");
        if (code == 0 && name == L"Compression" && !destination.empty()) {
            std::erase(recent, destination);
            recent.insert(recent.begin(), destination);
            if (recent.size() > 25) recent.resize(25);
            savePaths(L"Recent", recent);
        }
        if (code == 0 && !destination.empty()) feedback += L"  \u00b7  " + destination.wstring();
        activity[job] = source + L"  \u00b7  " + feedback;
        if (!report.empty()) activity[job] += L"\n" + report;
        drawJobs();
        if (code == 0 && split) loadDestination(destinationDir);
        if (code == 0 && place() == origin && name != L"Test") {
            auto message = feedback;
            refresh();
            feedback = message;
        }
        update();
        if (code == 1 || (code != 0 && code != 255))
            info(feedback, report.empty() ? L"See session activity for details." : report);
        else if (code == 0 && name == L"Test")
            info(L"Archive test passed", report.empty() ? L"QuinZip found no archive errors." : report);
        if (!pending.empty()) runNextJob();
    }

    void test() {
        auto path = target();
        if (!path.empty()) operation(L"Test", {L"t", L"-spd", L"--", path.wstring()}, path.parent_path());
    }

    void addSelection(bool advanced = false) {
        if (modal) return;
        Paths inputs;
        if (!place().archive) for (auto const& file : selected()) inputs.push_back(file.path);
        if (inputs.empty()) inputs = pick(false, true);
        if (!inputs.empty()) archiveDialog(true, std::move(inputs), advanced);
    }

    void extract(bool advanced = false, fs::path const& to = {}) {
        if (modal) return;
        auto path = target();
        if (path.empty()) return;
        Paths inputs{path};
        if (place().archive)
            for (auto const& item : selected()) inputs.push_back(item.path);
        archiveDialog(false, std::move(inputs), advanced, to);
    }


    static ComboBox options(wchar_t const* heading, std::initializer_list<wchar_t const*> items,
                            int32_t selected = 0) {
        ComboBox control;
        control.Header(box_value(heading));
        control.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto item : items) control.Items().Append(box_value(hstring(item)));
        control.SelectedIndex(selected);
        return control;
    }

    static CheckBox option(wchar_t const* label) {
        CheckBox control;
        control.Content(box_value(label));
        return control;
    }

    static bool checked(CheckBox const& control) {
        const auto value = control.IsChecked();
        return value && value.Value();
    }

    static bool validVolume(wstring const& value) {
        if (value.empty()) return true;
        const auto suffix = value.back();
        const auto count = value.size() - (suffix >= L'0' && suffix <= L'9' ? 0 : 1);
        if (!count || value.front() == L'0' || count > 10) return false;
        if (count < value.size() && wstring(L"bBkKmMgG").find(suffix) == wstring::npos) return false;
        return std::all_of(value.begin(), value.begin() + count, [](wchar_t c) {
            return c >= L'0' && c <= L'9';
        });
    }

    fire_and_forget archiveDialog(bool add, Paths inputs, bool advanced, fs::path to = {}, int formatIndex = 0) {
        if (modal || inputs.empty()) co_return;
        const auto start = place();
        const bool nested = !add && start.nested && start.disk == inputs.front();
        const auto base = nested ? archiveSource(start).parent_path() : inputs.front().parent_path();
        const auto namePath = nested ? fs::path(start.nested->name) : inputs.front();
        auto stem = add && inputs.size() > 1 ? label(base) : namePath.stem().wstring();
        if (stem.empty() || stem.find_first_of(L":\\/") != wstring::npos) stem = L"Archive";
        fs::path destination = to.empty() ? base / stem : to;
        std::vector<wstring> args{add ? L"a" : L"x", L"-spd"};
        bool updateExisting = false;
        bool splitVolumes = false;
        modal = true;
        try {
            auto view = dialog(add ? L"New archive" : L"Extract files", add ? L"Create" : L"Extract");
            StackPanel body;
            body.Spacing(12);
            body.MinWidth(360);
            const auto summary = text(add ? std::to_wstring(inputs.size()) + L" selected  \u00b7  " + label(inputs.front()) :
                label(namePath) + (inputs.size() > 1 ? L"  \u00b7  Selected items" : L"  \u00b7  All files"), 0xAFBED1);
            body.Children().Append(summary);

            TextBox name;
            std::vector<ArchiveFormat> formatList{{L"7z", L"7z"}, {L"zip", L"zip"}, {L"tar", L"tar"}};
            for (auto& format : writableFormats()) {
                if (std::none_of(formatList.begin(), formatList.end(), [&](auto const& current) {
                    return current.extension == format.extension;
                })) formatList.push_back(std::move(format));
            }
            formatList.push_back({L"Hash", L"sha256"});
            ComboBox formats;
            formats.Header(box_value(L"Format"));
            for (auto const& format : formatList) formats.Items().Append(box_value(format.name));
            auto levels = options(L"Compression", {L"Store", L"Fast", L"Normal", L"Maximum", L"Ultra"}, 2);
            if (add) {
                name.Header(box_value(L"Archive name"));
                name.Text(stem);
                body.Children().Append(name);
                StackPanel row;
                row.Orientation(Orientation::Horizontal);
                row.Spacing(12);
                formats.Width(125);
                levels.Width(180);
                row.Children().Append(formats);
                row.Children().Append(levels);
                body.Children().Append(row);
            }

            TextBox folder;
            folder.Header(box_value(add ? L"Save in" : L"Extract to"));
            folder.Text((add ? base : destination).wstring());
            Automation::AutomationProperties::SetAutomationId(folder, L"ArchiveDestination");
            body.Children().Append(folder);
            Button browse;
            browse.Content(box_value(L"Browse\u2026"));
            browse.Click([this, folder](auto&&, auto&&) {
                const auto picked = pick(true);
                if (!picked.empty()) folder.Text(picked.front().wstring());
            });
            body.Children().Append(browse);

            Expander settings;
            settings.Header(box_value(L"Advanced options"));
            Automation::AutomationProperties::SetAutomationId(settings, L"AdvancedArchiveOptions");
            settings.HorizontalAlignment(HorizontalAlignment::Stretch);
            settings.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            settings.IsExpanded(advanced);
            StackPanel tuning;
            tuning.Spacing(10);

            auto methods = options(L"Method", {L"Default", L"LZMA2", L"LZMA", L"PPMd", L"BZip2"});
            auto threads = options(L"CPU threads", {L"Automatic", L"1", L"2", L"4", L"8", L"16", L"32", L"64"});
            auto solid = options(L"Solid blocks", {L"Automatic", L"Off", L"On"});
            auto updateMode = options(L"Existing archive", {L"Require a new archive name",
                L"Add and replace files", L"Add and update newer files", L"Update existing entries only", L"Synchronize selected files"});
            auto encrypt = option(L"Set a password");
            auto hideNames = option(L"Encrypt file names");
            auto selfExtract = option(L"Create a self-extracting 7z executable");
            auto deleteAfter = option(L"Delete source files after successful compression");
            TextBox dictionary, wordSize, solidSize, methodOptions;
            dictionary.Header(box_value(L"Dictionary size"));
            dictionary.PlaceholderText(L"Optional, for example 64M");
            wordSize.Header(box_value(L"Word size"));
            wordSize.PlaceholderText(L"Optional");
            solidSize.Header(box_value(L"Solid block size"));
            solidSize.PlaceholderText(L"Optional, for example 256M");
            methodOptions.Header(box_value(L"Compression parameters"));
            methodOptions.PlaceholderText(L"Optional method properties, separated by spaces");
            TextBox volume;
            volume.Header(box_value(L"Split volume size"));
            volume.PlaceholderText(L"Optional, for example 100M");
            auto paths = options(L"Folder structure", {L"Preserve folders", L"Extract without folders"});
            auto conflicts = options(L"When a file already exists", {L"Ask", L"Replace", L"Skip",
                L"Rename incoming file", L"Rename existing file"});
            auto eliminateDuplicate = option(L"Remove duplicate top-level folder");
            auto restoreSecurity = option(L"Restore Windows file security");
            auto restoreStreams = option(L"Restore alternate data streams");
            eliminateDuplicate.IsChecked(false);

            if (add) {
                tuning.Children().Append(methods);
                tuning.Children().Append(threads);
                tuning.Children().Append(solid);
                tuning.Children().Append(dictionary);
                tuning.Children().Append(wordSize);
                tuning.Children().Append(solidSize);
                tuning.Children().Append(methodOptions);
                tuning.Children().Append(updateMode);
                tuning.Children().Append(volume);
                tuning.Children().Append(encrypt);
                tuning.Children().Append(hideNames);
                tuning.Children().Append(selfExtract);
                tuning.Children().Append(deleteAfter);
                hideNames.IsEnabled(false);
                encrypt.Checked([hideNames, formatsRef = make_weak(formats)](auto&&, auto&&) {
                    if (auto formatControl = formatsRef.get())
                        hideNames.IsEnabled(formatControl.SelectedIndex() == 0);
                });
                encrypt.Unchecked([hideNames](auto&&, auto&&) { hideNames.IsEnabled(false); });
                formats.SelectionChanged([=](auto const& sender, auto&&) {
                    auto formatControl = sender.template as<ComboBox>();
                    const auto index = formatControl.SelectedIndex();
                    if (index < 0) return;
                    const auto& extension = formatList.at(index).extension;
                    const bool sevenZip = extension == L"7z";
                    const bool zip = extension == L"zip";
                    const bool hash = extension == L"sha256";
                    methods.Items().Clear();
                    methods.Items().Append(box_value(L"Default"));
                    if (sevenZip) {
                        for (auto item : {L"LZMA2", L"LZMA", L"PPMd", L"BZip2"})
                            methods.Items().Append(box_value(hstring(item)));
                    } else if (zip) {
                        for (auto item : {L"Deflate", L"Deflate64", L"BZip2", L"LZMA", L"PPMd"})
                            methods.Items().Append(box_value(hstring(item)));
                    } else if (hash) {
                        for (auto item : {L"CRC32", L"CRC64", L"XXH64", L"MD5", L"SHA1", L"SHA256", L"SHA384",
                            L"SHA512", L"SHA3-256", L"BLAKE2sp"}) methods.Items().Append(box_value(hstring(item)));
                    }
                    methods.SelectedIndex(0);
                    methods.IsEnabled(sevenZip || zip || hash);
                    threads.IsEnabled(sevenZip || zip || extension == L"xz" || extension == L"bz2");
                    levels.IsEnabled(extension != L"tar" && extension != L"wim" && !hash);
                    solid.IsEnabled(sevenZip || extension == L"xz");
                    dictionary.IsEnabled(sevenZip || zip || extension == L"xz");
                    wordSize.IsEnabled(sevenZip || zip || extension == L"xz");
                    solidSize.IsEnabled(solid.IsEnabled());
                    encrypt.IsEnabled(sevenZip || zip);
                    hideNames.IsEnabled(sevenZip && checked(encrypt));
                    selfExtract.IsEnabled(sevenZip);
                });
                formats.SelectedIndex(formatIndex);
            } else {
                tuning.Children().Append(paths);
                tuning.Children().Append(conflicts);
                tuning.Children().Append(eliminateDuplicate);
                tuning.Children().Append(restoreSecurity);
                tuning.Children().Append(restoreStreams);
            }
            settings.Content(tuning);
            body.Children().Append(settings);
            ScrollViewer scroll;
            scroll.MaxHeight(520);
            scroll.Content(body);
            view.Content(scroll);
            const auto choice = co_await view.ShowAsync();
            modal = false;
            if (choice != ContentDialogResult::Primary) co_return;

            destination = folder.Text().c_str();
            if (!destination.is_absolute() || destination.wstring().find(L'"') != wstring::npos) {
                info(L"Invalid destination", L"Choose an absolute folder path.");
                co_return;
            }
            if (add) {
                stem = name.Text();
                if (!validFileName(stem)) {
                    info(L"Invalid name", L"Enter an archive name without a path.");
                    co_return;
                }
                const auto& format = formatList.at(formats.SelectedIndex());
                const bool sevenZip = format.extension == L"7z";
                const bool zip = format.extension == L"zip";
                const bool hash = format.extension == L"sha256";
                const bool singleFile = format.extension == L"gz" || format.extension == L"bz2" || format.extension == L"xz";
                if (singleFile && (inputs.size() != 1 || !fs::is_regular_file(inputs.front()))) {
                    info(L"Choose one input file", L"This format compresses one file. To compress a folder, create a TAR archive first.");
                    co_return;
                }
                const bool sfx = sevenZip && checked(selfExtract);
                const auto volumeSize = std::wstring(volume.Text());
                if (!validVolume(volumeSize) || (sfx && !volumeSize.empty())) {
                    info(L"Invalid volume setting", L"Enter a single size such as 100M. Self-extracting archives use one file.");
                    co_return;
                }
                splitVolumes = !volumeSize.empty();
                destination /= stem;
                auto method = methods.SelectedIndex() > 0 ? wstring(unbox_value<hstring>(methods.SelectedItem())) : wstring{};
                auto suffix = (sfx ? L".exe" : L"." + format.extension);
                if (hash && !method.empty()) {
                    suffix = L"." + method;
                    CharLowerBuffW(suffix.data(), static_cast<DWORD>(suffix.size()));
                }
                if (_wcsicmp(destination.extension().c_str(), suffix.c_str())) destination += suffix;
                updateExisting = updateMode.SelectedIndex() > 0;
                if (updateMode.SelectedIndex() == 2) args[0] = L"u";
                if (updateMode.SelectedIndex() == 3) args.emplace_back(L"-up1q1r0x1y2z1w2");
                if (updateMode.SelectedIndex() == 4) {
                    bool confirmed = false;
                    co_await confirmAction(L"Synchronize selected files?",
                        L"Within the selected paths, archive entries with no matching input will be removed.", L"Synchronize", confirmed);
                    if (!confirmed) co_return;
                    args.emplace_back(L"-up1q0r2x1y2z1w2");
                }
                const auto firstVolume = fs::path(destination.wstring() + L".001");
                if ((!updateExisting && GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES)
                    || (splitVolumes && GetFileAttributesW(firstVolume.c_str()) != INVALID_FILE_ATTRIBUTES)) {
                    info(L"Archive already exists", L"Choose a new name or enable updating under Advanced options for a single archive.");
                    co_return;
                }
                args.emplace_back(L"-t" + format.name);
                if (hash && !method.empty()) args.emplace_back(L"-mm=" + method);
                if (levels.IsEnabled()) {
                    const int levelValues[] = {0, 3, 5, 7, 9};
                    const int threadValues[] = {0, 1, 2, 4, 8, 16, 32, 64};
                    const int level = levelValues[levels.SelectedIndex()];
                    args.emplace_back(L"-mx=" + std::to_wstring(singleFile && !level ? 1 : level));
                    if (level && !method.empty()) args.emplace_back((sevenZip ? L"-m0=" : L"-mm=") + method);
                    if (threads.IsEnabled() && threads.SelectedIndex() > 0)
                        args.emplace_back(L"-mmt=" + std::to_wstring(threadValues[threads.SelectedIndex()]));
                    const wstring dict(dictionary.Text()), word(wordSize.Text()), block(solidSize.Text());
                    if (!validVolume(dict) || !validVolume(block) || word.find_first_not_of(L"0123456789") != wstring::npos) {
                        info(L"Invalid compression setting", L"Enter sizes such as 64M and a numeric word size.");
                        co_return;
                    }
                    if (dictionary.IsEnabled() && !dict.empty()) args.emplace_back(L"-md=" + dict);
                    if (wordSize.IsEnabled() && !word.empty()) args.emplace_back(L"-mfb=" + word);
                    if (solidSize.IsEnabled() && !block.empty()) args.emplace_back(L"-ms=" + block);
                    else if (solid.IsEnabled() && solid.SelectedIndex() > 0)
                        args.emplace_back(solid.SelectedIndex() == 1 ? L"-ms=off" : L"-ms=on");
                    if (encrypt.IsEnabled() && checked(encrypt)) {
                        args.emplace_back(L"-p");
                        if (sevenZip && checked(hideNames)) args.emplace_back(L"-mhe=on");
                        if (zip) args.emplace_back(L"-mem=AES256");
                    }
                }
                if (checked(deleteAfter)) {
                    bool confirmed = false;
                    co_await confirmAction(L"Delete sources after compression?",
                        L"QuinZip will remove the source files if compression succeeds.", L"Compress and delete", confirmed);
                    if (!confirmed) co_return;
                    args.emplace_back(L"-sdel");
                }
                if (sfx) args.emplace_back(L"-sfx");
                if (splitVolumes) args.emplace_back(L"-v" + volumeSize);
                std::wistringstream parameters{wstring(methodOptions.Text())};
                for (wstring parameter; parameters >> parameter;) {
                    if (parameter.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789=:_+.-") != wstring::npos ||
                        parameter.empty() || parameter.front() == L'-') {
                        info(L"Invalid compression parameters", L"Enter method properties such as d=64m as separate values.");
                        co_return;
                    }
                    args.emplace_back(L"-m" + parameter);
                }
                args.emplace_back(L"--");
                args.push_back(destination.wstring());
            } else {
                if (paths.SelectedIndex() == 1) args[0] = L"e";
                const wchar_t* overwriteModes[] = {L"", L"-aoa", L"-aos", L"-aou", L"-aot"};
                if (conflicts.SelectedIndex() > 0) args.emplace_back(overwriteModes[conflicts.SelectedIndex()]);
                if (checked(eliminateDuplicate)) args.emplace_back(L"-spe");
                if (checked(restoreSecurity)) args.emplace_back(L"-sni");
                if (checked(restoreStreams)) args.emplace_back(L"-sns");
                args.emplace_back(L"-qz-open-output");
                args.emplace_back(L"-o" + destination.wstring());
                args.emplace_back(L"--");
            }
        } catch (...) {
            modal = false;
            info(L"Archive options unavailable", L"Close the dialog and try the operation again.");
            co_return;
        }
        size_t length = 0;
        for (auto const& path : inputs) {
            args.push_back(path.wstring());
            length += args.back().size() + 3;
        }
        if (length > 30000) {
            info(L"Selection too large", L"Select the containing folder to include more files.");
            co_return;
        }
        if (splitVolumes) destination += L".001";
        operation(add ? L"Compression" : L"Extraction", std::move(args), base, destination);
    }

    fire_and_forget explorerAction(ExplorerRequest request) {
        if (request.paths.empty()) co_return;
        if (request.action == L"zip" || request.action == L"7z") {
            apartment_context ui;
            while (modal || !root.XamlRoot()) {
                co_await resume_after(std::chrono::milliseconds(100));
                co_await ui;
            }
            archiveDialog(true, std::move(request.paths), false, {}, request.action == L"zip" ? 1 : 0);
            co_return;
        }
        for (auto const& path : request.paths) {
            std::error_code ec;
            if (!fs::is_regular_file(path, ec) || !isArchive(path)) continue;
            const auto base = path.parent_path();
            if (request.action == L"test") {
                operation(L"Test", {L"t", L"-spd", L"--", path.wstring()}, base);
            } else {
                auto destination = request.action == L"extract-folder" ? base / path.stem() : base;
                operation(L"Extraction", {L"x", L"-spd", L"-qz-open-output",
                    L"-o" + destination.wstring(), L"--", path.wstring()}, base, destination);
            }
        }
    }

    fire_and_forget fileAction(UINT action, fs::path to = {}) {
        if (modal) co_return;
        if (place().archive) {
            if (action == FO_DELETE) deleteEntries();
            else if (action == FO_COPY) extract(false, to);
            co_return;
        }
        wstring sources, dest;
        const auto items = selected();
        for (auto const& item : items) { sources += item.path.wstring(); sources.push_back(0); }
        if (sources.empty()) co_return;
        if (action != FO_DELETE) {
            auto dirs = to.empty() ? pick(true) : Paths{to};
            if (dirs.empty()) co_return;
            dest = dirs.front().wstring();
            dest.push_back(0);
        } else {
            modal = true;
            bool confirmed = false;
            try {
                auto view = dialog(L"Delete selected items?", L"Delete");
                view.DefaultButton(ContentDialogButton::Close);
                auto description = text(items.size() == 1 ? items.front().name :
                    std::to_wstring(items.size()) + L" items");
                description.TextWrapping(TextWrapping::Wrap);
                view.Content(description);
                confirmed = co_await view.ShowAsync() == ContentDialogResult::Primary;
            } catch (...) {}
            modal = false;
            if (!confirmed) co_return;
        }
        SHFILEOPSTRUCTW op{};
        op.hwnd = hwnd;
        op.wFunc = action;
        op.pFrom = sources.c_str();
        op.pTo = dest.empty() ? nullptr : dest.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_WANTNUKEWARNING;
        if (action == FO_DELETE) op.fFlags |= FOF_NOCONFIRMATION;
        if (SHFileOperationW(&op)) info(L"File operation", L"Windows could not complete the operation.");
        refresh();
        if (split) loadDestination(destinationDir);
    }

    MenuFlyout menu() {
        MenuFlyout result;
        auto entry = [&](wchar_t const* caption, wchar_t glyph, std::function<void()> callback, bool enabled = true) {
            MenuFlyoutItem item;
            item.Text(caption);
            item.Icon(icon(glyph));
            item.IsEnabled(enabled);
            item.Click([callback](auto&&,auto&&){ callback(); });
            result.Items().Append(item);
        };
        auto items = selected();
        bool disk = !place().archive && !items.empty();
        entry(L"Open in new tab", 0xE8A7, [this] {
            auto item = selected().front();
            if (place().archive && item.folder) {
                auto next = place();
                next.inner = item.path;
                newTab(std::move(next));
            }
            else if (place().archive) browseNested(item, true);
            else newTab({item.path, !item.folder});
        }, items.size() == 1 && (items.front().folder || isArchive(items.front().path)));
        entry(L"Open", 0xE8E5, [this] { openSelection(); }, items.size() == 1);
        MenuFlyoutSubItem openInsideMenu;
        openInsideMenu.Text(L"Open as archive");
        openInsideMenu.IsEnabled(items.size() == 1 && !items.front().folder);
        openInsideMenu.Items().Append(menuCommand(L"Detect format", [this] { openInside(ArchiveOpenMode::automatic); }));
        openInsideMenu.Items().Append(menuCommand(L"Container only", [this] { openInside(ArchiveOpenMode::container); }));
        openInsideMenu.Items().Append(menuCommand(L"Scan for embedded archives", [this] { openInside(ArchiveOpenMode::scan); }));
        result.Items().Append(openInsideMenu);
        entry(L"Open outside", 0xE8A7, [this] { useExternalFile(false); }, items.size() == 1 && !items.front().folder);
        entry(L"Preview (F3)", 0xE8A5, [this] { previewSelection(true); }, items.size() == 1 && !items.front().folder);
        entry(L"Edit (F4)", 0xE70F, [this] { useExternalFile(true); }, items.size() == 1 && !items.front().folder);
        entry(L"New archive\u2026", 0xE710, [this] { addSelection(); });
        entry(L"Add files to this archive", 0xE710, [this] { addToArchive(); },
            place().archive && listing.error.empty());
        entry(L"Extract\u2026", 0xE896, [this] { extract(); }, !target().empty());
        entry(L"Advanced compression\u2026", 0xE713, [this] { addSelection(true); });
        entry(L"Advanced extraction\u2026", 0xE8B7, [this] { extract(true); }, !target().empty());
        result.Items().Append(MenuFlyoutSeparator());
        entry(L"Rename (F2)", 0xE8AC, [this] { renameSelection(); }, items.size() == 1);
        entry(L"Copy to\u2026", 0xE8C8, [this] { fileAction(FO_COPY); }, !items.empty());
        entry(L"Move to\u2026", 0xE8DE, [this] { fileAction(FO_MOVE); }, disk);
        entry(L"Delete\u2026", 0xE74D, [this] { fileAction(FO_DELETE); }, !items.empty());
        entry(L"Details", 0xE946, [this] { details(); }, !items.empty() || place().archive);
        result.Items().Append(fileToolsMenu());
        result.Items().Append(selectToolsMenu());
        result.Items().Append(viewToolsMenu());
        entry(L"Folder history", 0xE81C, [this] { showFolderHistory(); });
        entry(L"Benchmark", 0xE9D9, [this] { benchmark(); });
        entry(L"Tool settings", 0xE713, [this] { settings(SettingsPage::tools); });
        entry(L"Settings", 0xE713, [this] { settings(); });
        if (showSystemMenu && disk) entry(L"Windows context menu", 0xE712, [this] { showWindowsMenu(); });
        entry(L"Help", 0xE897, [this] { help(); });
        return result;
    }

    fire_and_forget drop(DragEventArgs e) {
        if (outgoingDrag || !e.DataView().Contains(StandardDataFormats::StorageItems())) co_return;
        auto deferral = e.GetDeferral();
        Paths paths;
        try {
            auto items = co_await e.DataView().GetStorageItemsAsync();
            for (auto const& file : items) if (!file.Path().empty()) paths.emplace_back(file.Path().c_str());
        } catch (...) {}
        deferral.Complete();
        if (paths.empty()) co_return;
        if (paths.size() == 1 && (isArchive(paths[0]) || (GetFileAttributesW(paths[0].c_str()) & FILE_ATTRIBUTE_DIRECTORY)))
            openPath(paths[0]);
        else archiveDialog(true, std::move(paths), false);
    }

    fire_and_forget startFileDrag(ListViewItem row, DragStartingEventArgs event, bool destination) {
        if (modal || outgoingDrag || marquee || (loading && !destination)) {
            event.Cancel(true);
            co_return;
        }
        auto items = selectedForDrag(row, destination);
        dragPress.reset();
        if (items.empty()) {
            event.Cancel(true);
            co_return;
        }

        const auto id = destination ? destinationId : generation;
        auto source = destination ? Location{destinationDir} : place();
        outgoingDrag = row;
        feedback = L"Preparing selected items\u2026";
        update();

        auto deferral = event.GetDeferral();
        DragFailure failure;
        co_await prepareFileDrop(event.Data(), source, std::move(items), failure);
        if (outgoingDrag != row) {
            event.Cancel(true);
            deferral.Complete();
            co_return;
        }
        const bool changed = id != (destination ? destinationId : generation);
        if (changed || failure.needsPassword || !failure.error.empty()) {
            outgoingDrag = nullptr;
            event.Cancel(true);
            deferral.Complete();
            if (changed) co_return;
            if (failure.needsPassword) {
                std::shared_ptr<ArchiveSecret> secret;
                co_await requestArchiveSecret(title(source), secret);
                if (id != generation) co_return;
                if (secret) {
                    tab().place.secret = std::move(secret);
                    feedback = L"Archive unlocked. Drag the selection again.";
                } else feedback = L"Drag canceled.";
            } else feedback = std::move(failure.error);
            update();
            co_return;
        }
        event.AllowedOperations(DataPackageOperation::Copy);
        feedback = L"Drag the selection into an Explorer folder.";
        update();
        deferral.Complete();
    }
    void drawJobs() {
        if (!jobPanel) return;
        jobPanel.Children().Clear();
        if (activity.empty()) jobPanel.Children().Append(text(L"No operations yet.", 0xB2C1D2));
        for (auto it = activity.rbegin(); it != activity.rend(); ++it) {
            auto line = text(it->second);
            line.TextWrapping(TextWrapping::Wrap);
            line.MaxWidth(360);
            StackPanel row;
            row.Spacing(6);
            row.Children().Append(line);
            const auto id = it->first;
            if (std::any_of(pending.begin(), pending.end(), [id](auto const& item) { return item.id == id; })) {
                Button cancel;
                cancel.Content(box_value(L"Remove from queue"));
                cancel.Click([this, id](auto&&, auto&&) {
                    std::erase_if(pending, [id](auto const& item) { return item.id == id; });
                    activity[id] = L"Queued operation canceled";
                    drawJobs();
                    update();
                });
                row.Children().Append(cancel);
            }
            jobPanel.Children().Append(row);
        }
    }

    void showJobs() {
        jobPanel = StackPanel();
        jobPanel.Spacing(14);
        jobPanel.MinWidth(280);
        drawJobs();
        ScrollViewer scroll;
        scroll.Content(jobPanel);
        scroll.MaxHeight(300);
        StackPanel body;
        body.Spacing(15);
        body.Children().Append(text(L"Session activity", 0x93BDFF));
        body.Children().Append(scroll);
        Flyout flyout;
        flyout.Content(body);
        flyout.ShowAt(button(L"Jobs"));
    }

    fire_and_forget loadDestination(fs::path folder) {
        if (marquee && marquee->destination) finishMarquee();
        dragPress.reset();
        auto id = ++destinationId;
        destinationDir = folder;
        auto files = get<ListView>(L"DestList");
        files.ItemsSource(nullptr);
        destinationItems = {};
        destinationItems.error = L"Loading\u2026";
        field(L"DestTitle").Text(label(folder));
        field(L"DestPath").Text(folder.wstring());
        ToolTipService::SetToolTip(field(L"DestPath"), box_value(folder.wstring()));
        button(L"DestUp").IsEnabled(folder != folder.root_path());
        update();
        apartment_context ui;
        co_await resume_background();
        Location destination{folder};
        destination.showHidden = showHidden;
        auto data = read(destination);
        std::sort(data.entries.begin(), data.entries.end(), [](Entry const& a, Entry const& b) {
            return a.folder != b.folder ? a.folder : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        });
        co_await ui;
        if (!split || id != destinationId) co_return;
        destinationItems = std::move(data);
        if (!destinationItems.error.empty()) field(L"DestPath").Text(destinationItems.error);
        std::vector<Windows::Foundation::IInspectable> ids;
        for (uint32_t i=0; i<destinationItems.entries.size(); ++i) ids.push_back(box_value(i));
        files.ItemsSource(single_threaded_vector(std::move(ids)));
        update();
    }

    void toggleSplit() {
        if (marquee) finishMarquee();
        split = !split;
        if (previewOpen) updatePreviewPane();
        else layout();
        if (split) {
            if (destinationDir.empty()) destinationDir = place().archive ? place().disk.parent_path() : known(FOLDERID_Downloads);
            loadDestination(destinationDir);
        }
    }

    void layout() {
        auto width = root.ActualWidth();
        const auto preview = previewVisible();
        auto canFit = width >= (split || preview ? 1030 : 850);
        show(get<Grid>(L"Sidebar"), sidebar && canFit);
        show(button(L"Hamburger"), canFit);
        show(get<Grid>(L"Destination"), split);
        show(get<ContentControl>(L"PreviewDivider"), preview);
        show(get<Grid>(L"PreviewPane"), preview);
        layoutPreviewWidth();
        get<Grid>(L"Destination").Width(width > 980 ? 306 : 246);
        button(L"Split").Foreground(brush(split ? 0x89BFFF : 0xE6E9F0));
        button(L"PreviewToggle").Foreground(brush(preview ? 0x89BFFF : 0xE6E9F0));
        get<ColumnDefinition>(L"BrandColumn").Width({sidebar && canFit ? 160.0 : 119.0, GridUnitType::Pixel});
        search.Width(width < 1000 ? 139 : 175);
        show(button(L"Pin"), width > 810);
        field(L"Status").MaxWidth(std::max(140.0, std::min(330.0, width * 0.32)));
    }

    void key(Key key, Mods mods, std::function<void()> fn) {
        KeyboardAccelerator shortcut;
        shortcut.Key(key);
        shortcut.Modifiers(mods);
        shortcut.Invoked([fn](auto&&, auto const& e) { e.Handled(true); fn(); });
        root.KeyboardAccelerators().Append(shortcut);
    }

    Browser(Window const& top, Grid const& content, fs::path const& startupPath) : window(top), root(content) {
        check_hresult(window.as<::IWindowNative>()->get_WindowHandle(&hwnd));
        window.ExtendsContentIntoTitleBar(true);
        // Only empty title-bar space should intercept drags. Keep tabs clickable.
        auto drag = get<Grid>(L"DragTitle");
        get<Grid>(L"TabHost").SizeChanged([drag](auto&&, auto const& e) {
            drag.Margin({e.NewSize().Width, 0, 0, 0});
        });
        window.SetTitleBar(drag);
        auto appWindow = window.AppWindow();
        auto presenter = appWindow.Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>();
        float dpi = GetDpiForWindow(hwnd) / 96.0f;
        if (presenter) {
            presenter.PreferredMinimumWidth((int)(735*dpi));
            presenter.PreferredMinimumHeight((int)(480*dpi));
        }
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int w = std::min(int(1190*dpi), int(work.right-work.left-40));
        int h = std::min(int(756*dpi), int(work.bottom-work.top-40));
        appWindow.MoveAndResize({(int)(work.left+work.right-w)/2,(int)(work.top+work.bottom-h)/2,w,h});
        appWindow.TitleBar().ButtonBackgroundColor(Windows::UI::Color{0,0,0,0});
        appWindow.TitleBar().ButtonForegroundColor(Windows::UI::Color{255,226,232,242});
        appWindow.TitleBar().ButtonInactiveBackgroundColor(Windows::UI::Color{0,0,0,0});
        appWindow.TitleBar().ButtonHoverBackgroundColor(Windows::UI::Color{255,50,56,66});
        sidebar = displayPreference(L"Sidebar", 1) != 0;
        list = get<ListView>(L"Files");
        marqueeTimer = root.DispatcherQueue().CreateTimer();
        marqueeTimer.Interval(std::chrono::milliseconds(40));
        marqueeTimer.Tick([this](auto&&, auto&&) {
            if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) finishMarquee(true);
            else updateMarquee(true);
        });
        connectMarquee(get<Grid>(L"FileViewport"), list, get<Border>(L"FileSelectionBox"), false);
        search = get<TextBox>(L"Search");
        address = get<TextBox>(L"Address");
        list.ContainerContentChanging([this](auto&&, auto const& e) { fillRow(e); });
        list.SelectionChanged([this](auto&&,auto&&){
            if (applyingMarquee) return;
            feedback.clear();
            update();
            if (!changing) updateVisibleSelection(list);
            if (!changing && previewVisible()) loadPreview();
        });
        list.IsItemClickEnabled(singleClick);
        list.SelectionMode(alternativeSelection ? ListViewSelectionMode::Multiple : ListViewSelectionMode::Extended);
        list.ItemClick([this](auto&&, auto const& e) {
            if (!singleClick) return;
            const auto index = unbox_value<uint32_t>(e.ClickedItem());
            if (index >= rows.size()) return;
            list.SelectedIndex(index);
            activateEntry(listing.entries[rows[index]]);
        });
        list.DoubleTapped([this](auto&&, auto const& e) {
            if (singleClick) return;
            auto element = e.OriginalSource().template try_as<DependencyObject>();
            while (element && element != list) {
                if (auto row = element.template try_as<ListViewItem>()) {
                    const auto index = static_cast<size_t>(list.IndexFromContainer(row));
                    if (index < rows.size()) {
                        list.SelectedIndex(static_cast<int32_t>(index));
                        activateEntry(listing.entries[rows[index]]);
                    }
                    return;
                }
                element = Media::VisualTreeHelper::GetParent(element);
            }
        });
        list.KeyDown([this](auto&&, auto const& e) {
            if (e.Key() == Key::Enter && (GetKeyState(VK_SHIFT) & 0x8000) == 0 &&
                (GetKeyState(VK_MENU) & 0x8000) == 0) { e.Handled(true); openSelection(); }
            if (e.Key() == Key::Back) { e.Handled(true); up(); }
            if (e.Key() == Key::Delete) { e.Handled(true); fileAction(FO_DELETE); }
            if (e.Key() == Key::Z && (GetKeyState(VK_CONTROL) & 0x8000)) { e.Handled(true); editEntryComment(); }
        });
        list.RightTapped([this](auto&&, auto const& e) {
            auto element = e.OriginalSource().template try_as<DependencyObject>();
            while (element && element != list) {
                if (auto item = element.template try_as<ListViewItem>()) {
                    if (!item.IsSelected()) list.SelectedIndex(list.IndexFromContainer(item));
                    break;
                }
                element = Media::VisualTreeHelper::GetParent(element);
            }
            e.Handled(true);
            menu().ShowAt(list, e.GetPosition(list));
        });
        search.TextChanged([this](auto&&,auto&&) {
            if (!changing) { tab().query = search.Text(); render(); }
        });
        address.KeyDown([this](auto&&,auto const& e) {
            if (e.Key() == Key::Enter) {
                fs::path path(address.Text().c_str());
                e.Handled(true);
                editPath(false);
                if (path.is_absolute()) openPath(path);
                else info(L"Address", L"Enter an absolute path to a folder or archive.");
            } else if (e.Key() == Key::Escape) { editPath(false); e.Handled(true); }
        });
        address.LostFocus([this](auto&&,auto&&){ editPath(false); });
        root.DragOver([this](auto&&,auto const& e) {
            if (!outgoingDrag && e.DataView().Contains(StandardDataFormats::StorageItems())) e.AcceptedOperation(DataPackageOperation::Copy);
        });
        root.Drop([this](auto&&,auto const& e){ drop(e); });
        root.AddHandler(UIElement::PointerReleasedEvent(), box_value(PointerEventHandler([this](auto&&, auto const& e) {
            using Update = Microsoft::UI::Input::PointerUpdateKind;
            const auto update = e.GetCurrentPoint(root).Properties().PointerUpdateKind();
            if (update != Update::XButton1Released && update != Update::XButton2Released) return;
            e.Handled(true);
            if (!modal && !outgoingDrag && !marquee) history(update == Update::XButton1Released);
        })), true);
        window.Closed([this](auto&&, auto&&) { if (settingsWindow) settingsWindow.Close(); });
        root.SizeChanged([this](auto&&,auto&&){ layout(); });
        refreshTimer = root.DispatcherQueue().CreateTimer();
        refreshTimer.Interval(std::chrono::seconds(1));
        refreshTimer.Tick([this](auto&&, auto&&) {
            if (!loading && !jobs && !modal && !outgoingDrag && !marquee && !place().disk.empty()) {
                WIN32_FILE_ATTRIBUTE_DATA current{};
                if (GetFileAttributesExW(place().disk.c_str(), GetFileExInfoStandard, &current) &&
                    CompareFileTime(&current.ftLastWriteTime, &refreshStamp) != 0) refresh();
            }
        });
        if (autoRefresh) refreshTimer.Start();
        auto header = get<Grid>(L"FileColumns");
        header.SizeChanged([this](auto&&, auto&&) { layoutColumns(); });
        header.RightTapped([this](auto&&, auto const& e) {
            e.Handled(true);
            showColumnOptions();
        });
        for (int i = 0; i < 3; ++i) {
            columnWidths[i] = std::clamp(
                static_cast<double>(displayPreference(columnPreferences[i], static_cast<DWORD>(columnDefaults[i]))),
                columnMinimums[i], 450.0);
            connectColumnGrip(header, get<Grid>((L"Resize" + std::to_wstring(i + 1)).c_str()), i);
        }
        if (comfortable) {
            button(L"Tools").MinHeight(34);
            button(L"Settings").MinHeight(34);
        }
        layoutColumns();
        auto bind = [&](wchar_t const* name, std::function<void()> fn) {
            button(name).Click([fn](auto&&, auto&&) { fn(); });
        };
        auto destList = get<ListView>(L"DestList");
        connectMarquee(get<Grid>(L"DestViewport"), destList, get<Border>(L"DestSelectionBox"), true);
        destList.ContainerContentChanging([this](auto&&, auto const& e){ fillRow(e, true); });
        destList.SelectionChanged([this, destList](auto&&, auto&&) {
            if (!applyingMarquee) updateVisibleSelection(destList);
        });
        destList.DoubleTapped([this,destList](auto&&,auto&&) {
            size_t index = destList.SelectedIndex();
            if (index >= destinationItems.entries.size()) return;
            auto item = destinationItems.entries[index];
            if (item.folder) loadDestination(item.path);
            else openPath(item.path);
        });
        bind(L"Split", [this] { toggleSplit(); });
        bind(L"DestClose", [this] { toggleSplit(); });
        connectPreviewDivider();
        bind(L"PreviewToggle", [this] { showPreviewPane(!previewVisible()); });
        bind(L"PreviewClose", [this] { showPreviewPane(false); });
        bind(L"PreviewUnlock", [this] { unlockPane(); });
        bind(L"PreviewWindow", [this] {
            if (paneEntry && paneData) {
                auto error = showTextPreview(hwnd, paneEntry->name, *paneData);
                if (!error.empty()) info(L"Preview unavailable", error);
            }
        });
        bind(L"PreviewPrevPage", [this] { if (panePage) showPdfPage(panePage - 1, previewTicket); });
        bind(L"PreviewNextPage", [this] { showPdfPage(panePage + 1, previewTicket); });
        get<ComboBox>(L"PreviewSyntax").SelectionChanged([this](auto&&, auto&&) { changePaneText(); });
        get<ComboBox>(L"PreviewEncoding").SelectionChanged([this](auto&&, auto&&) { changePaneText(); });
        bind(L"DestUp", [this] { loadDestination(destinationDir.parent_path()); });
        bind(L"DestPick", [this] {
            auto paths = pick(true);
            if (!paths.empty()) loadDestination(paths.front());
        });
        bind(L"DestOpen", [this] { newTab({destinationDir}); });
        bind(L"Transfer", [this] {
            if (place().archive) extract(false, destinationDir);
            else fileAction(FO_COPY, destinationDir);
        });
        bind(L"Jobs", [this] { showJobs(); });
        bind(L"CancelJob", [this] { cancelOperation(); });
        key(Key::F9, Mods::None, [this] { toggleSplit(); });
        bind(L"NewTab", [this]{newTab();});
        bind(L"Back", [this]{history(true);});
        bind(L"Forward", [this]{history(false);});
        bind(L"Up", [this]{up();});
        bind(L"EditPath", [this]{editPath(true);});
        bind(L"Refresh", [this]{refresh();});
        bind(L"Hamburger", [this]{setSidebar(!sidebar);});
        bind(L"Open", [this]{openPicker();});
        bind(L"Add", [this]{addSelection();});
        bind(L"Extract", [this]{extract();});
        bind(L"Test", [this]{test();});
        bind(L"Tools", [this]{manageTools();});
        bind(L"Settings", [this]{settings();});
        bind(L"Details", [this]{details();});
        bind(L"ColumnOptions", [this] { showColumnOptions(); });
        bind(L"UnlockArchive", [this]{unlockArchive();});
        bind(L"Pin", [this]{togglePin();});
        bind(L"More", [this]{menu().ShowAt(button(L"More"));});
        for (int i=0; i<4; ++i) bind((L"Sort" + std::to_wstring(i)).c_str(), [this,i]{
            tab().descending = tab().column == i ? !tab().descending : i > 1;
            tab().column = i;
            render();
        });
        key(Key::T, Mods::Control, [this]{newTab();});
        key(Key::W, Mods::Control, [this]{closeTab(current);});
        key(Key::Tab, Mods::Control, [this]{current = (current+1)%tabs.size(); refresh();});
        key(Key::O, Mods::Control, [this]{openPicker();});
        key(Key::L, Mods::Control, [this]{editPath(true);});
        key(Key::F, Mods::Control, [this]{search.Focus(FocusState::Keyboard); search.SelectAll();});
        key(Key::N, Mods::Control, [this]{addSelection();});
        key(Key::E, Mods::Control, [this]{extract();});
        key(Key::F5, Mods::None, [this]{refresh();});
        key(Key::F3, Mods::None, [this]{previewSelection(true);});
        key(Key::F2, Mods::None, [this]{renameSelection();});
        key(Key::F4, Mods::None, [this]{useExternalFile(true);});
        key(Key::F7, Mods::None, [this]{createItem(true);});
        key(Key::F6, Mods::None, [this]{fileAction(FO_MOVE);});
        key(Key::PageDown, Mods::Control, [this]{openInside(ArchiveOpenMode::automatic);});
        key(Key::Enter, Mods::Shift, [this]{useExternalFile(false);});
        key(Key::Add, Mods::Shift, [this]{list.SelectAll();});
        key(Key::Subtract, Mods::Shift, [this]{list.SelectedItems().Clear();});
        key(Key::Multiply, Mods::None, [this]{invertSelection();});
        key(Key::Add, Mods::None, [this]{selectPattern(true);});
        key(Key::Subtract, Mods::None, [this]{selectPattern(false);});
        key(Key::Add, Mods::Menu, [this]{selectByType(true);});
        key(Key::Subtract, Mods::Menu, [this]{selectByType(false);});
        key(Key::Enter, Mods::Menu, [this]{details();});
        key(Key::F12, Mods::Menu, [this]{showFolderHistory();});
        key(Key::F1, Mods::None, [this]{help();});
        for (int i = 0; i < 4; ++i)
            key(static_cast<Key>(static_cast<int>(Key::Number1) + i), Mods::Control, [this, i]{setListingView(i);});
        for (int i = 0; i < 10; ++i) {
            const auto digit = static_cast<Key>(static_cast<int>(Key::Number0) + i);
            key(digit, Mods::Menu, [this, i]{useFavorite(i, false);});
            key(digit, Mods::Menu | Mods::Shift, [this, i]{useFavorite(i, true);});
        }
        key(Key::P, Mods::Menu, [this]{showPreviewPane(!previewVisible());});
        key(Key::Left, Mods::Menu, [this]{history(true);});
        key(Key::Right, Mods::Menu, [this]{history(false);});
        key(Key::GoBack, Mods::None, [this]{if (!modal && !outgoingDrag && !marquee) history(true);});
        key(Key::GoForward, Mods::None, [this]{if (!modal && !outgoingDrag && !marquee) history(false);});
        key(Key::Up, Mods::Menu, [this]{up();});
        if (!startupPath.empty()) {
            std::error_code ec;
            fs::path file = fs::absolute(startupPath, ec).lexically_normal();
            if (!ec) tab().place = {file, fs::is_regular_file(file, ec)};
        } else {
            tab().column = 3;
            tab().descending = true;
        }
        updateListingView();
        updateToolbar();
        layout();
        refresh();
    }

    ~Browser() {
        if (settingsWindow) settingsWindow.Close();
        if (marqueeTimer) marqueeTimer.Stop();
        if (refreshTimer) refreshTimer.Stop();
    }
};
}
