#include "pch.h"
#include "Browser.h"
#include "Explorer.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Controls;

struct App : ApplicationT<App, Markup::IXamlMetadataProvider> {
    XamlTypeInfo::XamlControlsXamlMetaDataProvider metadata;
    Markup::IXamlType GetXamlType(Windows::UI::Xaml::Interop::TypeName const& name) { return metadata.GetXamlType(name); }
    Markup::IXamlType GetXamlType(hstring const& name) { return metadata.GetXamlType(name); }
    auto GetXmlnsDefinitions() { return metadata.GetXmlnsDefinitions(); }
    std::unique_ptr<qz::Browser> browser;
    qz::ExplorerReceiver explorerReceiver;
    qz::StartupRequest startup;
    Window window{nullptr};
    explicit App(qz::StartupRequest request) : startup(std::move(request)) {}
    void OnLaunched(LaunchActivatedEventArgs const&) {
        try {
            Resources().MergedDictionaries().Append(XamlControlsResources());
            window = Window();
            window.Title(L"QuinZip");
            auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(101), RT_RCDATA);
            std::string_view source((char const*)LockResource(LoadResource(nullptr, resource)), SizeofResource(nullptr, resource));
            auto root = Markup::XamlReader::Load(to_hstring(source)).as<Grid>();
            window.Content(root);
            browser = std::make_unique<qz::Browser>(window, root, startup.path);
            window.Activate();
            auto dispatcher = window.DispatcherQueue();
            explorerReceiver.listen([this, dispatcher](qz::ExplorerRequest request) {
                dispatcher.TryEnqueue([this, request = std::move(request)]() mutable {
                    ShowWindow(browser->hwnd, SW_RESTORE);
                    SetForegroundWindow(browser->hwnd);
                    browser->explorerAction(std::move(request));
                });
            });
            if (!startup.explorer.paths.empty()) {
                dispatcher.TryEnqueue([this] { browser->explorerAction(std::move(startup.explorer)); });
            }
        } catch (hresult_error const& e) {
            MessageBoxW(nullptr, e.message().c_str(), L"QuinZip could not start", MB_ICONERROR);
            Exit();
        }
    }
};

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    init_apartment(apartment_type::single_threaded);
    auto request = qz::readStartupRequest();
    if (request.server) return qz::runExplorerServer();
    if (!request.explorer.paths.empty()) {
        if (qz::forwardExplorerRequest(request.explorer)) return 0;
        request.path = request.explorer.paths.front().parent_path();
    }
    Application::Start([request = std::move(request)](auto&&) mutable { make<App>(std::move(request)); });
    return 0;
}
