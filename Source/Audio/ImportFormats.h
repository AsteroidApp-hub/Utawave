#pragma once
// 取り込める音声ファイルの拡張子 (OS のデコーダで変わる)。取り込みダイアログのワイルドカードと
// タイムラインへのドラッグ&ドロップの判定で共用し、食い違わないようにする。
// WAV/AIFF/MP3/FLAC/Ogg/Opus は共通、m4a/aac/caf は macOS の CoreAudio、wma は Windows の
// Media Foundation (JUCE の各 AudioFormat が canHandleFile で受ける拡張子に合わせる)
#include <JuceHeader.h>

namespace ImportFormats
{
    inline juce::StringArray audioExtensions()
    {
        juce::StringArray e { ".wav", ".aif", ".aiff", ".mp3", ".flac", ".ogg", ".opus" };
       #if JUCE_MAC
        e.addArray({ ".m4a", ".aac", ".caf" });
       #elif JUCE_WINDOWS
        e.add(".wma");
       #endif
        return e;
    }

    inline bool isAudioFile(const juce::String& path)
    {
        for (const auto& e : audioExtensions())
            if (path.endsWithIgnoreCase(e)) return true;
        return false;
    }

    inline bool isMidiFile(const juce::String& path)
    {
        return path.endsWithIgnoreCase(".mid") || path.endsWithIgnoreCase(".midi");
    }

    // "*.wav;*.aif;..." (FileChooser 用)
    inline juce::String audioWildcard()
    {
        juce::StringArray w;
        for (const auto& e : audioExtensions()) w.add("*" + e);
        return w.joinIntoString(";");
    }

    inline juce::String midiWildcard() { return "*.mid;*.midi"; }
}
