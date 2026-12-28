#include "TextPreview.h"
#include <Scintilla.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shlwapi.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <map>
#include <optional>
#include <string_view>

namespace qz {
namespace {

std::wstring wide(std::string_view text, UINT codePage = CP_UTF8, DWORD flags = 0) {
    if (text.empty()) return {};
    const auto length = MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!length) return {};
    std::wstring result(length, L'\0');
    MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const auto length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(length, '\0');
    if (length) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
    return result;
}

std::string trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    text.erase(0, first);
    text.erase(text.find_last_not_of(" \t\r\n") + 1);
    return text;
}

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

enum class Encoding : UINT { Auto, Utf8 = CP_UTF8, Utf16LE = 1200, Utf16BE = 1201,
    Utf32LE = 12000, Utf32BE = 12001, Western = 1252, Cyrillic = 1251, Local = 0xffff,
    ShiftJis = 932, Chinese = 54936, Big5 = 950, Korean = 949 };

constexpr std::pair<Encoding, const wchar_t*> encodings[] = {
    {Encoding::Auto, L"Auto encoding"}, {Encoding::Utf8, L"UTF-8"},
    {Encoding::Utf16LE, L"UTF-16 LE"}, {Encoding::Utf16BE, L"UTF-16 BE"},
    {Encoding::Utf32LE, L"UTF-32 LE"}, {Encoding::Utf32BE, L"UTF-32 BE"},
    {Encoding::Western, L"Windows-1252"}, {Encoding::Cyrillic, L"Windows-1251"},
    {Encoding::Local, L"System code page"}, {Encoding::ShiftJis, L"Shift JIS"},
    {Encoding::Chinese, L"GB18030"}, {Encoding::Big5, L"Big5"}, {Encoding::Korean, L"Korean (949)"}
};

Encoding unicodeBom(std::string_view raw, size_t& skip) {
    if (raw.starts_with(std::string_view("\xff\xfe\x00\x00", 4))) { skip = 4; return Encoding::Utf32LE; }
    if (raw.starts_with(std::string_view("\x00\x00\xfe\xff", 4))) { skip = 4; return Encoding::Utf32BE; }
    if (raw.starts_with("\xef\xbb\xbf")) { skip = 3; return Encoding::Utf8; }
    if (raw.starts_with("\xff\xfe")) { skip = 2; return Encoding::Utf16LE; }
    if (raw.starts_with("\xfe\xff")) { skip = 2; return Encoding::Utf16BE; }
    return Encoding::Auto;
}

Encoding guessUtf16(std::string_view raw) {
    const auto pairs = std::min<size_t>(raw.size() / 2, 1024);
    if (pairs < 3) return Encoding::Auto;
    size_t left = 0, right = 0;
    for (size_t i = 0; i < pairs; ++i) {
        left += raw[2 * i] == 0;
        right += raw[2 * i + 1] == 0;
    }
    if (right > pairs * 3 / 5 && left < pairs / 8 + 1) return Encoding::Utf16LE;
    if (left > pairs * 3 / 5 && right < pairs / 8 + 1) return Encoding::Utf16BE;
    return Encoding::Auto;
}

bool looksLikeText(std::wstring_view text) {
    size_t controls = 0;
    for (auto c : text) {
        if (c == 0) return false;
        if ((c < 32 && c != L'\t' && c != L'\r' && c != L'\n' && c != L'\f' && c != L'\x1b') ||
            (c >= 0x7f && c <= 0x9f))
            ++controls;
    }
    return controls <= std::max<size_t>(2, text.size() / 40);
}

std::wstring unicodeUnits(std::string_view raw, Encoding encoding) {
    const bool sixteen = encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE;
    const bool little = encoding == Encoding::Utf16LE || encoding == Encoding::Utf32LE;
    const size_t width = sixteen ? 2 : 4;
    std::wstring result;
    result.reserve(raw.size() / width);
    for (size_t offset = 0; offset + width <= raw.size(); offset += width) {
        uint32_t code = 0;
        for (size_t i = 0; i < width; ++i) {
            const auto byte = static_cast<unsigned char>(raw[offset + (little ? width - 1 - i : i)]);
            code = (code << 8) | byte;
        }
        if (sixteen || code < 0xd800 || (code > 0xdfff && code <= 0xffff)) {
            result.push_back(static_cast<wchar_t>(code));
        } else if (code >= 0x10000 && code <= 0x10ffff) {
            code -= 0x10000;
            result.push_back(static_cast<wchar_t>(0xd800 + (code >> 10)));
            result.push_back(static_cast<wchar_t>(0xdc00 + (code & 0x3ff)));
        } else result.push_back(L'\ufffd');
    }
    if (sixteen && !result.empty() && result.back() >= 0xd800 && result.back() <= 0xdbff)
        result.pop_back();
    return result;
}

struct Decoded {
    std::string text;
    Encoding encoding = Encoding::Utf8;
};

std::optional<Decoded> decode(PreviewData const& data, Encoding requested) {
    if (data.bytes.empty()) return Decoded{};
    auto raw = std::string_view(reinterpret_cast<const char*>(data.bytes.data()), data.bytes.size());
    size_t skip = 0;
    const auto bom = unicodeBom(raw, skip);
    auto encoding = requested == Encoding::Auto ? bom : requested;
    if (encoding == bom) raw.remove_prefix(skip);
    if (encoding == Encoding::Auto) encoding = guessUtf16(raw);
    std::wstring decoded;
    if (encoding == Encoding::Auto || encoding == Encoding::Utf8) {
        auto candidate = raw;
        decoded = wide(candidate, CP_UTF8, MB_ERR_INVALID_CHARS);
        for (int i = 0; decoded.empty() && data.truncated && i < 3 && candidate.size() > 1; ++i) {
            candidate.remove_suffix(1);
            decoded = wide(candidate, CP_UTF8, MB_ERR_INVALID_CHARS);
        }
        if (!decoded.empty() || raw.empty()) encoding = Encoding::Utf8;
        else if (requested == Encoding::Utf8 || bom == Encoding::Utf8) decoded = wide(raw);
        else encoding = Encoding::Western;
    }
    if (encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE ||
        encoding == Encoding::Utf32LE || encoding == Encoding::Utf32BE) {
        decoded = unicodeUnits(raw, encoding);
    } else if (encoding != Encoding::Utf8) {
        decoded = wide(raw, encoding == Encoding::Local ? CP_ACP : static_cast<UINT>(encoding));
    }
    if ((!raw.empty() && decoded.empty()) || !looksLikeText(decoded)) return std::nullopt;
    return Decoded{utf8(decoded), encoding};
}

// Load only the data needed for lexing from the bundled SciTE language profiles.
// Command, tool and extension properties are never interpreted.
class Languages {
    std::map<std::string, std::string> values;

    std::string expand(std::string_view value, int depth = 0) const {
        if (depth == 12) return {};
        std::string result;
        while (!value.empty() && result.size() < 65536) {
            const auto start = value.find("$(");
            if (start == std::string_view::npos) {
                result.append(value);
                break;
            }
            result.append(value.substr(0, start));
            const auto end = value.find(')', start + 2);
            if (end == std::string_view::npos) break;
            if (auto it = values.find(std::string(value.substr(start + 2, end - start - 2))); it != values.end())
                result += expand(it->second, depth + 1);
            value.remove_prefix(end + 1);
        }
        return result;
    }

    void load(fs::path const& path) {
        std::ifstream file(path, std::ios::binary);
        std::string line, statement;
        while (std::getline(file, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (statement.empty() && (line.empty() || line[0] == '#' || line[0] == ' ' || line[0] == '\t')) continue;
            const bool continuation = !line.empty() && line.back() == '\\';
            if (continuation) line.pop_back();
            statement += line;
            if (continuation) { statement += ' '; continue; }
            const auto equals = statement.find('=');
            if (equals != std::string::npos)
                values[trim(statement.substr(0, equals))] = trim(statement.substr(equals + 1));
            statement.clear();
        }
    }

    bool matches(std::string const& expression, wstring const& file) const {
        const auto mask = wide(expand(expression));
        return !mask.empty() && PathMatchSpecExW(file.c_str(), mask.c_str(), PMSF_MULTIPLE | PMSF_DONT_STRIP_SPACES) == S_OK;
    }

public:
    Languages() {
        std::error_code error;
        const auto directory = bin() / L"Preview" / L"Languages";
        for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
            if (it->path().extension() == L".properties") load(it->path());
        }
    }

    std::string lexer(wstring const& name, std::string_view text) const {
        const auto file = fs::path(name).filename().wstring();
        if (_wcsicmp(file.c_str(), L"Dockerfile") == 0 || _wcsicmp(file.c_str(), L"Containerfile") == 0) return "dockerfile";
        if (fs::path(file).extension() == L".tsx" || fs::path(file).extension() == L".jsx") return "cpp";
        for (auto const& [key, value] : values) {
            if (key.starts_with("lexer.") && matches(key.substr(6), file))
                return expand(value);
        }
        if (text.starts_with("#!")) {
            const auto shebang = text.substr(0, text.find('\n'));
            for (auto const& [interpreter, lexer] : std::array<std::pair<std::string_view, const char*>, 6>{
                {{"python","python"},{"bash","bash"},{"sh","bash"},{"ruby","ruby"},{"node","cpp"},{"perl","perl"}}})
                if (shebang.find(interpreter) != std::string_view::npos) return lexer;
        }
        return {};
    }

    void configure(HWND editor, std::string const& lexer, wstring const& name) const {
        auto file = fs::path(name).filename().wstring();
        const auto suffix = lower(utf8(fs::path(file).extension().wstring()));
        if (suffix == ".jsx" || suffix == ".tsx") file = L"preview.js";
        if (this->lexer(file, {}) != lexer) {
            for (auto const& [key, value] : values) {
                if (!key.starts_with("lexer.") || value != lexer) continue;
                auto mask = expand(key.substr(6));
                mask = mask.substr(0, mask.find(';'));
                if (mask.find('*') != std::string::npos) mask.replace(mask.find('*'), 1, "preview");
                if (!mask.empty()) { file = wide(mask); break; }
            }
        }
        for (unsigned i = 0; i < 9; ++i) SendMessageW(editor, SCI_SETKEYWORDS, i, reinterpret_cast<LPARAM>(""));
        const auto propertyPrefix = "lexer." + lexer + ".";
        for (auto const& [key, value] : values) {
            if (key.starts_with(propertyPrefix)) {
                const auto expanded = expand(value);
                SendMessageW(editor, SCI_SETPROPERTY, reinterpret_cast<WPARAM>(key.c_str()), reinterpret_cast<LPARAM>(expanded.c_str()));
            } else if (key.starts_with("keywords")) {
                const auto dot = key.find('.');
                if (dot == std::string::npos || !matches(key.substr(dot + 1), file)) continue;
                unsigned index = 0;
                if (dot != 8) {
                    if (dot != 9 || key[8] < '2' || key[8] > '9') continue;
                    index = key[8] - '1';
                }
                const auto expanded = expand(value);
                SendMessageW(editor, SCI_SETKEYWORDS, index, reinterpret_cast<LPARAM>(expanded.c_str()));
            }
        }
    }

    void applyProfileColors(HWND editor, std::string const& lexer) const {
        const auto prefix = "style." + lexer + ".";
        for (auto entry = values.lower_bound(prefix); entry != values.end() && entry->first.starts_with(prefix); ++entry) {
            auto suffix = std::string_view(entry->first).substr(prefix.size());
            if (suffix.empty() || suffix.size() > 3 ||
                suffix.find_first_not_of("0123456789") != std::string::npos) continue;
            unsigned style = 0;
            for (auto digit : suffix) style = style * 10 + digit - '0';
            if (style > 255 || (style >= STYLE_DEFAULT && style <= STYLE_LASTPREDEFINED)) continue;
            auto value = expand(entry->second);
            auto color = value.rfind("fore:#");
            if (color == std::string::npos || color + 12 > value.size()) continue;
            uint32_t rgb = 0;
            bool valid = true;
            for (auto c : lower(value.substr(color + 6, 6))) {
                if (c >= '0' && c <= '9') rgb = (rgb << 4) | (c - '0');
                else if (c >= 'a' && c <= 'f') rgb = (rgb << 4) | (c - 'a' + 10);
                else { valid = false; break; }
            }
            if (!valid) continue;
            int red = (rgb >> 16) & 255, green = (rgb >> 8) & 255, blue = rgb & 255;
            // SciTE profiles use colors for a light editor. Lift the foreground
            // luminance without losing the hue of each syntax group.
            const auto shade = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
            const auto blend = shade < 164 ? (164 - shade) / (255 - shade) : 0.0;
            const auto channel = [blend](int value) { return static_cast<int>(value + (255 - value) * blend + 0.5); };
            COLORREF foreground = RGB(channel(red), channel(green), channel(blue));
            if (std::max({red, green, blue}) - std::min({red, green, blue}) < 10)
                foreground = shade < 32 ? RGB(222, 228, 239) : RGB(172, 187, 208);
            SendMessageW(editor, SCI_STYLESETFORE, style, foreground);
        }
    }
};

struct Runtime {
    using CreateLexer = void* (*)(const char*);
    using LexerCount = unsigned (*)();
    using LexerName = void (*)(unsigned, char*, unsigned);
    HMODULE editor = nullptr, lexer = nullptr;
    CreateLexer create = nullptr;
    std::vector<std::string> names;
    Languages profiles;
    Runtime() {
        const auto dir = bin() / L"Preview";
        constexpr auto flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
        editor = LoadLibraryExW((dir / L"Scintilla.dll").c_str(), nullptr, flags);
        lexer = LoadLibraryExW((dir / L"Lexilla.dll").c_str(), nullptr, flags);
        if (!lexer) return;
        create = reinterpret_cast<CreateLexer>(GetProcAddress(lexer, "CreateLexer"));
        auto count = reinterpret_cast<LexerCount>(GetProcAddress(lexer, "GetLexerCount"));
        auto getName = reinterpret_cast<LexerName>(GetProcAddress(lexer, "GetLexerName"));
        if (count && getName) {
            for (unsigned i = 0, total = count(); i < total; ++i) {
                char name[128]{};
                getName(i, name, sizeof(name));
                if (*name && std::string_view(name) != "null") names.emplace_back(name);
            }
            std::sort(names.begin(), names.end());
        }
    }
};

Runtime& runtime() {
    static Runtime instance;
    return instance;
}

std::string styleMetadata(HWND editor, UINT operation, unsigned style) {
    const auto size = SendMessageW(editor, operation, style, 0);
    if (size <= 0 || size > 1024) return {};
    std::string result(size + 1, '\0');
    SendMessageW(editor, operation, style, reinterpret_cast<LPARAM>(result.data()));
    result.resize(size);
    return lower(std::move(result));
}

COLORREF syntaxColor(std::string_view tags) {
    const auto has = [tags](std::string_view word) { return tags.find(word) != std::string_view::npos; };
    if (has("error")) return RGB(255, 143, 150);
    if (has("comment")) return RGB(129, 162, 140);
    if (has("string") || has("character") || has("regex")) return RGB(235, 180, 129);
    if (has("number") || has("literal numeric")) return RGB(163, 214, 172);
    if (has("keyword") || has("preprocessor") || has("heading") || has("word")) return RGB(194, 158, 247);
    if (has("operator") || has("punctuation") || has("delimiter")) return RGB(142, 204, 226);
    if (has("function") || has("class") || has("type") || has("tag") || has("attribute") || has("property"))
        return RGB(140, 193, 255);
    return RGB(220, 226, 237);
}

constexpr COLORREF surface = RGB(23, 26, 33);
constexpr COLORREF chrome = RGB(33, 38, 48);
constexpr COLORREF foreground = RGB(222, 228, 239);
constexpr COLORREF secondary = RGB(167, 182, 205);
enum ControlId { SyntaxId = 500, EncodingId, SearchId, NextId, StatusId, EditorId };
constexpr wchar_t previewClass[] = L"QuinZip.TextPreview";

void styleEditor(HWND editor, std::string& lexerName, wstring const& name) {
    auto& dependencies = runtime();
    auto sci = [editor](UINT message, WPARAM arg = 0, LPARAM value = 0) {
        return SendMessageW(editor, message, arg, value);
    };
    auto lexer = lexerName.empty() || !dependencies.create ? nullptr : dependencies.create(lexerName.c_str());
    if (!lexer) lexerName.clear();
    sci(SCI_SETILEXER, 0, reinterpret_cast<LPARAM>(lexer));
    sci(SCI_STYLESETFORE, STYLE_DEFAULT, foreground);
    sci(SCI_STYLESETBACK, STYLE_DEFAULT, surface);
    sci(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>("Consolas"));
    sci(SCI_STYLESETSIZE, STYLE_DEFAULT, 11);
    sci(SCI_STYLECLEARALL);
    sci(SCI_STYLESETBACK, STYLE_LINENUMBER, RGB(29, 34, 43));
    sci(SCI_STYLESETFORE, STYLE_LINENUMBER, RGB(130, 148, 176));
    sci(SCI_STYLESETBACK, STYLE_INDENTGUIDE, RGB(46, 54, 70));
    sci(SCI_STYLESETFORE, STYLE_INDENTGUIDE, RGB(66, 77, 94));
    if (lexer) {
        dependencies.profiles.configure(editor, lexerName, name);
        dependencies.profiles.applyProfileColors(editor, lexerName);
        const auto count = sci(SCI_GETNAMEDSTYLES);
        for (int i = 0; i < count && i < 256; ++i) {
            if (i >= STYLE_DEFAULT && i <= STYLE_LASTPREDEFINED) continue;
            auto tags = styleMetadata(editor, SCI_TAGSOFSTYLE, i);
            tags += " " + styleMetadata(editor, SCI_NAMEOFSTYLE, i);
            const auto color = syntaxColor(tags);
            if (color != RGB(220, 226, 237)) sci(SCI_STYLESETFORE, i, color);
        }
        sci(SCI_COLOURISE, 0, -1);
    }
}

struct PreviewWindow {
    HWND window = nullptr, editor = nullptr, syntax = nullptr, encoding = nullptr;
    HWND search = nullptr, next = nullptr, status = nullptr;
    HFONT font = nullptr;
    HBRUSH panel = CreateSolidBrush(chrome);
    bool owned = false;
    wstring name;
    PreviewData data;
    Decoded decoded;
    std::string lexerName;

    PreviewWindow(wstring file, PreviewData source, Decoded text)
        : name(std::move(file)), data(std::move(source)), decoded(std::move(text)) {}

    ~PreviewWindow() {
        if (font) DeleteObject(font);
        if (panel) DeleteObject(panel);
    }

    LRESULT sci(UINT message, WPARAM arg = 0, LPARAM value = 0) const {
        return SendMessageW(editor, message, arg, value);
    }

    int px(int units) const { return MulDiv(units, GetDpiForWindow(window), 96); }

    HWND child(wchar_t const* type, wchar_t const* label, DWORD flags, int id) {
        return CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | flags, 0, 0, 0, 0, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    void applyFont() {
        auto old = font;
        font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        for (auto control : {syntax, encoding, search, next, status})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        for (auto control : {syntax, encoding}) {
            SendMessageW(control, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), px(24));
            SendMessageW(control, CB_SETITEMHEIGHT, 0, px(24));
        }
        if (old) DeleteObject(old);
    }

    void layout() {
        RECT bounds{};
        GetClientRect(window, &bounds);
        const auto top = px(7), margin = px(10), h = px(28);
        const auto width = bounds.right;
        MoveWindow(syntax, margin, top, px(188), px(300), TRUE);
        MoveWindow(encoding, px(206), top, px(150), px(250), TRUE);
        auto searchLeft = px(366);
        MoveWindow(search, searchLeft, top, std::max(35L, width - searchLeft - px(68)), h, TRUE);
        MoveWindow(next, width - px(60), top, px(50), h, TRUE);
        const auto editorTop = px(43), statusHeight = px(24);
        MoveWindow(editor, 0, editorTop, width, std::max(0L, bounds.bottom - editorTop - statusHeight), TRUE);
        MoveWindow(status, margin, bounds.bottom - statusHeight + px(3), width - margin * 2, statusHeight - px(3), TRUE);
        updateMargin();
    }

    void updateMargin() {
        auto digits = std::to_string(sci(SCI_GETLINECOUNT));
        auto width = sci(SCI_TEXTWIDTH, STYLE_LINENUMBER, reinterpret_cast<LPARAM>(digits.c_str()));
        sci(SCI_SETMARGINWIDTHN, 0, width + px(20));
    }

    void setStatus(wstring const& extra = {}) {
        wstring label = L"Read-only  \u00b7  " + std::to_wstring(sci(SCI_GETLINECOUNT)) + L" lines";
        for (auto const& [value, text] : encodings)
            if (value == decoded.encoding) { label += L"  \u00b7  " + wstring(text); break; }
        if (data.truncated) label += L"  \u00b7  Showing the first 2 MiB";
        if (!extra.empty()) label += L"  \u00b7  " + extra;
        SetWindowTextW(status, label.c_str());
    }

    void applySyntax() {
        const auto setting = SendMessageW(syntax, CB_GETCURSEL, 0, 0);
        auto& dependencies = runtime();
        if (setting <= 0) lexerName = dependencies.profiles.lexer(name, decoded.text);
        else if (setting == 1) lexerName.clear();
        else lexerName = dependencies.names.at(setting - 2);
        styleEditor(editor, lexerName, name);
        updateMargin();
        setStatus(lexerName.empty() ? L"Plain text" : L"Syntax: " + wide(lexerName));
    }

    void loadText() {
        sci(SCI_SETREADONLY, FALSE);
        sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(decoded.text.c_str()));
        sci(SCI_EMPTYUNDOBUFFER);
        sci(SCI_SETREADONLY, TRUE);
        applySyntax();
    }

    void findNext() {
        wchar_t query[1024]{};
        if (!GetWindowTextW(search, query, ARRAYSIZE(query))) return;
        auto term = utf8(query);
        const auto length = sci(SCI_GETLENGTH);
        sci(SCI_SETSEARCHFLAGS, 0);
        sci(SCI_SETTARGETSTART, sci(SCI_GETSELECTIONEND));
        sci(SCI_SETTARGETEND, length);
        auto at = sci(SCI_SEARCHINTARGET, term.size(), reinterpret_cast<LPARAM>(term.data()));
        if (at < 0) {
            sci(SCI_SETTARGETSTART, 0);
            sci(SCI_SETTARGETEND, length);
            at = sci(SCI_SEARCHINTARGET, term.size(), reinterpret_cast<LPARAM>(term.data()));
        }
        if (at >= 0) {
            sci(SCI_SETSEL, at, sci(SCI_GETTARGETEND));
            sci(SCI_SCROLLCARET);
            setStatus();
        } else setStatus(L"Text not found");
    }

    static LRESULT CALLBACK input(HWND control, UINT msg, WPARAM key, LPARAM value,
        UINT_PTR subclass, DWORD_PTR instance) {
        auto& self = *reinterpret_cast<PreviewWindow*>(instance);
        if (msg == WM_PAINT && (control == self.syntax || control == self.encoding)) {
            PAINTSTRUCT paint{};
            auto dc = BeginPaint(control, &paint);
            self.drawPicker(control, dc);
            EndPaint(control, &paint);
            return 0;
        }
        if (msg == WM_PRINTCLIENT && (control == self.syntax || control == self.encoding)) {
            self.drawPicker(control, reinterpret_cast<HDC>(key));
            return 0;
        }
        if (msg == WM_KEYDOWN) {
            if (key == 'F' && GetKeyState(VK_CONTROL) < 0) {
                SetFocus(self.search);
                SendMessageW(self.search, EM_SETSEL, 0, -1);
                return 0;
            }
            if (key == VK_F3 || (key == VK_RETURN && control == self.search)) { self.findNext(); return 0; }
            if (key == VK_ESCAPE || (key == 'W' && GetKeyState(VK_CONTROL) < 0)) {
                PostMessageW(self.window, WM_CLOSE, 0, 0);
                return 0;
            }
            if (key == VK_TAB) {
                HWND controls[] = {self.syntax, self.encoding, self.search, self.next, self.editor};
                auto current = std::find(std::begin(controls), std::end(controls), control);
                auto offset = current - std::begin(controls);
                if (GetKeyState(VK_SHIFT) < 0) offset += ARRAYSIZE(controls) - 1;
                else ++offset;
                SetFocus(controls[offset % ARRAYSIZE(controls)]);
                return 0;
            }
        }
        if (msg == WM_CHAR && key == '\t') return 0;
        if (msg == WM_CHAR && control == self.search && (key == '\r' || key == '\x1b')) return 0;
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(control, input, subclass);
        return DefSubclassProc(control, msg, key, value);
    }

    bool initialize() {
        editor = child(L"Scintilla", L"Read-only text preview", WS_TABSTOP, EditorId);
        if (!editor) return false;
        auto comboStyle = WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
        syntax = child(WC_COMBOBOXW, L"Syntax", comboStyle, SyntaxId);
        encoding = child(WC_COMBOBOXW, L"Encoding", comboStyle, EncodingId);
        search = child(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER, SearchId);
        next = child(WC_BUTTONW, L"Find", WS_TABSTOP | BS_OWNERDRAW, NextId);
        status = child(WC_STATICW, L"", SS_LEFTNOWORDWRAP, StatusId);
        if (!syntax || !encoding || !search || !next || !status) return false;
        SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Find text (Ctrl+F)"));
        SendMessageW(search, EM_LIMITTEXT, 1023, 0);
        SendMessageW(syntax, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Automatic syntax"));
        SendMessageW(syntax, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Plain text"));
        for (auto const& name : runtime().names) {
            auto label = wide(name);
            SendMessageW(syntax, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        for (auto const& item : encodings) SendMessageW(encoding, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.second));
        SendMessageW(syntax, CB_SETCURSEL, 0, 0);
        SendMessageW(encoding, CB_SETCURSEL, 0, 0);
        applyFont();
        sci(SCI_SETCODEPAGE, SC_CP_UTF8);
        sci(SCI_SETUNDOCOLLECTION, FALSE);
        sci(SCI_SETCURSOR, SC_CURSORNORMAL);
        sci(SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
        sci(SCI_SETMARGINWIDTHN, 1, 0);
        sci(SCI_SETMARGINWIDTHN, 2, 0);
        sci(SCI_SETCARETFORE, foreground);
        sci(SCI_SETSELFORE, FALSE);
        sci(SCI_SETSELBACK, TRUE, RGB(54, 86, 138));
        sci(SCI_SETSCROLLWIDTH, 1);
        sci(SCI_SETSCROLLWIDTHTRACKING, TRUE);
        sci(SCI_SETMARGINLEFT, 0, px(8));
        sci(SCI_SETMARGINRIGHT, 0, px(10));
        sci(SCI_SETINDENTATIONGUIDES, SC_IV_LOOKBOTH);
        for (auto control : {editor, search, next, syntax, encoding})
            SetWindowSubclass(control, input, 1, reinterpret_cast<DWORD_PTR>(this));
        loadText();
        layout();
        return true;
    }

    void drawPicker(HWND control, HDC dc) const {
        RECT bounds{};
        GetClientRect(control, &bounds);
        FillRect(dc, &bounds, panel);
        auto border = CreateSolidBrush(GetFocus() == control ? RGB(123, 169, 245) : RGB(65, 76, 96));
        FrameRect(dc, &bounds, border);
        DeleteObject(border);
        wchar_t name[256]{};
        const auto selection = SendMessageW(control, CB_GETCURSEL, 0, 0);
        if (selection >= 0) SendMessageW(control, CB_GETLBTEXT, selection, reinterpret_cast<LPARAM>(name));
        const auto oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, foreground);
        RECT label = bounds;
        label.left += px(9);
        label.right -= px(24);
        DrawTextW(dc, name, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        SelectObject(dc, oldFont);
        auto stroke = CreatePen(PS_SOLID, 1, secondary);
        const auto oldPen = SelectObject(dc, stroke);
        const auto x = bounds.right - px(12);
        const auto y = (bounds.top + bounds.bottom) / 2;
        MoveToEx(dc, x - px(4), y - px(2), nullptr);
        LineTo(dc, x, y + px(2));
        LineTo(dc, x + px(4), y - px(2));
        SelectObject(dc, oldPen);
        DeleteObject(stroke);
    }

    void drawItem(DRAWITEMSTRUCT const& item) const {
        if (item.itemID == static_cast<UINT>(-1)) return;
        const bool selected = (item.itemState & ODS_SELECTED) != 0;
        const auto background = selected ? RGB(56, 86, 137) : chrome;
        auto brush = CreateSolidBrush(background);
        FillRect(item.hDC, &item.rcItem, brush);
        DeleteObject(brush);
        auto old = SelectObject(item.hDC, font);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, foreground);
        wchar_t label[256]{};
        if (item.CtlType == ODT_COMBOBOX) SendMessageW(item.hwndItem, CB_GETLBTEXT, item.itemID, reinterpret_cast<LPARAM>(label));
        else GetWindowTextW(item.hwndItem, label, ARRAYSIZE(label));
        auto rect = item.rcItem;
        rect.left += px(7);
        DrawTextW(item.hDC, label, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
            (item.CtlType == ODT_BUTTON ? DT_CENTER : DT_LEFT));
        SelectObject(item.hDC, old);
        if (item.itemState & ODS_FOCUS) DrawFocusRect(item.hDC, &item.rcItem);
    }

    static LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) {
        auto self = reinterpret_cast<PreviewWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<PreviewWindow*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            self->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, msg, wparam, lparam);
        switch (msg) {
            case WM_CREATE: return self->initialize() ? 0 : -1;
            case WM_SIZE: if (wparam != SIZE_MINIMIZED) self->layout(); return 0;
            case WM_SETFOCUS: if (self->editor) SetFocus(self->editor); return 0;
            case WM_GETMINMAXINFO: {
                auto info = reinterpret_cast<MINMAXINFO*>(lparam);
                info->ptMinTrackSize = {self->px(590), self->px(320)};
                return 0;
            }
            case WM_DPICHANGED: {
                auto bounds = reinterpret_cast<RECT*>(lparam);
                SetWindowPos(window, nullptr, bounds->left, bounds->top,
                    bounds->right - bounds->left, bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
                self->applyFont();
                self->layout();
                return 0;
            }
            case WM_ERASEBKGND: {
                RECT bounds{};
                GetClientRect(window, &bounds);
                FillRect(reinterpret_cast<HDC>(wparam), &bounds, self->panel);
                return 1;
            }
            case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC: case WM_CTLCOLORLISTBOX:
                SetBkColor(reinterpret_cast<HDC>(wparam), chrome);
                SetTextColor(reinterpret_cast<HDC>(wparam), msg == WM_CTLCOLORSTATIC ? secondary : foreground);
                return reinterpret_cast<LRESULT>(self->panel);
            case WM_DRAWITEM: self->drawItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam)); return TRUE;
            case WM_MEASUREITEM: reinterpret_cast<MEASUREITEMSTRUCT*>(lparam)->itemHeight = self->px(24); return TRUE;
            case WM_COMMAND:
                if (LOWORD(wparam) == SyntaxId && HIWORD(wparam) == CBN_SELCHANGE) self->applySyntax();
                if (LOWORD(wparam) == EncodingId && HIWORD(wparam) == CBN_SELCHANGE) {
                    auto i = SendMessageW(self->encoding, CB_GETCURSEL, 0, 0);
                    if (i >= 0 && i < ARRAYSIZE(encodings)) {
                        auto text = decode(self->data, encodings[i].first);
                        if (text) {
                            self->decoded = std::move(*text);
                            self->loadText();
                        } else self->setStatus(L"No readable text in this encoding");
                    }
                }
                if (LOWORD(wparam) == NextId && HIWORD(wparam) == BN_CLICKED) self->findNext();
                return 0;
            case WM_NCDESTROY: {
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                const auto result = DefWindowProcW(window, msg, wparam, lparam);
                if (self->owned) delete self;
                return result;
            }
        }
        return DefWindowProcW(window, msg, wparam, lparam);
    }
};
}

wstring showTextPreview(HWND owner, wstring const& name, PreviewData data) try {
    auto text = decode(data, Encoding::Auto);
    if (!text) return L"This entry appears to be binary. Extract it to open it in its own application.";
    if (!runtime().editor) return L"The preview component is missing. Keep the Preview folder beside QuinZip.";
    auto state = std::make_unique<PreviewWindow>(name, std::move(data), std::move(*text));
    WNDCLASSEXW type{sizeof(type)};
    type.lpfnWndProc = PreviewWindow::procedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(type.hInstance, MAKEINTRESOURCEW(1));
    type.lpszClassName = previewClass;
    RegisterClassExW(&type);
    RECT parent{}, work{};
    GetWindowRect(owner, &parent);
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor)) work = monitor.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const auto ownerDpi = GetDpiForWindow(owner);
    const auto w = std::min<LONG>(MulDiv(900, ownerDpi, 96), work.right - work.left);
    const auto h = std::min<LONG>(MulDiv(610, ownerDpi, 96), work.bottom - work.top);
    const auto x = std::clamp((parent.left + parent.right - w) / 2, work.left, work.right - w);
    const auto y = std::clamp((parent.top + parent.bottom - h) / 2, work.top, work.bottom - h);
    const auto title = name + L" \u2014 QuinZip Preview";
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, previewClass, title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        x, y, w, h, owner, nullptr, type.hInstance, state.get());
    if (!window) return L"Could not open the text preview window.";
    state->owned = true;
    state.release();
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    COLORREF caption = RGB(22, 26, 34);
    DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    COLORREF captionText = foreground;
    DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &captionText, sizeof(captionText));
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    return {};
} catch (...) {
    return L"QuinZip could not display this text preview.";
}

std::vector<wstring> previewSyntaxChoices() {
    std::vector<wstring> choices{L"Auto syntax", L"Plain text"};
    for (auto const& name : runtime().names) choices.push_back(wide(name));
    return choices;
}

std::vector<wstring> previewEncodingChoices() {
    std::vector<wstring> choices;
    for (auto const& [code, name] : encodings) choices.emplace_back(name);
    return choices;
}

PaneText formatPaneText(HWND owner, wstring const& name, PreviewData const& data, int syntax, int encoding) {
    if (encoding < 0 || encoding >= ARRAYSIZE(encodings)) encoding = 0;
    auto decoded = decode(data, encodings[encoding].first);
    if (!decoded) return {};
    auto& deps = runtime();
    std::string lexer;
    if (syntax <= 0) lexer = deps.profiles.lexer(name, decoded->text);
    else if (syntax >= 2 && static_cast<size_t>(syntax - 2) < deps.names.size()) lexer = deps.names[syntax - 2];
    std::vector<char> cells;
    std::array<COLORREF, 256> palette{};
    palette.fill(foreground);
    if (deps.editor && !lexer.empty() && !decoded->text.empty()) {
        struct HiddenEditor {
            HWND value;
            ~HiddenEditor() { if (value) DestroyWindow(value); }
        } editor{CreateWindowExW(0, L"Scintilla", L"", WS_CHILD, 0, 0, 0, 0,
            owner, nullptr, GetModuleHandleW(nullptr), nullptr)};
        if (editor.value) {
            SendMessageW(editor.value, SCI_SETCODEPAGE, SC_CP_UTF8, 0);
            SendMessageW(editor.value, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(decoded->text.c_str()));
            styleEditor(editor.value, lexer, name);
            cells.resize(decoded->text.size() * 2 + 2);
            Sci_TextRangeFull range{{0, static_cast<Sci_Position>(decoded->text.size())}, cells.data()};
            SendMessageW(editor.value, SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range));
            for (unsigned i = 0; i < palette.size(); ++i)
                palette[i] = static_cast<COLORREF>(SendMessageW(editor.value, SCI_STYLEGETFORE, i, 0));
        } else lexer.clear();
    }
    wstring rtf = L"{\\rtf1\\ansi\\uc1{\\fonttbl{\\f0 Consolas;}}{\\colortbl;";
    for (auto rgb : palette) {
        rtf += L"\\red" + std::to_wstring(GetRValue(rgb)) + L"\\green" + std::to_wstring(GetGValue(rgb)) +
            L"\\blue" + std::to_wstring(GetBValue(rgb)) + L";";
    }
    rtf += L"}\\f0\\fs20\\deftab320\\cf1 ";
    auto const& utf = decoded->text;
    rtf.reserve(rtf.size() + utf.size());
    int previous = 0;
    for (size_t i = 0; i < utf.size();) {
        auto byte = static_cast<unsigned char>(utf[i]);
        const auto width = byte < 0x80 ? 1u : byte < 0xe0 ? 2u : byte < 0xf0 ? 3u : 4u;
        const auto style = cells.empty() ? 0 : static_cast<unsigned char>(cells[i * 2 + 1]);
        const auto offset = i;
        i += width;
        if (byte == '\r' && i < utf.size() && utf[i] == '\n') ++i;
        if (style != previous) {
            rtf += L"\\cf" + std::to_wstring(style + 1) + L" ";
            previous = style;
        }
        if (byte == '\n' || byte == '\r') rtf += L"\\par\n";
        else if (byte == '\t') rtf += L"\\tab ";
        else if (byte == '\\' || byte == '{' || byte == '}') { rtf += L'\\'; rtf += wchar_t(byte); }
        else if (byte >= 32 && byte < 127) rtf += wchar_t(byte);
        else if (byte >= 128) {
            for (auto ch : wide(std::string_view(utf).substr(offset, width)))
                rtf += L"\\u" + std::to_wstring(static_cast<int16_t>(ch)) + L"?";
        }
    }
    rtf += L'}';
    wstring description = lexer.empty() ? L"Plain text" : wide(lexer);
    for (auto const& [code, label] : encodings)
        if (code == decoded->encoding) { description += L" \u00b7 " + wstring(label); break; }
    if (data.truncated) description += L" \u00b7 First 2 MiB";
    return {std::move(rtf), std::move(description)};
}
}
