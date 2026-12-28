#pragma once

#include "Engine.h"

namespace qz {
// Shows a read-only, owned preview window. Returns a user-facing message if the entry cannot be displayed.
wstring showTextPreview(HWND owner, wstring const& fileName, PreviewData data);
struct PaneText {
    wstring rtf;
    wstring description;
};
PaneText formatPaneText(HWND owner, wstring const& fileName, PreviewData const& data,
                        int syntax = 0, int encoding = 0);
std::vector<wstring> previewSyntaxChoices();
std::vector<wstring> previewEncodingChoices();
}
