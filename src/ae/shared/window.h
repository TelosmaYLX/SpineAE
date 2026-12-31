#pragma once
#ifdef _WIN32
#include <windows.h>
#endif

namespace sae::ae {
#ifdef _WIN32
using NativeWindow=HWND;
#else
// Borrowed NSView. Keep Objective-C and the SDK out of the panel interface.
using NativeWindow=void*;
#endif
bool windowVisible(NativeWindow);
float uiScale(NativeWindow);
}
