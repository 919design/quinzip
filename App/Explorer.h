#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace qz {

struct ExplorerRequest {
    std::wstring action;
    std::vector<std::filesystem::path> paths;
};

struct StartupRequest {
    bool server = false;
    std::filesystem::path path;
    ExplorerRequest explorer;
};

StartupRequest readStartupRequest();
int runExplorerServer();
bool forwardExplorerRequest(ExplorerRequest const&);

class ExplorerReceiver {
    HWND window = nullptr;
    std::function<void(ExplorerRequest)> receive;
    static LRESULT CALLBACK handle(HWND, UINT, WPARAM, LPARAM);
public:
    ~ExplorerReceiver();
    void listen(std::function<void(ExplorerRequest)>);
};

}
