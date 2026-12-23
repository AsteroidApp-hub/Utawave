// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <iostream>
#include <string>
#if JUCE_MAC
 #include <mach-o/dyld.h>
 #include <sys/stat.h>
 #include <unistd.h>

// テストが利用者の設定 (~/Library/Utawave) や書類に触れないよう、ホームを一時フォルダに差し替えて自分を
// 起動し直し、その中で run を動かす (Mac)。同時に何本動かしても、お互いにも利用者の設定にも影響しない
template <class Run>
int runInTemporaryHome(char** argv, Run&& run)
{
    constexpr const char* kEnv = "UTAWAVE_TEST_HOME";
    const char* redirected = getenv(kEnv);
    if (redirected == nullptr)
    {
        const char* tmp = getenv("TMPDIR");
        std::string dir = tmp != nullptr ? tmp : "/tmp";
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        dir += "/UtawaveTestHome-XXXXXX";
        if (mkdtemp(dir.data()) == nullptr) { std::cerr << "cannot create a temporary home\n"; return 2; }
        setenv(kEnv, dir.c_str(), 1);
        setenv("CFFIXED_USER_HOME", dir.c_str(), 1);   // NSHomeDirectory() の戻り値を変える
        setenv("HOME", dir.c_str(), 1);
        setenv("UTAWAVE_RENDER_OUT", (std::string(tmp != nullptr ? tmp : "/tmp") + "/UtawaveRenderGolden").c_str(), 0);   // 比べて違った音は残す
        const auto temp = dir + "/tmp";                // 一時フォルダも 1 本ごとに分ける
        mkdir(temp.c_str(), 0700);
        setenv("TMPDIR", temp.c_str(), 1);
        char path[4096];
        uint32_t size = sizeof(path);
        if (_NSGetExecutablePath(path, &size) != 0) { std::cerr << "executable path too long\n"; return 2; }
        execv(path, argv);   // 成功すれば戻らない
        std::cerr << "cannot relaunch\n";
        return 2;
    }

    // 本当に差し替わっているか確かめてから動かす。違っていれば何もせずに終わる
    using F = juce::File;
    const F home(juce::String::fromUTF8(redirected));
    const auto inside = [&home](const F& f) { return f.getLinkedTarget() == home.getLinkedTarget() || f.isAChildOf(home); };
    if (! home.getFileName().startsWith("UtawaveTestHome-")
        || ! inside(F::getSpecialLocation(F::userHomeDirectory))
        || ! inside(F::getSpecialLocation(F::userDocumentsDirectory))
        || ! inside(F::getSpecialLocation(F::userApplicationDataDirectory))
        || ! inside(F::getSpecialLocation(F::tempDirectory)))
    {
        std::cerr << "the home folder was not redirected - refusing to run\n";
        return 2;
    }
    const int result = run();
    home.deleteRecursively();
    return result;
}
#endif
