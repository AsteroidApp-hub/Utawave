#pragma once

// 進捗ウィンドウ (ThreadWithProgressWindow) のモーダル中を示す (メッセージスレッド専用)。
// モーダル中もメッセージループは回り、macOS のメニューのショートカット (Cmd+O 等) や Cmd+Q、
// GlobalKeyMonitor の Space/R が届く。処理の途中でプロジェクトを入れ替える・終了すると、
// 処理後に結果を書き込む先のクリップ/トラックが消えているため、これらの操作を止める判定に使う。
// runThread() の呼び出しをこのスコープで包む
class ModalTaskGuard
{
public:
    ModalTaskGuard()  { ++depth(); }
    ~ModalTaskGuard() { --depth(); }
    static bool active() { return depth() > 0; }

    ModalTaskGuard(const ModalTaskGuard&) = delete;
    ModalTaskGuard& operator=(const ModalTaskGuard&) = delete;

private:
    static int& depth() { static int d = 0; return d; }
};
