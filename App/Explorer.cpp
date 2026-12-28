#include "Explorer.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <winrt/base.h>
#include <array>
#include <string_view>

namespace qz {
namespace {

constexpr wchar_t windowClass[] = L"QuinZip.Explorer.1";
constexpr ULONG_PTR requestType = 0x515a0001;
constexpr size_t maxRequest = 32760;

struct Command {
    GUID clsid;
    const wchar_t* action;
};

constexpr Command commands[] = {
    {{0xc11aa270,0xd853,0x4820,{0xbd,0x22,0x41,0x37,0xce,0xa5,0x16,0x01}}, L"extract-here"},
    {{0xc11aa270,0xd853,0x4820,{0xbd,0x22,0x41,0x37,0xce,0xa5,0x16,0x02}}, L"extract-folder"},
    {{0xc11aa270,0xd853,0x4820,{0xbd,0x22,0x41,0x37,0xce,0xa5,0x16,0x03}}, L"test"},
    {{0xc11aa270,0xd853,0x4820,{0xbd,0x22,0x41,0x37,0xce,0xa5,0x16,0x04}}, L"zip"},
    {{0xc11aa270,0xd853,0x4820,{0xbd,0x22,0x41,0x37,0xce,0xa5,0x16,0x05}}, L"7z"},
};

bool validAction(std::wstring_view action) {
    for (auto const& command : commands)
        if (action == command.action) return true;
    return false;
}

std::wstring quote(std::wstring const& value) {
    std::wstring quoted = L"\"" + value;
    for (auto it = value.rbegin(); it != value.rend() && *it == L'\\'; ++it) quoted += L'\\';
    return quoted + L"\"";
}

std::wstring arguments(ExplorerRequest const& request) {
    std::wstring result = L"--explorer " + request.action;
    for (auto const& path : request.paths) result += L" " + quote(path.wstring());
    return result;
}

ExplorerRequest parseExplorer(int count, wchar_t** args, int offset) {
    ExplorerRequest request;
    if (count < offset + 3 || wcscmp(args[offset], L"--explorer")
        || !validAction(args[offset + 1])) return request;
    request.action = args[offset + 1];
    for (int i = offset + 2; i < count; ++i) {
        std::filesystem::path path(args[i]);
        if (path.is_absolute() && path.wstring().find(L'"') == std::wstring::npos)
            request.paths.push_back(std::move(path));
    }
    return request;
}

HRESULT launch(ExplorerRequest const& request) {
    if (forwardExplorerRequest(request)) return S_OK;
    wchar_t executable[32768];
    auto length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    if (!length || length == ARRAYSIZE(executable)) return E_FAIL;
    auto cmd = quote(executable) + L" " + arguments(request);
    if (cmd.size() > maxRequest) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable, cmd.data(), nullptr, nullptr, FALSE, 0,
        nullptr, nullptr, &startup, &process)) return HRESULT_FROM_WIN32(GetLastError());
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return S_OK;
}

bool handledRequest = false;

struct ExplorerVerb : winrt::implements<ExplorerVerb, IExecuteCommand, IObjectWithSelection> {
    const wchar_t* action;
    winrt::com_ptr<IShellItemArray> selection;
    explicit ExplorerVerb(const wchar_t* name) : action(name) {}

    HRESULT __stdcall SetSelection(IShellItemArray* items) noexcept override {
        selection.copy_from(items);
        return S_OK;
    }
    HRESULT __stdcall GetSelection(REFIID iid, void** items) noexcept override {
        return selection ? selection->QueryInterface(iid, items) : E_FAIL;
    }
    HRESULT __stdcall SetKeyState(DWORD) noexcept override { return S_OK; }
    HRESULT __stdcall SetParameters(LPCWSTR) noexcept override { return S_OK; }
    HRESULT __stdcall SetPosition(POINT) noexcept override { return S_OK; }
    HRESULT __stdcall SetShowWindow(int) noexcept override { return S_OK; }
    HRESULT __stdcall SetNoShowUI(BOOL) noexcept override { return S_OK; }
    HRESULT __stdcall SetDirectory(LPCWSTR) noexcept override { return S_OK; }
    HRESULT __stdcall Execute() noexcept override {
        try {
            handledRequest = true;
            if (!selection) return E_INVALIDARG;
            DWORD count = 0;
            winrt::check_hresult(selection->GetCount(&count));
            ExplorerRequest request;
            request.action = action;
            for (DWORD index = 0; index < count; ++index) {
                winrt::com_ptr<IShellItem> item;
                winrt::check_hresult(selection->GetItemAt(index, item.put()));
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(path, CoTaskMemFree);
                    request.paths.emplace_back(name.get());
                }
            }
            return request.paths.empty() ? E_INVALIDARG : launch(request);
        } catch (...) { return winrt::to_hresult(); }
    }
};

struct Factory : winrt::implements<Factory, IClassFactory> {
    const wchar_t* action;
    explicit Factory(const wchar_t* name) : action(name) {}
    HRESULT __stdcall CreateInstance(IUnknown* outer, REFIID iid, void** object) noexcept override {
        if (outer) return CLASS_E_NOAGGREGATION;
        try { return winrt::make_self<ExplorerVerb>(action)->QueryInterface(iid, object); }
        catch (...) { return winrt::to_hresult(); }
    }
    HRESULT __stdcall LockServer(BOOL) noexcept override { return S_OK; }
};
}

StartupRequest readStartupRequest() {
    StartupRequest request;
    int count = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(argv, LocalFree);
    if (!argv || count < 2) return request;
    if (!_wcsicmp(argv[1], L"-Embedding") || !_wcsicmp(argv[1], L"/Embedding"))
        request.server = true;
    else if (!wcscmp(argv[1], L"--explorer"))
        request.explorer = parseExplorer(count, argv, 1);
    else
        request.path = argv[1];
    return request;
}

int runExplorerServer() {
    std::array<DWORD, ARRAYSIZE(commands)> cookies{};
    for (size_t i = 0; i < cookies.size(); ++i) {
        auto factory = winrt::make_self<Factory>(commands[i].action);
        if (FAILED(CoRegisterClassObject(commands[i].clsid, factory.get(), CLSCTX_LOCAL_SERVER,
            REGCLS_MULTIPLEUSE | REGCLS_SUSPENDED, &cookies[i]))) {
            for (auto cookie : cookies) if (cookie) CoRevokeClassObject(cookie);
            return 1;
        }
    }
    const auto resumed = CoResumeClassObjects();
    if (SUCCEEDED(resumed)) {
        ULONGLONG last = GetTickCount64();
        while (GetTickCount64() - last < 15000) {
            MsgWaitForMultipleObjectsEx(0, nullptr, 500, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&message);
            if (handledRequest) {
                handledRequest = false;
                last = GetTickCount64();
            }
        }
    }
    for (auto cookie : cookies) CoRevokeClassObject(cookie);
    return FAILED(resumed);
}

bool forwardExplorerRequest(ExplorerRequest const& request) {
    auto target = FindWindowExW(HWND_MESSAGE, nullptr, windowClass, nullptr);
    if (!target) return false;
    auto payload = arguments(request);
    if (payload.size() > maxRequest) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(target, &process);
    if (process) AllowSetForegroundWindow(process);
    COPYDATASTRUCT data{requestType, static_cast<DWORD>((payload.size() + 1) * sizeof(wchar_t)), payload.data()};
    DWORD_PTR accepted = 0;
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
        SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &accepted) && accepted == TRUE;
}

ExplorerReceiver::~ExplorerReceiver() {
    if (window) DestroyWindow(window);
}

void ExplorerReceiver::listen(std::function<void(ExplorerRequest)> callback) {
    receive = std::move(callback);
    WNDCLASSW type{};
    type.lpfnWndProc = handle;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = windowClass;
    RegisterClassW(&type);
    window = CreateWindowExW(0, windowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
        nullptr, type.hInstance, this);
}

LRESULT CALLBACK ExplorerReceiver::handle(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (msg == WM_COPYDATA) {
        auto self = reinterpret_cast<ExplorerReceiver*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        auto data = reinterpret_cast<COPYDATASTRUCT const*>(lparam);
        if (!self || !data || data->dwData != requestType || !data->lpData ||
            data->cbData < sizeof(wchar_t) || data->cbData % sizeof(wchar_t)
            || data->cbData > (maxRequest + 1) * sizeof(wchar_t)) return FALSE;
        try {
            auto payload = static_cast<wchar_t const*>(data->lpData);
            auto count = data->cbData / sizeof(wchar_t);
            if (payload[count - 1] || wmemchr(payload, 0, count - 1)) return FALSE;
            int argc = 0;
            auto argv = CommandLineToArgvW((std::wstring(L"QuinZip ") + payload).c_str(), &argc);
            std::unique_ptr<wchar_t*, decltype(&LocalFree)> owner(argv, LocalFree);
            if (!argv) return FALSE;
            auto request = parseExplorer(argc, argv, 1);
            if (request.paths.empty()) return FALSE;
            self->receive(std::move(request));
            return TRUE;
        } catch (...) { return FALSE; }
    }
    return DefWindowProcW(window, msg, wparam, lparam);
}

}
