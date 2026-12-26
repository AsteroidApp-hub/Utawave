// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 窓の前後関係を確かめる (SmallWindowTests)。windows.h の名前がテストとぶつからないように、ここだけで読む

#ifndef NOMINMAX
 #define NOMINMAX 1
#endif
#include <windows.h>

bool isOwnedNativeWindow(void* window, void* owner) { return GetWindow((HWND) window, GW_OWNER) == (HWND) owner; }
bool isFloatingNativeWindow(void* window)           { return (GetWindowLongPtr((HWND) window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
bool isOnTaskbar(void* window)                      { return (GetWindowLongPtr((HWND) window, GWL_EXSTYLE) & WS_EX_APPWINDOW) != 0; }
