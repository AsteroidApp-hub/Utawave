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

// 画面のうち、タスクバーを除いた所をそのまま撮る (StoreShots)。上の行から BGRA
#include <vector>
bool captureWorkArea(std::vector<unsigned char>& bgra, int& width, int& height)
{
    RECT area {};
    if (! SystemParametersInfo(SPI_GETWORKAREA, 0, &area, 0)) return false;
    width = area.right - area.left; height = area.bottom - area.top;
    HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    HGDIOBJ before = SelectObject(memory, bitmap);
    const bool ok = bitmap != nullptr && BitBlt(memory, 0, 0, width, height, screen, area.left, area.top, SRCCOPY | CAPTUREBLT) != 0;
    GdiFlush();
    if (ok) bgra.assign((unsigned char*) pixels, (unsigned char*) pixels + (size_t) width * (size_t) height * 4);
    SelectObject(memory, before); DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
    return ok;
}
