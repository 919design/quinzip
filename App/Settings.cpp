#include "pch.h"
#include "Browser.h"
#include <dwmapi.h>
#include <array>

namespace qz {
namespace {
constexpr unsigned muted = 0xAEBACE;
constexpr unsigned accent = 0x91BBFF;

void nameControl(DependencyObject const& control, wchar_t const* name, wchar_t const* id = nullptr) {
    Automation::AutomationProperties::SetName(control, name);
    if (id) Automation::AutomationProperties::SetAutomationId(control, id);
}

TextBlock heading(wchar_t const* label, double size) {
    auto view = text(label);
    view.FontSize(size);
    view.FontWeight(Microsoft::UI::Text::FontWeights::SemiBold());
    return view;
}

TextBlock description(wchar_t const* label) {
    auto view = text(label, muted);
    view.FontSize(13);
    view.TextWrapping(TextWrapping::Wrap);
    return view;
}

StackPanel page(wchar_t const* title) {
    StackPanel page;
    page.Margin({28, 16, 28, 30});
    page.MaxWidth(750);
    page.Spacing(8);
    auto titleView = heading(title, 28);
    titleView.Margin({0, 0, 0, 10});
    Automation::AutomationProperties::SetHeadingLevel(titleView, Automation::Peers::AutomationHeadingLevel::Level1);
    page.Children().Append(titleView);
    return page;
}

void section(StackPanel const& page, wchar_t const* label) {
    auto title = heading(label, 15);
    title.Margin({0, 10, 0, 2});
    Automation::AutomationProperties::SetHeadingLevel(title, Automation::Peers::AutomationHeadingLevel::Level2);
    page.Children().Append(title);
}

Border card(UIElement const& content) {
    Border card;
    card.Padding({14, 10, 14, 10});
    card.CornerRadius({7, 7, 7, 7});
    card.Background(brush(0x22262E));
    card.BorderBrush(brush(0x333A46));
    card.BorderThickness({1, 1, 1, 1});
    card.Child(content);
    return card;
}

void setting(StackPanel const& page, wchar_t glyph, wchar_t const* label, wchar_t const* subtitle,
    FrameworkElement const& control = nullptr) {
    Grid row;
    row.MinHeight(36);
    row.ColumnSpacing(14);
    ColumnDefinition iconColumn, mainColumn, controlColumn;
    iconColumn.Width({22, GridUnitType::Pixel});
    mainColumn.Width({1, GridUnitType::Star});
    controlColumn.Width({1, GridUnitType::Auto});
    row.ColumnDefinitions().Append(iconColumn);
    row.ColumnDefinitions().Append(mainColumn);
    row.ColumnDefinitions().Append(controlColumn);
    row.Children().Append(icon(glyph, accent, 16));
    StackPanel labels;
    labels.Spacing(3);
    labels.VerticalAlignment(VerticalAlignment::Center);
    labels.Children().Append(heading(label, 14));
    if (*subtitle) labels.Children().Append(description(subtitle));
    Grid::SetColumn(labels, 1);
    row.Children().Append(labels);
    if (control) {
        control.VerticalAlignment(VerticalAlignment::Center);
        Grid::SetColumn(control, 2);
        row.Children().Append(control);
    }
    page.Children().Append(card(row));
}

Button action(wchar_t const* label) {
    Button button;
    button.Content(box_value(label));
    return button;
}

void statusMessage(InfoBar const& bar, InfoBarSeverity severity, wchar_t const* message) {
    bar.Severity(severity);
    bar.Message(message);
    bar.IsOpen(true);
}

struct ExplorerCommand {
    wchar_t const* key;
    wchar_t const* label;
    wchar_t const* argument;
};

constexpr ExplorerCommand explorerCommands[] = {
    {L"01ExtractHere", L"Extract here", L"extract-here"},
    {L"02ExtractFolder", L"Extract to named folder", L"extract-folder"},
    {L"03Test", L"Test archive", L"test"},
    {L"04Zip", L"Create ZIP archive", L"zip"},
    {L"05SevenZip", L"Create 7z archive", L"7z"},
};
}

void Browser::settings(SettingsPage selected) {
    if (settingsWindow) {
        settingsNavigation.SelectedItem(settingsNavigation.MenuItems().GetAt(static_cast<uint32_t>(selected)));
        HWND handle{};
        settingsWindow.as<::IWindowNative>()->get_WindowHandle(&handle);
        if (IsIconic(handle)) ShowWindow(handle, SW_RESTORE);
        settingsWindow.Activate();
        return;
    }
    if (modal) return;

    try {
        settingsWindow = Window();
        settingsWindow.Title(L"QuinZip Settings");
        settingsWindow.Closed([this](auto&&, auto&&) {
            settingsNavigation = nullptr;
            settingsWindow = nullptr;
        });
        HWND handle{};
        check_hresult(settingsWindow.as<::IWindowNative>()->get_WindowHandle(&handle));
        const BOOL dark = TRUE;
        const COLORREF background = RGB(19, 22, 28), foreground = RGB(229, 235, 246);
        DwmSetWindowAttribute(handle, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        DwmSetWindowAttribute(handle, DWMWA_CAPTION_COLOR, &background, sizeof(background));
        DwmSetWindowAttribute(handle, DWMWA_TEXT_COLOR, &foreground, sizeof(foreground));
        auto frame = settingsWindow.AppWindow();
        if (auto appIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1))) {
            SendMessageW(handle, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(appIcon));
            SendMessageW(handle, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIcon));
        }
        const auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO display{sizeof(display)};
        GetMonitorInfoW(monitor, &display);
        const RECT work = display.rcWork;
        RECT owner{};
        GetWindowRect(hwnd, &owner);
        const double scale = GetDpiForWindow(hwnd) / 96.0;
        const int width = std::min<int>(static_cast<int>(900 * scale), work.right - work.left);
        const int height = std::min<int>(static_cast<int>(690 * scale), work.bottom - work.top);
        frame.MoveAndResize({std::clamp<int>((owner.left + owner.right - width) / 2, work.left, work.right - width),
            std::clamp<int>((owner.top + owner.bottom - height) / 2, work.top, work.bottom - height), width, height});
        if (auto presenter = frame.Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>()) {
            presenter.PreferredMinimumWidth(std::min(width, static_cast<int>(720 * scale)));
            presenter.PreferredMinimumHeight(std::min(height, static_cast<int>(450 * scale)));
        }

        Grid content;
        content.RequestedTheme(ElementTheme::Dark);
        content.Background(brush(0x171A21));
        settingsNavigation = NavigationView();
        settingsNavigation.PaneDisplayMode(NavigationViewPaneDisplayMode::Left);
        settingsNavigation.OpenPaneLength(211);
        settingsNavigation.IsPaneOpen(true);
        settingsNavigation.IsPaneToggleButtonVisible(false);
        settingsNavigation.IsSettingsVisible(false);
        settingsNavigation.IsBackButtonVisible(NavigationViewBackButtonVisible::Collapsed);
        settingsNavigation.AlwaysShowHeader(false);
        settingsNavigation.PaneTitle(L"Settings");
        auto engine = description(L"QuinZip\n7-Zip 26.06 engine");
        engine.Margin({18, 12, 10, 18});
        settingsNavigation.PaneFooter(engine);
        content.Children().Append(settingsNavigation);
        ScrollViewer scroll;
        scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        settingsNavigation.Content(scroll);

        const wchar_t* titles[]{L"Appearance", L"File manager", L"Archives", L"Windows integration", L"External tools", L"Shortcuts"};
        const wchar_t glyphs[]{0xE790, 0xE8B7, 0xF012, 0xE737, 0xE90F, 0xE765};
        std::array<StackPanel, std::size(titles)> pages;
        for (uint32_t index = 0; index < pages.size(); ++index) {
            pages[index] = page(titles[index]);
            NavigationViewItem item;
            item.Content(box_value(titles[index]));
            item.Icon(icon(glyphs[index], 0xB3C4DA));
            item.Tag(box_value(index));
            settingsNavigation.MenuItems().Append(item);
        }

        auto toggle = [&](StackPanel const& page, wchar_t glyph, wchar_t const* label,
            wchar_t const* subtitle, bool enabled, std::function<void(bool)> set, wchar_t const* id = nullptr) {
            ToggleSwitch control;
            control.IsOn(enabled);
            nameControl(control, label, id);
            control.Toggled([set = std::move(set)](auto const& sender, auto&&) { set(sender.template as<ToggleSwitch>().IsOn()); });
            setting(page, glyph, label, subtitle, control);
        };
        auto preference = [&](StackPanel const& page, wchar_t glyph, wchar_t const* label, wchar_t const* subtitle,
            wchar_t const* key, bool Browser::* property, std::function<void()> changed = {}) {
            toggle(page, glyph, label, subtitle, this->*property, [this, property, key, changed = std::move(changed)](bool on) {
                this->*property = on;
                saveDisplayPreference(key, on);
                if (changed) changed();
            }, key);
        };
        auto updateRows = [this] { updateVisibleRows(list, false); updateVisibleRows(get<ListView>(L"DestList"), true); };
        auto reloadLists = [this] { refresh(); if (split) loadDestination(destinationDir); };

        const auto& appearance = pages[0];
        section(appearance, L"File icons");
        preference(appearance, 0xE943, L"Code file icons", L"Use matching language icons for source code and project files.",
            L"UseCodeFileIcons", &Browser::useCodeIcons, [this] { updateFileIcons(); });
        StackPanel samples;
        samples.Orientation(Orientation::Horizontal);
        samples.Spacing(13);
        for (auto const& [label, color] : std::array<std::pair<wchar_t const*, unsigned>, 6>{{
            {L"LUA", 0xB4A6FF}, {L"PY", 0x83C9FF}, {L"JS", 0xF7D978}, {L"TS", 0x78C1FC}, {L"C++", 0x99AEFF}, {L"RS", 0xFAB083}}}) {
            auto sample = makeCodeIcon(label, color);
            sample.Width(32);
            sample.Height(32);
            samples.Children().Append(sample);
        }
        appearance.Children().Append(card(samples));
        preference(appearance, 0xE8A5, L"Windows file icons", L"Use Windows icons for folders and files without a code icon.",
            L"UseFileIcons", &Browser::useFileIcons, [this] { updateFileIcons(); });
        section(appearance, L"Layout");
        auto density = options(L"", {L"Compact", L"Comfortable"}, comfortable ? 1 : 0);
        nameControl(density, L"Listing density", L"ListingDensity");
        density.SelectionChanged([this](auto const& sender, auto&&) { setDensity(sender.template as<ComboBox>().SelectedIndex() == 1); });
        setting(appearance, 0xE8FD, L"Listing density", L"Choose the spacing between files and folders.", density);
        toggle(appearance, 0xE700, L"Show sidebar", L"Show Home, Quick access, and drives when there is room.", sidebar,
            [this](bool on) { setSidebar(on); }, L"Sidebar");
        preference(appearance, 0xE8FD, L"Show row grid lines", L"Draw separators between rows in Details view.",
            L"ShowGridLines", &Browser::showGrid, updateRows);
        preference(appearance, 0xE73E, L"Highlight the full selected row", L"Add a tinted background to the selected item.",
            L"FullRowSelection", &Browser::fullRow, updateRows);

        const auto& manager = pages[1];
        section(manager, L"Browsing");
        preference(manager, 0xE74A, L"Show parent folder row", L"Add an up-level entry to folder and archive listings.",
            L"ShowParent", &Browser::showParent, [this] { refresh(); });
        preference(manager, 0xE8B7, L"Show hidden and system files", L"Include hidden and system files in directory listings.",
            L"ShowHidden", &Browser::showHidden, reloadLists);
        toggle(manager, 0xE72C, L"Auto refresh", L"Update the current listing when its source changes.", autoRefresh,
            [this](bool on) { if (on != autoRefresh) toggleAutoRefresh(); }, L"AutoRefresh");
        preference(manager, 0xE8B0, L"Single-click to open items", L"Open a file or folder with one click.",
            L"SingleClick", &Browser::singleClick, [this] { list.IsItemClickEnabled(singleClick); });
        preference(manager, 0xE762, L"Toggle selection without Ctrl", L"Click individual items to add or remove them from the selection.",
            L"AlternativeSelection", &Browser::alternativeSelection, [this] {
                list.SelectionMode(alternativeSelection ? ListViewSelectionMode::Multiple : ListViewSelectionMode::Extended);
            });
        section(manager, L"History");
        auto clear = action(L"Clear history");
        clear.IsEnabled(!recent.empty());
        clear.Click([this](auto const& sender, auto&&) {
            recent.clear();
            savePaths(L"Recent", recent);
            sender.template as<Button>().IsEnabled(false);
            if (place().disk.empty()) refresh();
        });
        setting(manager, 0xE81C, L"Recent archives", L"Clear the recent archives shown on Home.", clear);

        const auto& archives = pages[2];
        section(archives, L"Archive engine");
        toggle(archives, 0xE950, L"Use large memory pages when available", L"Allow the archive engine to use large pages when Windows permits it.",
            displayPreference(L"LargePages", 0) != 0, [](bool on) { saveDisplayPreference(L"LargePages", on); }, L"LargePages");
        TextBox memory;
        memory.Width(122);
        memory.PlaceholderText(L"Automatic");
        memory.MaxLength(7);
        nameControl(memory, L"Extraction memory limit in GB", L"ExtractionMemoryGiB");
        if (auto limit = displayPreference(L"ExtractionMemoryGiB", 0)) memory.Text(std::to_wstring(limit));
        setting(archives, 0xE9F9, L"Extraction memory limit in GB", L"Leave blank to let the engine choose automatically.", memory);

        auto pathField = [&](StackPanel const& fields, wchar_t const* title, wchar_t const* key,
            wchar_t const* placeholder, bool folder = false) {
            Grid row;
            row.ColumnSpacing(8);
            ColumnDefinition pathColumn, buttonColumn;
            pathColumn.Width({1, GridUnitType::Star});
            buttonColumn.Width({1, GridUnitType::Auto});
            row.ColumnDefinitions().Append(pathColumn);
            row.ColumnDefinitions().Append(buttonColumn);
            TextBox path;
            path.Header(box_value(title));
            path.PlaceholderText(placeholder);
            nameControl(path, title, key);
            auto value = loadPaths(key);
            if (!value.empty()) path.Text(value.front().wstring());
            row.Children().Append(path);
            auto browse = action(L"Browse");
            const auto caption = wstring(L"Browse for ") + title;
            nameControl(browse, caption.c_str());
            browse.VerticalAlignment(VerticalAlignment::Bottom);
            Grid::SetColumn(browse, 1);
            row.Children().Append(browse);
            browse.Click([this, handle, folder, caption, path](auto&&, auto&&) {
                auto result = pick(folder, false, handle, caption.c_str());
                if (!result.empty()) path.Text(result.front().wstring());
            });
            fields.Children().Append(row);
            return path;
        };
        StackPanel working;
        working.Spacing(8);
        auto workDirectory = pathField(working, L"Archive working folder", L"ArchiveWorkDirectory", L"Use the default location", true);
        archives.Children().Append(card(working));
        auto archiveSave = action(L"Save archive settings");
        InfoBar archiveStatus;
        archiveSave.Click([memory, workDirectory, archiveStatus](auto&&, auto&&) {
            const wstring limit(memory.Text());
            const fs::path folder(workDirectory.Text().c_str());
            const auto gib = limit.empty() || limit.size() > 7 || limit.find_first_not_of(L"0123456789") != wstring::npos ? 0 : std::stoul(limit);
            std::error_code error;
            if ((!limit.empty() && !gib) || (!folder.empty() && (!folder.is_absolute() || !fs::is_directory(folder, error)))) {
                statusMessage(archiveStatus, InfoBarSeverity::Error, L"Enter a positive memory limit and choose an existing working folder.");
                return;
            }
            savePaths(L"ArchiveWorkDirectory", folder.empty() ? Paths{} : Paths{folder});
            saveDisplayPreference(L"ExtractionMemoryGiB", gib);
            statusMessage(archiveStatus, InfoBarSeverity::Success, L"Archive settings saved.");
        });
        archives.Children().Append(archiveSave);
        archives.Children().Append(archiveStatus);

        const auto& windows = pages[3];
        section(windows, L"File associations");
        auto defaults = action(L"Open default apps");
        defaults.Click([handle](auto&&, auto&&) { ShellExecuteW(handle, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL); });
        setting(windows, 0xE8A7, L"Windows default apps", L"Choose which archive formats open with QuinZip.", defaults);
        section(windows, L"Context menus");
        preference(windows, 0xE712, L"Show Windows context menu command", L"Open the system context menu from a QuinZip folder.",
            L"ShowSystemMenu", &Browser::showSystemMenu);
        StackPanel commands;
        commands.Spacing(6);
        commands.Children().Append(heading(L"QuinZip commands in File Explorer", 15));
        std::array<CheckBox, std::size(explorerCommands)> choices;
        for (size_t i = 0; i < choices.size(); ++i) {
            auto const& command = explorerCommands[i];
            auto key = L"Software\\Classes\\AllFilesystemObjects\\shell\\QuinZip\\shell\\" + wstring(command.key);
            DWORD size = 0;
            choices[i].Content(box_value(command.label));
            choices[i].IsChecked(RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"MUIVerb", RRF_RT_REG_SZ,
                nullptr, nullptr, &size) == ERROR_SUCCESS);
            commands.Children().Append(choices[i]);
        }
        windows.Children().Append(card(commands));
        auto apply = action(L"Apply Explorer commands");
        InfoBar explorerStatus;
        apply.Click([this, choices, explorerStatus](auto const& sender, auto&&) {
            wstring actions;
            for (size_t i = 0; i < choices.size(); ++i) {
                if (!checked(choices[i])) continue;
                if (!actions.empty()) actions += L',';
                actions += explorerCommands[i].argument;
            }
            applyExplorerCommands(std::move(actions), sender.template as<Button>(), explorerStatus);
        });
        windows.Children().Append(apply);
        windows.Children().Append(explorerStatus);

        const auto& tools = pages[4];
        section(tools, L"Executable paths");
        StackPanel toolPaths;
        toolPaths.Spacing(12);
        auto viewer = pathField(toolPaths, L"File viewer", L"FileViewer", L"Use QuinZip Preview");
        auto editor = pathField(toolPaths, L"Text editor", L"FileEditor", L"Use Notepad");
        auto compare = pathField(toolPaths, L"File comparison tool", L"CompareProgram", L"Choose a comparison tool");
        tools.Children().Append(card(toolPaths));
        auto toolSave = action(L"Save tool paths");
        InfoBar toolStatus;
        toolSave.Click([viewer, editor, compare, toolStatus](auto&&, auto&&) {
            const fs::path paths[]{viewer.Text().c_str(), editor.Text().c_str(), compare.Text().c_str()};
            for (auto const& path : paths) {
                std::error_code error;
                if (!path.empty() && (!path.is_absolute() || !fs::is_regular_file(path, error) || _wcsicmp(path.extension().c_str(), L".exe"))) {
                    statusMessage(toolStatus, InfoBarSeverity::Error, L"Choose an existing executable by its full path.");
                    return;
                }
            }
            const wchar_t* keys[]{L"FileViewer", L"FileEditor", L"CompareProgram"};
            for (size_t i = 0; i < std::size(keys); ++i) savePaths(keys[i], paths[i].empty() ? Paths{} : Paths{paths[i]});
            statusMessage(toolStatus, InfoBarSeverity::Success, L"Tool paths saved.");
        });
        tools.Children().Append(toolSave);
        tools.Children().Append(toolStatus);

        const auto& shortcuts = pages[5];
        section(shortcuts, L"Navigation");
        setting(shortcuts, 0xE72B, L"Back and forward", L"Alt + Left / Right or the mouse side buttons");
        setting(shortcuts, 0xE74A, L"Parent folder", L"Alt + Up");
        setting(shortcuts, 0xE72C, L"Refresh", L"F5");
        setting(shortcuts, 0xE710, L"Open or close a tab", L"Ctrl + T / W");
        setting(shortcuts, 0xE70F, L"Edit the address", L"Ctrl + L");
        setting(shortcuts, 0xE721, L"Search the current listing", L"Ctrl + F");
        section(shortcuts, L"Archives");
        setting(shortcuts, 0xF012, L"Create or open an archive", L"Ctrl + N / O");
        setting(shortcuts, 0xE896, L"Extract files", L"Ctrl + E");
        setting(shortcuts, 0xE8A7, L"Preview and Destination panes", L"Alt + P / F9");

        settingsNavigation.SelectionChanged([pages, scroll](auto&&, NavigationViewSelectionChangedEventArgs const& e) {
            if (auto item = e.SelectedItem().try_as<NavigationViewItem>()) {
                scroll.Content(pages[unbox_value<uint32_t>(item.Tag())]);
                scroll.ChangeView(nullptr, box_value(0.0).as<Windows::Foundation::IReference<double>>(), nullptr, true);
            }
        });
        scroll.Content(pages[static_cast<size_t>(selected)]);
        settingsNavigation.SelectedItem(settingsNavigation.MenuItems().GetAt(static_cast<uint32_t>(selected)));
        settingsWindow.Content(content);
        settingsWindow.Activate();
    } catch (hresult_error const& error) {
        if (settingsWindow) settingsWindow.Close();
        info(L"Settings could not open", error.message().c_str());
    }
}
}
