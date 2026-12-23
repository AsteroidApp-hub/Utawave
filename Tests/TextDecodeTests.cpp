// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 文字コードの分からないテキストの読み取り (TextDecode) のテスト。
// 日本語の Windows で保存した歌詞 (Shift_JIS) が文字化けしないことと、壊れたバイト列でも正しい文字列が返ることを見る。

#include <JuceHeader.h>
#include "../Source/Project/TextDecode.h"
#include "../Source/MIDI/MidiImporter.h"

class TextDecodeTests : public juce::UnitTest
{
public:
    TextDecodeTests() : juce::UnitTest("TextDecode (character codes)") {}

    void runTest() override
    {
        using namespace TextDecode;
        using L = Localisation::Language;
        const auto jp  = [](const char* s) { return juce::String::fromUTF8(s); };
        const auto of  = [](const std::string& s, int cp = 932) { return decode(s.data(), s.size(), cp); };
        const auto song = jp(u8"歌詞 ｶﾅ①~");
        const std::string sjis("\x89\xcc\x8e\x8c \xb6\xc5\x87\x40~");

        beginTest("UTF-8 and UTF-16 are read as before");
        expectEquals(of(song.toStdString()), song);
        expectEquals(of("\xef\xbb\xbf" + song.toStdString()), song, "the UTF-8 mark is removed");
        expectEquals(of(std::string("\xff\xfe\x4c\x6b\x5e\x8a", 6)), jp(u8"歌詞"), "UTF-16 LE");
        expectEquals(of(std::string("\xfe\xff\x6b\x4c\x8a\x5e", 6)), jp(u8"歌詞"), "UTF-16 BE");
        expectEquals(of("plain text\r\n"), juce::String("plain text\r\n"));
        expectEquals(decode(nullptr, 0), juce::String());
        expectEquals(decode("", 0), juce::String());

       #if JUCE_MAC || JUCE_WINDOWS
        beginTest("old character codes");
        expectEquals(of(sjis), song, "Shift_JIS");
        // 2 バイト目が ASCII の記号 (円記号 = 0x5c 等) と同じ文字
        expectEquals(of("\x83\x5c\x95\x5c\x8f\x5c"), jp(u8"ソ表十"), "second byte 0x5c");
        expectEquals(of("\x89\xcc\r\n\r\n\x8e\x8c\r\n"), jp(u8"歌\r\n\r\n詞\r\n"), "lines are kept");
        expectEquals(of("\xb0\xa1\xb3\xaa", 949), jp(u8"가나"), "Korean");
        expectEquals(of("\xb8\xe8\xb4\xca", 936), jp(u8"歌词"), "Simplified Chinese");
        expectEquals(of("\xba\x71\xb5\xfc", 950), jp(u8"歌詞"), "Traditional Chinese");
        expectEquals(legacyCodePage(L::Japanese), 932);           expectEquals(legacyCodePage(L::English), 932);
        expectEquals(legacyCodePage(L::Korean), 949);             expectEquals(legacyCodePage(L::SimplifiedChinese), 936);
        expectEquals(legacyCodePage(L::TraditionalChinese), 950);
       #endif

        beginTest("any bytes give a valid string");
        juce::Random r(20261223);
        for (int i = 0; i < 3000; ++i)
        {
            std::string s;
            for (int n = r.nextInt(24); n > 0; --n) s.push_back((char) r.nextInt(256));
            for (int cp : { 932, 936, 949, 950 })
            {
                const auto t = of(s, cp).trim();
                if (! juce::CharPointer_UTF8::isValidString(t.toRawUTF8(), (int) t.getNumBytesAsUTF8()))
                    expect(false, "invalid text from " + juce::String::toHexString(s.data(), (int) s.size()));
            }
        }
        expect(true);

       #if JUCE_MAC || JUCE_WINDOWS
        beginTest("track names and markers of a MIDI file");
        const auto raw = [](int type, const std::string& s)
        {
            std::string d { (char) 0xff, (char) type, (char) s.size() };
            d += s;
            return juce::MidiMessage(d.data(), (int) d.size());
        };
        juce::MidiMessageSequence seq;
        seq.addEvent(raw(3, sjis), 0.0);
        seq.addEvent(raw(6, "\x83\x54\x83\x72"), 480.0);   // サビ
        seq.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0.0);
        seq.addEvent(juce::MidiMessage::noteOff(1, 60), 480.0);
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote(480);
        mf.addTrack(seq);
        const juce::TemporaryFile temp(".mid");
        {
            juce::FileOutputStream out(temp.getFile());
            expect(mf.writeTo(out), "setup");
        }
        const auto imported = MidiImporter::load(temp.getFile());
        expect(imported.ok && imported.tracks.size() == 1 && imported.markers.size() == 1, "loaded");
        // 読む文字コードはアプリの言語で決まる (日本語・英語の時だけ中身まで比べる)
        if (legacyCodePage(Localisation::getSavedLanguage()) == 932 && imported.tracks.size() == 1 && imported.markers.size() == 1)
        {
            expectEquals(imported.tracks[0].name, song);
            expectEquals(imported.markers[0].second, jp(u8"サビ"));
        }
       #endif
    }
};

static TextDecodeTests textDecodeTests;
