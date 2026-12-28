#ifndef QUINZIP_DARK_MODE_H
#define QUINZIP_DARK_MODE_H

#include "../../Common/MyWindows.h"

namespace NDarkMode {

#ifdef QUINZIP_DARK
bool Enabled();
void Apply(HWND window);
#else
inline bool Enabled() { return false; }
inline void Apply(HWND) {}
#endif

}
#endif
