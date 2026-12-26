// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// テストが開く窓を、Mac の画面に見せないようにする (UtawaveTests / UtawaveFlowTests)。
//
// テストは本物の窓を数百回開き閉めする。見えたままだと、作業の邪魔になるうえ、テストのプロセスが
// 終了処理の途中で止まった時に窓が画面へ残り続ける (Mac を再起動するまで消せなかった)。
// 窓は普段どおり作って開き、透明にしてマウスも素通りさせるだけなので、テストが確かめる内容は変わらない。
// 窓を見ながら調べたい時は UTAWAVE_SHOW_TEST_WINDOWS=1 を付けて実行する。

#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#include <cstdlib>
#include <unistd.h>

@interface NSWindow (UtawaveTestWindows)
@end

@implementation NSWindow (UtawaveTestWindows)

// 入れ替えた後は、ut_ の付いた名前が元の処理を指す
- (instancetype) ut_initWithContentRect: (NSRect) r styleMask: (NSWindowStyleMask) m
                                backing: (NSBackingStoreType) b defer: (BOOL) d
{
    NSWindow* w = [self ut_initWithContentRect: r styleMask: m backing: b defer: d];
    [w setAlphaValue: 0.0];
    [w setIgnoresMouseEvents: YES];
    return w;
}

- (void) ut_setAlphaValue: (CGFloat) alpha
{
    (void) alpha;
    [self ut_setAlphaValue: 0.0];
}

- (void) ut_setIgnoresMouseEvents: (BOOL) ignores
{
    (void) ignores;
    [self ut_setIgnoresMouseEvents: YES];
}

@end

static void swapMethods(SEL a, SEL b)
{
    method_exchangeImplementations(class_getInstanceMethod([NSWindow class], a),
                                   class_getInstanceMethod([NSWindow class], b));
}

__attribute__((constructor)) static void hideTestWindows()
{
    if (getenv("UTAWAVE_SHOW_TEST_WINDOWS") != nullptr) return;
    swapMethods(@selector(initWithContentRect:styleMask:backing:defer:),
                @selector(ut_initWithContentRect:styleMask:backing:defer:));
    swapMethods(@selector(setAlphaValue:), @selector(ut_setAlphaValue:));
    swapMethods(@selector(setIgnoresMouseEvents:), @selector(ut_setIgnoresMouseEvents:));
}

// ── 窓の前後関係を確かめる (SmallWindowTests) ──

bool isFloatingNativeWindow(void* view) { return [[(NSView*) view window] level] > NSNormalWindowLevel; }

// 手前から何枚目か。画面に出ていなければ -1
int orderOfNativeWindow(void* view)
{
    const auto index = [[NSWindow windowNumbersWithOptions: NSWindowNumberListAllSpaces]
                           indexOfObject: @([[(NSView*) view window] windowNumber])];
    return index == NSNotFound ? -1 : (int) index;
}

// upper から lower までの間に、ほかのアプリの窓が挟まっている数 (ほかのアプリも含めた、画面全体の並び)
int foreignWindowsBetween(void* upper, void* lower)
{
    const auto from = [[(NSView*) upper window] windowNumber], to = [[(NSView*) lower window] windowNumber];
    NSArray* list = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID));
    int foreign = 0;
    bool inside = false;
    for (NSDictionary* w in list)
    {
        const auto number = [w[(id) kCGWindowNumber] integerValue];
        if (number == from) { inside = true; continue; }
        if (number == to) return inside ? foreign : -1;
        if (inside && [w[(id) kCGWindowOwnerPID] intValue] != getpid() && [w[(id) kCGWindowIsOnscreen] boolValue]) ++foreign;
    }
    return -1;
}

// ほかのアプリとの切り替えの代わり
void pretendAppIsActive(bool active)
{
    [[NSNotificationCenter defaultCenter] postNotificationName: active ? NSApplicationDidBecomeActiveNotification
                                                                       : NSApplicationDidResignActiveNotification
                                                        object: NSApp];
}
