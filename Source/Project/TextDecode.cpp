// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#if defined(__APPLE__)
 #include <CoreFoundation/CoreFoundation.h>
#elif defined(_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX 1
 #endif
 #include <windows.h>
#endif

#include "TextDecode.h"

namespace TextDecode
{
int legacyCodePage(Localisation::Language lang)
{
    using L = Localisation::Language;
    switch (lang)
    {
        case L::SimplifiedChinese:  return 936;
        case L::TraditionalChinese: return 950;
        case L::Korean:             return 949;
        case L::Japanese:
        case L::English:            break;
    }
    return 932;
}

juce::String fromCodePage(const void* data, size_t size, int codePage)
{
    if (data == nullptr || size == 0 || size > (size_t) std::numeric_limits<int>::max()) return {};
   #if JUCE_WINDOWS
    auto* bytes = static_cast<const char*>(data);
    const int n = MultiByteToWideChar((UINT) codePage, MB_ERR_INVALID_CHARS, bytes, (int) size, nullptr, 0);
    if (n <= 0) return {};
    std::vector<wchar_t> wide((size_t) n);
    if (MultiByteToWideChar((UINT) codePage, MB_ERR_INVALID_CHARS, bytes, (int) size, wide.data(), n) != n) return {};
    return juce::String(wide.data(), (size_t) n);
   #elif JUCE_MAC
    const auto encoding = CFStringConvertWindowsCodepageToEncoding((UInt32) codePage);
    if (encoding == kCFStringEncodingInvalidId) return {};
    CFStringRef s = CFStringCreateWithBytes(nullptr, static_cast<const UInt8*>(data), (CFIndex) size, encoding, false);
    if (s == nullptr) return {};
    const auto text = juce::String::fromCFString(s);
    CFRelease(s);
    return text;
   #else
    juce::ignoreUnused(codePage);
    return {};
   #endif
}

juce::String decode(const void* data, size_t size, int codePage)
{
    if (data == nullptr || size == 0 || size > (size_t) std::numeric_limits<int>::max()) return {};
    auto* b = static_cast<const juce::uint8*>(data);
    const bool utf16 = size >= 2 && ((b[0] == 0xff && b[1] == 0xfe) || (b[0] == 0xfe && b[1] == 0xff));
    if (utf16 || juce::CharPointer_UTF8::isValidString(static_cast<const char*>(data), (int) size))
        return juce::String::createStringFromData(data, (int) size);   // UTF-8 の BOM もここで外れる
    if (const auto s = fromCodePage(data, size, codePage); s.isNotEmpty()) return s;
    if (codePage != 932)
        if (const auto s = fromCodePage(data, size, 932); s.isNotEmpty()) return s;
    return juce::String::createStringFromData(data, (int) size);
}
}
