// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 再生バーを滑らかに動かす計算。エンジンの位置は 1 ブロックごとに飛び飛びに進むものとして、
// 60Hz の画面でバーがどう動くかを確かめる
#include <JuceHeader.h>
#include "../Source/Audio/PlayheadSmoother.h"

namespace
{
class PlayheadSmootherTests : public juce::UnitTest
{
public:
    PlayheadSmootherTests() : juce::UnitTest("Playhead smoother") {}

    static constexpr double kFrame = 1.0 / 60.0, kBlock = 1024.0 / 48000.0;
    static double inBlocks(double t) { return std::floor(t / kBlock) * kBlock; }

    void runTest() override
    {
        const PlayheadSmoother::Loop noLoop;

        beginTest("moves evenly although the engine moves in steps");
        {
            PlayheadSmoother s;
            double last = s.advance(100.0, 0.0, 0.0, noLoop), smallest = 1.0, largest = 0.0;
            for (int i = 1; i < 600; ++i)
            {
                const double at = s.advance(100.0 + i * kFrame, inBlocks(i * kFrame), 0.0, noLoop);
                if (i > 60) { smallest = juce::jmin(smallest, at - last); largest = juce::jmax(largest, at - last); }
                last = at;
            }
            expect(smallest > kFrame * 0.7 && largest < kFrame * 1.3, "even steps " + juce::String(smallest) + " .. " + juce::String(largest));
            expectWithinAbsoluteError(last, 599 * kFrame, 0.03);
        }

        beginTest("a short stall of the engine never moves the bar back");
        {
            PlayheadSmoother s;
            double engine = 0.0, last = s.advance(0.0, 0.0, 0.0, noLoop);
            bool back = false;
            for (int i = 1; i < 300; ++i)
            {
                if (i < 100 || i > 112) engine += kFrame;   // 約 0.2 秒止まる
                const double at = s.advance(i * kFrame, engine, 0.0, noLoop);
                back = back || at < last;
                last = at;
            }
            expect(!back, "went back");
            expectWithinAbsoluteError(last, engine, 0.05);
        }

        beginTest("a seek is followed at once, both ways");
        {
            PlayheadSmoother s;
            s.advance(0.0, 10.0, 0.0, noLoop);
            expectWithinAbsoluteError(s.advance(kFrame, 30.0, 0.0, noLoop), 30.0, 1.0e-9);
            expectWithinAbsoluteError(s.advance(2 * kFrame, 5.0, 0.0, noLoop), 5.0, 1.0e-9);
            s.reset();
            expectWithinAbsoluteError(s.advance(3 * kFrame, 70.0, 0.0, noLoop), 70.0, 1.0e-9);
        }

        beginTest("shows what is heard, never before the song start");
        {
            PlayheadSmoother s;
            expectWithinAbsoluteError(s.advance(0.0, 0.05, 0.2, noLoop), 0.0, 1.0e-9);
            s.reset();
            expectWithinAbsoluteError(s.advance(0.0, 4.0, 0.2, noLoop), 3.8, 1.0e-9);
        }

        beginTest("after a loop wrap the end of the loop is still heard");
        {
            const PlayheadSmoother::Loop loop { true, 4.0, 6.0 };
            PlayheadSmoother s;
            s.advance(0.0, 5.99, 0.1, loop);
            expectWithinAbsoluteError(s.advance(kFrame, 4.01, 0.1, loop), 5.91, 1.0e-6);
            double at = 0.0;
            for (int i = 2; i < 40; ++i) at = s.advance(i * kFrame, 4.01 + (i - 1) * kFrame, 0.1, loop);
            expectWithinAbsoluteError(at, 4.01 + 38 * kFrame - 0.1, 0.01);
        }

        beginTest("entering the loop from before it does not jump to its end");
        {
            const PlayheadSmoother::Loop loop { true, 4.0, 6.0 };
            PlayheadSmoother s;
            double last = s.advance(0.0, 3.9, 0.1, loop);
            bool smooth = true;
            for (int i = 1; i < 30; ++i)
            {
                const double at = s.advance(i * kFrame, 3.9 + i * kFrame, 0.1, loop);
                smooth = smooth && at > last && at - last < 0.05;
                last = at;
            }
            expect(smooth);
        }

        beginTest("a delay longer than the loop stays inside the loop");
        {
            const PlayheadSmoother::Loop loop { true, 4.0, 4.6 };
            PlayheadSmoother s;
            s.advance(0.0, 4.59, 1.5, loop);
            for (int i = 1; i < 30; ++i)
            {
                const double at = s.advance(i * kFrame, 4.0 + i * kFrame, 1.5, loop);
                expect(at >= loop.start && at < loop.end, "outside " + juce::String(at));
            }
        }
    }
};
static PlayheadSmootherTests playheadSmootherTests;
}
