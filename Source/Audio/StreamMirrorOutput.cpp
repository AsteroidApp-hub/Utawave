// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "StreamMirrorOutput.h"
#include "AudioEngine.h"
#include "../Localisation.h"

std::function<std::unique_ptr<juce::AudioIODeviceType>()>& StreamMirrorOutput::deviceTypeForTests()
{
    static std::function<std::unique_ptr<juce::AudioIODeviceType>()> make;
    return make;
}

std::unique_ptr<juce::AudioIODeviceType> StreamMirrorOutput::createDeviceType()
{
    if (auto& make = deviceTypeForTests()) return make();
   #if JUCE_MAC
    return std::unique_ptr<juce::AudioIODeviceType>(
        juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
   #elif JUCE_WINDOWS
    // 共有モード限定: 他アプリ (配信ソフト含む) と同じデバイスを同時に使える + OS の
    // オーディオセッションが生まれるのでアプリ音声キャプチャで拾える (排他/ASIO では不可)
    return std::unique_ptr<juce::AudioIODeviceType>(
        juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(juce::WASAPIDeviceMode::shared));
   #else
    return nullptr;
   #endif
}

juce::StringArray StreamMirrorOutput::getOutputDeviceNames()
{
    auto type = createDeviceType();
    if (type == nullptr) return {};
    type->scanForDevices();
    return type->getDeviceNames(/*wantInputNames*/ false);
}

StreamMirrorOutput::~StreamMirrorOutput()
{
    stopTimer();
    if (deviceType != nullptr) deviceType->removeListener(this);
    if (device != nullptr)
    {
        device->stop();
        device->close();
    }
}

juce::String StreamMirrorOutput::start(const juce::String& deviceName, AudioEngine& engine)
{
    stop(engine);   // デバイス変更にも使うため、動いていれば一旦止める

    deviceType = createDeviceType();
    if (deviceType == nullptr)
        return tr(u8"この OS では配信ミラー出力を使えません");
    wanted = deviceName;
    source = &engine;
    retriesLeft = kRetries;
    deviceType->addListener(this);
    startTimer(watchInterval);

    deviceType->scanForDevices();
    if (deviceType->getDeviceNames(/*wantInputNames*/ false).isEmpty())
        return tr(u8"出力デバイスが見つかりません");
    return open();
}

// wanted の機器を開いてエンジンにつなぐ。戻り値はエラーメッセージ (成功なら空文字)
juce::String StreamMirrorOutput::open()
{
    // 「OS 既定へのフォールバック」はしない (2026-07 撤去): 既定デバイス = メインで使っている
    // インターフェイスという環境が大半で、黙って同じ I/O へミラーすると二重聞こえ事故になる。
    // 未選択 / 繋ぎ直しで消えたデバイスは明示エラーにして、ユーザーに選び直させる
    if (wanted.isEmpty() || ! deviceType->getDeviceNames(/*wantInputNames*/ false).contains(wanted))
        return tr(u8"ミラーの出力先デバイスが見つかりません。つなぐと自動で始まります。別の機器を使う場合は、環境設定で選び直してください。");

    device.reset(deviceType->createDevice(wanted, {}));
    if (device == nullptr)
        return tr(u8"ミラー出力デバイスを開けませんでした") + ": " + wanted;

    // SR はメインエンジンと同じものを優先 (リサンプル最小化)。無ければ 48k → 44.1k → 先頭。
    // 違っても reader のドリフト補正リサンプラが吸収するので動作はする。
    double sr = 0.0;
    {
        const auto rates  = device->getAvailableSampleRates();
        const double want = source->getSampleRate();
        for (double cand : { want, 48000.0, 44100.0 })
        {
            for (auto r : rates)
                if (std::abs(r - cand) < 1.0) { sr = r; break; }
            if (sr > 0.0) break;
        }
        if (sr <= 0.0) sr = rates.isEmpty() ? 48000.0 : rates[0];
    }

    // バッファはデバイス既定 (低遅延の必要が無いので安定優先)
    juce::BigInteger outCh;
    outCh.setRange(0, 2, true);
    const juce::String err = device->open({}, outCh, sr, device->getDefaultBufferSize());
    if (err.isNotEmpty())
    {
        device.reset();
        return err;
    }

    // reader (ミラーデバイス側) より先にエンジンへ登録しても、reader は priming で
    // 目標水位まで待つだけなので順序の競合は無い
    ring = std::make_shared<StreamMirrorRing>();
    source->setMirrorRing(ring);
    quietTicks = 0;
    blocksSeen = blocksPlayed.load();
    device->start(this);
    return {};
}

void StreamMirrorOutput::close()
{
    if (device != nullptr)
    {
        device->stop();    // reader スレッド停止 (以降 ring を読む者はいない)
        device->close();
        device.reset();
    }
    if (ring != nullptr)
    {
        // 解除後もエンジンの退役リストが回収まで保持するので、ここで手放しても UAF にならない。
        // 自分の所有を先に手放してから解除を publish する: publish 直後の sweep で use_count==1
        // になり通常は即回収される (逆順だと次の publish まで ~1MB のリングが残留していた)
        ring.reset();
        source->setMirrorRing(nullptr);
    }
}

void StreamMirrorOutput::stop(AudioEngine& engine)
{
    jassert(source == nullptr || source == &engine);
    juce::ignoreUnused(engine);
    stopTimer();
    close();
    if (deviceType != nullptr) deviceType->removeListener(this);
    deviceType.reset();    // デバイスを先に破棄してから
    wanted.clear();
    source = nullptr;
}

void StreamMirrorOutput::lost()
{
    close();
    retriesLeft = kRetries;
    if (auto fn = onLost) fn();
}

void StreamMirrorOutput::tryAgain()
{
    if (open().isEmpty())
        if (auto fn = onResumed) fn();
}

// 機器の一覧が変わった (抜けた / つながった)
void StreamMirrorOutput::audioDeviceListChanged()
{
    if (wanted.isEmpty()) return;
    const bool there = deviceType->getDeviceNames(/*wantInputNames*/ false).contains(wanted);
    if (device != nullptr) { if (! there) lost(); }
    else if (there)        { retriesLeft = kRetries; tryAgain(); }
}

// 一覧の知らせだけでは分からないもの: 音を取りに来なくなった機器を開き直す / つないだ直後で開けなかった機器を開く
void StreamMirrorOutput::timerCallback()
{
    if (device == nullptr)
    {
        if (wanted.isNotEmpty() && retriesLeft > 0) { --retriesLeft; deviceType->scanForDevices(); tryAgain(); }
        return;
    }
    const int now = blocksPlayed.load();
    quietTicks = now == blocksSeen ? quietTicks + 1 : 0;
    blocksSeen = now;
    if (quietTicks >= kQuietTicks) lost();
}

void StreamMirrorOutput::audioDeviceAboutToStart(juce::AudioIODevice* d)
{
    dstRate = d->getCurrentSampleRate();
    reader  = StreamMirrorReader();   // 溜め直しから開始
}

void StreamMirrorOutput::audioDeviceStopped() {}

void StreamMirrorOutput::audioDeviceIOCallbackWithContext(
    const float* const*, int,
    float* const* outputChannelData, int numOutputChannels, int numSamples,
    const juce::AudioIODeviceCallbackContext&)
{
    blocksPlayed.fetch_add(1, std::memory_order_relaxed);
    if (numOutputChannels <= 0 || outputChannelData == nullptr) return;

    // 3ch 以上のデバイスでは余りを無音に (ステレオのみ使う)
    for (int ch = 2; ch < numOutputChannels; ++ch)
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear(outputChannelData[ch], numSamples);

    float* L = outputChannelData[0];
    float* R = numOutputChannels > 1 ? outputChannelData[1] : nullptr;
    if (L == nullptr) return;

    if (ring != nullptr)
        reader.pull(*ring, L, R, numSamples, dstRate);
    else
    {
        juce::FloatVectorOperations::clear(L, numSamples);
        if (R != nullptr) juce::FloatVectorOperations::clear(R, numSamples);
    }
}
