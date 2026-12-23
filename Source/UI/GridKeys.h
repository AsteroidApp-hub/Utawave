// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once

// Shift+0〜9 = グリッドの切り替え (0 = Off, 1 = 1/1 … 6 = 1/32, 7〜9 = 三連)。メイン画面とピアノロールで共通
namespace GridKeys
{
    // Shift+数字キーの数字 (0〜9)。数字でなければ -1。
    // Windows は WM_CHAR から Shift で変換された記号 (!"#$%&'() 等) が来るので、
    // JIS / US 両配列の Shift+数字 → 元の数字 を逆引きする。
    inline int digitOfShiftedKey(int code)
    {
        if (code >= '0' && code <= '9') return code - '0';   // macOS / JIS Windows はここで拾える (0 含む)
        switch (code)
        {
            case '!':  return 1;   // JIS=US
            case '"':  return 2;   // JIS
            case '@':  return 2;   // US
            case '#':  return 3;
            case '$':  return 4;
            case '%':  return 5;
            case '&':  return 6;   // JIS (US は Shift+7 だが優先度低)
            case '^':  return 6;   // US
            case '\'': return 7;   // JIS
            case '(':  return 8;   // JIS (US は Shift+9 だが優先度低)
            case '*':  return 8;   // US
            case ')':  return 9;   // JIS (US は Shift+0 だが優先度低)
            default:   return -1;
        }
    }
}
