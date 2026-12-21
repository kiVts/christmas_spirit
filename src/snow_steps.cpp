// Christmas Spirit: steps in snow (see snow_steps.h).
#include "snow_steps.h"

#include "snow_step_sounds.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <thread>

namespace xmas {

uint32_t StepChoice::roll()
{
    state_ ^= state_ << 13;
    state_ ^= state_ >> 17;
    state_ ^= state_ << 5;
    return state_;
}

StepChoice::Step StepChoice::next(int sounds)
{
    Step s;
    if (sounds <= 0) return s;
    for (int i = 0; i < 32; ++i) {
        s.sound = int(roll() % uint32_t(sounds));
        if (sounds < 4 || (s.sound != last_[0] && s.sound != last_[1] && s.sound != last_[2])) break;
    }
    last_[2] = last_[1], last_[1] = last_[0], last_[0] = s.sound;
    // Up to one and a half semitones and a decibel and a half either way.
    const double a = roll() / 4294967295.0 * 2 - 1, b = roll() / 4294967295.0 * 2 - 1;
    s.pitch = float(std::pow(2.0, (2.0 + a * 1.5) / 12)); // two semitones up: light boots
    s.gain = float(std::pow(10.0, b * 1.5 / 20));
    return s;
}

std::vector<int16_t> decode_step(const uint8_t* data, uint32_t bytes)
{
    static constexpr int kStep[89] = {
        7,    8,    9,    10,   11,   12,   13,   14,   16,   17,   19,   21,   23,   25,   28,   31,   34,   37,
        41,   45,   50,   55,   60,   66,   73,   80,   88,   97,   107,  118,  130,  143,  157,  173,  190,  209,
        230,  253,  279,  307,  337,  371,  408,  449,  494,  544,  598,  658,  724,  796,  876,  963,  1060, 1166,
        1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
        7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static constexpr int kIndex[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    std::vector<int16_t> out;
    out.reserve(size_t(bytes) * 2);
    int value = 0, index = 0;
    for (uint32_t i = 0; i < bytes * 2; ++i) {
        const int code = i & 1 ? data[i / 2] >> 4 : data[i / 2] & 15, step = kStep[index];
        int d = step >> 3;
        if (code & 4) d += step;
        if (code & 2) d += step >> 1;
        if (code & 1) d += step >> 2;
        value = std::clamp(code & 8 ? value - d : value + d, -32768, 32767);
        index = std::clamp(index + kIndex[code & 7], 0, 88);
        out.push_back(int16_t(value));
    }
    return out;
}

void place_step(V3 step, V3 listener, V3 right, float& left_gain, float& right_gain)
{
    // The game's own steps: full up to 5 m, gone at 25 m.
    const V3 to = step - listener;
    const double d = len(to), level = std::clamp(1.0 - (d - 5.0) / 20.0, 0.0, 1.0);
    const double flat = std::sqrt(to.x * to.x + to.z * to.z);
    // To a side by where it is, less so right under the listener's feet.
    const double side = flat > 1e-6 ? dot(to, right) / std::max(flat, 2.5) : 0;
    const double angle = (std::clamp(side, -1.0, 1.0) * 0.8 + 1) * 0.78539816339;
    left_gain = float(level * level * std::cos(angle) * 1.41421356);
    right_gain = float(level * level * std::sin(angle) * 1.41421356);
}

struct StepPlayer::Device : IXAudio2EngineCallback {
    static constexpr int kVoices = 10;
    HMODULE library = nullptr;
    IXAudio2* engine = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* voices[kVoices] = {};
    int next = 0;
    UINT32 channels = 2;
    std::vector<int16_t> sounds[std::size(kStepSounds)];
    std::atomic<bool> lost{false};

    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override { lost = true; } // the sound device went away

    bool open()
    {
        library = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        using Create = HRESULT(__stdcall*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
        const auto create = library ? reinterpret_cast<Create>(GetProcAddress(library, "XAudio2Create")) : nullptr;
        if (!create || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR))) return false;
        engine->RegisterForCallbacks(this);
        if (FAILED(engine->CreateMasteringVoice(&master))) return false;
        XAUDIO2_VOICE_DETAILS details = {};
        master->GetVoiceDetails(&details);
        channels = details.InputChannels;
        WAVEFORMATEX format = {WAVE_FORMAT_PCM, 1, DWORD(kStepRate), DWORD(kStepRate) * 2, 2, 16, 0};
        for (auto& v : voices)
            if (FAILED(engine->CreateSourceVoice(&v, &format, 0, 2.0f)) || FAILED(v->Start())) return false;
        for (size_t i = 0; i < std::size(kStepSounds); ++i)
            sounds[i] = decode_step(kStepData + kStepSounds[i].at, kStepSounds[i].bytes);
        return true;
    }
    ~Device()
    {
        for (auto* v : voices)
            if (v) v->DestroyVoice();
        if (master) master->DestroyVoice();
        if (engine) engine->Release();
        // (the library stays loaded: its threads may still be on their way out)
    }
};

StepPlayer::StepPlayer(Log log) : log_(log), choice_(GetTickCount()) {}
StepPlayer::~StepPlayer()
{
    // The process is ending: the audio threads are gone already, nothing to take down in order.
    (void)device_.release();
}

void StepPlayer::start()
{
    if (!started_.exchange(true)) std::thread([this] { open(); }).detach();
}

void StepPlayer::open()
{
    auto device = std::make_unique<Device>();
    if (!device->open()) {
        log_("snow: no sound device for the steps in snow");
        Sleep(10000);
        started_ = false; // asked for again at the next step
        return;
    }
    std::lock_guard guard(lock_);
    device_ = std::move(device);
    ready_.store(true, std::memory_order_release);
}

void StepPlayer::play(float left, float right)
{
    if (!ready()) return start();
    if (!(left + right > 0.002f)) return;
    std::lock_guard guard(lock_);
    if (!device_) return; // (lost a moment ago, by another thread's step)
    if (device_->lost) {
        ready_ = false;
        device_.reset();
        started_ = false;
        return;
    }
    const StepChoice::Step step = choice_.next(int(std::size(kStepSounds)));
    IXAudio2SourceVoice* v = device_->voices[device_->next];
    device_->next = (device_->next + 1) % Device::kVoices;
    v->Stop();
    v->FlushSourceBuffers();
    v->SetFrequencyRatio(step.pitch);
    v->SetVolume(step.gain * 0.3f); // a quiet sound under everything else
    float matrix[XAUDIO2_MAX_AUDIO_CHANNELS] = {};
    if (device_->channels < 2) matrix[0] = (left + right) * 0.5f;
    else matrix[0] = left, matrix[1] = right;
    v->SetOutputMatrix(device_->master, 1, device_->channels, matrix);
    const auto& sound = device_->sounds[step.sound];
    XAUDIO2_BUFFER buffer = {};
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    buffer.AudioBytes = UINT32(sound.size() * 2);
    buffer.pAudioData = reinterpret_cast<const BYTE*>(sound.data());
    v->SubmitSourceBuffer(&buffer);
    v->Start();
}

} // namespace xmas
