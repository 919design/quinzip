#pragma once

#include "Engine.h"
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.h>

namespace qz {
struct DragFailure {
    wstring error;
    bool needsPassword = false;
};

winrt::Windows::Foundation::IAsyncAction prepareFileDrop(
    winrt::Windows::ApplicationModel::DataTransfer::DataPackage data,
    Location source, std::vector<Entry> entries, DragFailure& failure);
}
