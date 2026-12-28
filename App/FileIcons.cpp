#include "pch.h"
#include "Browser.h"
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <string_view>

namespace qz {
namespace {
struct CodeStyle {
    wchar_t const* abbreviation;
    unsigned color;
    std::wstring_view extensions;
};

constexpr CodeStyle codeStyles[] = {
    {L"LUA", 0xB4A6FF, L"lua luau"},
    {L"PY", 0x83C9FF, L"py pyw pyi"},
    {L"JS", 0xF7D978, L"js mjs cjs"},
    {L"TS", 0x78C1FC, L"ts mts cts"},
    {L"JSX", 0x80DEEF, L"jsx"},
    {L"TSX", 0x80DEEF, L"tsx"},
    {L"C", 0x91B5FF, L"c"},
    {L"C++", 0x99AEFF, L"cpp cxx cc c++ ixx cppm"},
    {L"H", 0xB6B8F7, L"h hpp hxx hh inl"},
    {L"C#", 0xC9AAFF, L"cs csx"},
    {L"F#", 0x8ED9EF, L"fs fsx fsi"},
    {L"JV", 0xF69B85, L"java"},
    {L"KT", 0xD2A2FF, L"kt kts"},
    {L"SC", 0xF99EAA, L"scala sc"},
    {L"GO", 0x84DAEE, L"go"},
    {L"RS", 0xFAB083, L"rs"},
    {L"SW", 0xFFA887, L"swift"},
    {L"RB", 0xFFA3AB, L"rb rake gemspec"},
    {L"PHP", 0xB0AEDF, L"php php3 phtml"},
    {L"PL", 0x97C3EC, L"pl pm"},
    {L"R", 0x93C5FA, L"r rmd"},
    {L"JL", 0xCFACF1, L"jl"},
    {L"D", 0xF0A5A1, L"d di"},
    {L"ZIG", 0xFFC17B, L"zig zon"},
    {L"HS", 0xC6AAF3, L"hs lhs"},
    {L"EX", 0xC6AAF3, L"ex exs"},
    {L"ERL", 0xFB9BAF, L"erl hrl"},
    {L"ML", 0xFFB877, L"ml mli"},
    {L"VB", 0xA1B6FB, L"vb vbs bas"},
    {L"PS", 0x92BDFB, L"ps1 psm1 psd1"},
    {L"SH", 0xA7DC91, L"sh bash zsh fish ksh"},
    {L"CMD", 0xA9D5A9, L"bat cmd"},
    {L"ASM", 0xF1B1C3, L"asm s inc"},
    {L"GL", 0xB1D99C, L"glsl vert frag hlsl shader wgsl"},
    {L"<>", 0xFFAE8A, L"html htm xhtml astro svelte"},
    {L"VUE", 0x94DDB4, L"vue"},
    {L"CSS", 0xA4B8FF, L"css scss sass less"},
    {L"{}", 0xE6CF89, L"json jsonc json5 ipynb"},
    {L"YML", 0xF2ABBA, L"yaml yml"},
    {L"XML", 0xF9B691, L"xml xsd xsl xslt xaml plist svg csproj vcxproj props targets"},
    {L"CFG", 0xA9CDCB, L"toml ini conf cfg properties env editorconfig"},
    {L"SQL", 0x91DCE0, L"sql psql"},
    {L"MD", 0xA8BFED, L"md mdx markdown rst adoc"},
    {L"BLD", 0xA8DDBD, L"cmake make ninja gradle bazel"},
    {L"TF", 0xBEA7FA, L"tf tfvars hcl"},
};
constexpr CodeStyle docker{L"DKR", 0x85C9F6, {}}, build{L"BLD", 0xA8DDBD, {}};
constexpr CodeStyle git{L"GIT", 0xFAAB8E, {}}, settings{L"CFG", 0xA9CDCB, {}};

CodeStyle const* codeStyle(Entry const& entry) {
    if (entry.folder || entry.parent || entry.encrypted) return nullptr;
    auto name = entry.path.filename().wstring();
    CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
    const std::wstring_view file(name);
    if (file == L"dockerfile" || file.starts_with(L"dockerfile.") || file == L".dockerignore") return &docker;
    if (file == L"makefile" || file == L"gnumakefile" || file == L"cmakelists.txt") return &build;
    if (file == L".gitignore" || file == L".gitattributes" || file == L".gitmodules" || file == L".gitconfig") return &git;
    if (file == L".editorconfig" || file == L".env" || file.starts_with(L".env.")) return &settings;
    const auto dot = file.rfind(L'.');
    if (dot == std::wstring_view::npos || dot + 1 == file.size()) return nullptr;
    const auto extension = file.substr(dot + 1);
    for (auto const& style : codeStyles) {
        auto position = style.extensions.find(extension);
        while (position != std::wstring_view::npos) {
            const auto end = position + extension.size();
            if ((!position || style.extensions[position - 1] == L' ') &&
                (end == style.extensions.size() || style.extensions[end] == L' ')) return &style;
            position = style.extensions.find(extension, position + 1);
        }
    }
    return nullptr;
}
}

void Browser::colorCodeIcon(Viewbox const& view, wchar_t const* abbreviation, unsigned color) {
    const auto parts = view.Child().as<Grid>().Children();
    auto accent = brush(color);
    parts.GetAt(0).as<Shapes::Path>().Stroke(accent);
    parts.GetAt(1).as<Shapes::Path>().Stroke(accent);
    auto badge = parts.GetAt(2).as<Border>();
    badge.Background(accent);
    badge.Child().as<TextBlock>().Text(abbreviation);
}

Viewbox Browser::makeCodeIcon(wchar_t const* abbreviation, unsigned color) {
    auto view = root.Resources().Lookup(box_value(L"CodeFileIcon")).as<DataTemplate>().LoadContent().as<Viewbox>();
    colorCodeIcon(view, abbreviation, color);
    return view;
}

void Browser::setRowIcon(Grid const& cell, Entry const& entry) {
    auto children = cell.Children();
    auto glyph = children.GetAt(0).as<FontIcon>();
    auto image = children.GetAt(1).as<Image>();
    auto code = children.Size() > 2 ? children.GetAt(2).as<Viewbox>() : nullptr;
    const auto style = useCodeIcons ? codeStyle(entry) : nullptr;
    if (style) {
        if (code) colorCodeIcon(code, style->abbreviation, style->color);
        else {
            code = makeCodeIcon(style->abbreviation, style->color);
            code.Width(image.Width() > 20 ? 36 : 18);
            code.Height(code.Width());
            children.Append(code);
        }
    }
    if (code) show(code, style != nullptr);
    auto source = !style && useFileIcons && !entry.parent ? fileIcon(entry) : nullptr;
    image.Source(source);
    show(image, source != nullptr);
    show(glyph, !style && !source);
    if (!style && !source) {
        const bool archive = !entry.folder && isArchive(entry.path);
        glyph.Glyph(entry.parent ? L"\uE74A" : entry.folder ? L"\uE8B7" : entry.encrypted ? L"\uE72E" : archive ? L"\uF012" : L"\uE8A5");
        glyph.Foreground(brush(entry.folder ? 0xF5C464 : archive ? 0x74D8BE : 0x97B8EF));
    }
}

void Browser::updateFileIcons() {
    auto update = [this](ListView const& view, bool destination) {
        auto panel = view.ItemsPanelRoot();
        if (!panel) return;
        for (auto const& child : panel.Children()) {
            auto row = child.try_as<ListViewItem>();
            if (!row) continue;
            const int index = view.IndexFromContainer(row);
            if (index < 0 || size_t(index) >= (destination ? destinationItems.entries.size() : rows.size())) continue;
            if (auto grid = row.ContentTemplateRoot().try_as<Grid>()) {
                auto const& entry = destination ? destinationItems.entries[index] : listing.entries[rows[index]];
                setRowIcon(grid.Children().GetAt(0).as<Grid>(), entry);
            }
        }
    };
    update(list, false);
    update(get<ListView>(L"DestList"), true);
}
}
