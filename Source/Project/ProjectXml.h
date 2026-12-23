// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <functional>
#include <limits>
#include <type_traits>

// 曲のファイル (.uta) の読み書きの部品。
// Fields は「項目 1 つ = 1 行」の一覧を、保存と読み込みの両方で使うためのもの
// (保存だけ足して読み込みを忘れる、という間違いが起きない)。
namespace ProjectXml
{
    // 読み込む数値はすべて num を通す: 非有限 (nan / inf) は既定値、範囲外はクランプ。
    // 壊れた .uta の duration="nan" 等がそのまま再生経路の整数変換 (サンプル位置) に届くと
    // 未定義動作になる (ファジングで検出)。位置/尺は約 11 日 (kMaxTimeSecs) を上限にする。
    constexpr double kMaxTimeSecs = 1.0e6;

    inline double num(const juce::XmlElement& e, const char* name, double def, double lo, double hi)
    {
        const double v = e.getDoubleAttribute(name, def);
        return juce::jlimit(lo, hi, std::isfinite(v) ? v : def);
    }
    inline double seconds(const juce::XmlElement& e, const char* name, double def = 0.0) { return num(e, name, def, 0.0, kMaxTimeSecs); }
    inline bool   flag(const juce::XmlElement& e, const char* name, bool def = false)    { return e.getIntAttribute(name, def ? 1 : 0) != 0; }

    // テンポ計算 (60/bpm 等) が壊れない範囲だけを受け付ける
    inline double tempo(const juce::XmlElement& e, const char* name)
    {
        const double v = e.getDoubleAttribute(name, 120.0);
        return (v > 0.0 && v < 1000.0) ? v : 120.0;
    }

    inline juce::String colourText(juce::Colour c)
    {
        return juce::String::formatted("#%02x%02x%02x%02x", c.getAlpha(), c.getRed(), c.getGreen(), c.getBlue());
    }
    inline juce::Colour colourFrom(const juce::String& s)
    {
        const auto t = s.startsWithChar('#') ? s.substring(1) : s;
        auto v = (juce::uint32) t.getHexValue64();
        if (t.length() == 6) v |= 0xff000000;
        return juce::Colour(v);
    }

    inline juce::String pathText(const juce::File& projectDir, const juce::File& f)
    {
        // 見つからない音声でもプロジェクトのフォルダ内 (バックアップは 1 つ上) なら相対のまま保存する。
        // 絶対パスにすると、フォルダを移した後で Audio/ にファイルを戻しても見つからなくなる
        if (! f.exists() && ! f.isAChildOf(projectDir) && ! f.isAChildOf(projectDir.getParentDirectory()))
            return f.getFullPathName();
        const auto rel = f.getRelativePathFrom(projectDir);
        // Windows では区切りがバックスラッシュになり、Mac で開くとファイル名の一部とみなされ見つからないため '/' で保存する
        return rel.isEmpty() ? f.getFullPathName() : rel.replaceCharacter('\\', '/');
    }
    inline juce::File fileFrom(const juce::File& projectDir, const juce::String& path)
    {
        // 存在しない絶対パスを getChildFile に渡すと不正なパスに化けるため、そのまま返す
        // (欠損していれば missingFiles 警告に元のパスが出る)
        if (juce::File::isAbsolutePath(path)) return juce::File(path);
        // Windows で保存した旧プロジェクトは区切りがバックスラッシュ (Windows は '/' も受け付ける)
        return projectDir.getChildFile(path.replaceCharacter('\\', '/'));
    }

    // 無い要素は「属性が 1 つも無い要素」として読む = どの項目も既定値になる (前の曲の値を残さない)
    inline const juce::XmlElement& child(const juce::XmlElement& parent, const char* tag)
    {
        static const juce::XmlElement none("None");
        const auto* e = parent.getChildByName(tag);
        return e != nullptr ? *e : none;
    }

    // 1 つの物 (設定 / トラック / クリップ …) と XML の要素 1 つの間で、項目を写す。
    // 項目は「メンバ変数」か「読む関数 + 入れる関数 + 既定値」で指す (メンバ変数の既定値は T{} の値)
    template <typename T>
    class Fields
    {
    public:
        static Fields toSave(T& object, juce::XmlElement& e)          { return Fields(object, &e, nullptr); }
        static Fields toLoad(T& object, const juce::XmlElement& e)    { return Fields(object, nullptr, &e); }

        T&   object;
        bool isSaving() const { return to != nullptr; }
        const juce::XmlElement& source() const { return *from; }      // 読み込む時だけ

        template <typename Get, typename Set>
        void flag(const char* name, Get get, Set set, bool def)
        {
            if (to != nullptr) to->setAttribute(name, std::invoke(get, object) ? 1 : 0);
            else               put(set, ProjectXml::flag(*from, name, def));
        }
        void flag(const char* name, bool T::* m) { flag(name, m, m, T{}.*m); }

        template <typename Get, typename Set>
        void whole(const char* name, Get get, Set set, int def, int lo = std::numeric_limits<int>::min(), int hi = std::numeric_limits<int>::max())
        {
            if (to != nullptr) to->setAttribute(name, (int) std::invoke(get, object));
            else               put(set, juce::jlimit(lo, hi, from->getIntAttribute(name, def)));
        }
        void whole(const char* name, int T::* m, int lo = std::numeric_limits<int>::min(), int hi = std::numeric_limits<int>::max())
        {
            whole(name, m, m, T{}.*m, lo, hi);
        }

        // 小数 (float / double)
        template <typename Get, typename Set>
        void number(const char* name, Get get, Set set, double def, double lo, double hi)
        {
            using Value = std::decay_t<decltype(std::invoke(get, object))>;
            if (to != nullptr) to->setAttribute(name, (double) std::invoke(get, object));
            else               put(set, (Value) num(*from, name, def, lo, hi));
        }
        template <typename Value>
        void number(const char* name, Value T::* m, double lo, double hi) { number(name, m, m, (double) (T{}.*m), lo, hi); }

        // 位置・長さ (秒)
        template <typename Get, typename Set>
        void seconds(const char* name, Get get, Set set, double def = 0.0) { number(name, get, set, def, 0.0, kMaxTimeSecs); }
        void seconds(const char* name, double T::* m)                      { number(name, m, 0.0, kMaxTimeSecs); }

        void tempo(const char* name, double T::* m)
        {
            if (to != nullptr) to->setAttribute(name, object.*m);
            else               object.*m = ProjectXml::tempo(*from, name);
        }

        // 番号で保存する選択肢 (0 〜 count-1)。範囲外は既定値 (そのまま enum にすると未定義動作になる)
        template <typename Get, typename Set, typename Choice>
        void choice(const char* name, Get get, Set set, Choice def, int count)
        {
            if (to != nullptr) { to->setAttribute(name, (int) std::invoke(get, object)); return; }
            const int v = from->getIntAttribute(name, (int) def);
            put(set, (v >= 0 && v < count) ? (Choice) v : def);
        }
        template <typename Choice>
        void choice(const char* name, Choice T::* m, int count) { choice(name, m, m, T{}.*m, count); }

        template <typename Get, typename Set>
        void text(const char* name, Get get, Set set, const juce::String& def = {})
        {
            if (to != nullptr) to->setAttribute(name, std::invoke(get, object));
            else               put(set, from->getStringAttribute(name, def));
        }
        void text(const char* name, juce::String T::* m) { text(name, m, m); }

        template <typename Get, typename Set>
        void colour(const char* name, Get get, Set set)
        {
            if (to != nullptr) to->setAttribute(name, colourText(std::invoke(get, object)));
            else               put(set, colourFrom(from->getStringAttribute(name)));
        }
        void colour(const char* name, juce::Colour T::* m) { colour(name, m, m); }

        void file(const char* name, juce::File T::* m, const juce::File& projectDir)
        {
            if (to != nullptr) to->setAttribute(name, pathText(projectDir, object.*m));
            else               object.*m = fileFrom(projectDir, from->getStringAttribute(name));
        }

    private:
        Fields(T& o, juce::XmlElement* saveTo, const juce::XmlElement* loadFrom) : object(o), to(saveTo), from(loadFrom) {}

        template <typename Set, typename Value>
        void put(Set set, Value&& v)
        {
            if constexpr (std::is_member_object_pointer_v<Set>) object.*set = std::forward<Value>(v);
            else                                                std::invoke(set, object, std::forward<Value>(v));
        }

        juce::XmlElement*       to;
        const juce::XmlElement* from;
    };
}
