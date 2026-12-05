// st2play.h (2026-12-01): direct playback for the SAPI engine.
// WoW asks SAPI for 16 kHz audio, which caps every voice at 8 kHz (engine log "output format asked for"). In direct mode the
// engine plays its own 24 kHz audio on the default Windows output (WASAPI shared mode, Windows' own sample-rate converter)
// from inside the caller's process, and hands the caller silence of the same length, so its timing, events and stop/skip
// still work. A detached thread feeds the device from a queue. 2026-12-01 (owner: 'the first test worked, the second was silent'):
// a Speak() that blocked for the line's real duration left WoW's TTS stuck, so Speak() now returns at synthesis speed as in the
// normal path and the player outlives it; the next spoken line stops it (Start() below).
#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace st2 {

class DirectPlayer {
 public:
  // Opens the default render device for `rate` Hz mono 16 bit on a detached thread that keeps the player alive until it has
  // played everything (or Stop()). ok() false (and `err`) when it can't: use the normal path.
  static std::shared_ptr<DirectPlayer> Start(int rate, bool mute) {
    std::shared_ptr<DirectPlayer> p(new DirectPlayer(rate, mute));
    std::thread([p] { p->Run(); }).detach();
    std::unique_lock<std::mutex> lk(p->m_);
    p->cv_.wait(lk, [&] { return p->state_ != 0; });
    return p;
  }
  bool ok() const { return state_ == 1; }
  const std::string& err() const { return err_; }

  void Push(const int16_t* x, size_t n) {
    std::lock_guard<std::mutex> lk(m_);
    q_.insert(q_.end(), x, x + n); pushed_ += n; cv_.notify_all();
  }
  // 2026-12-03 (owner: 'just have it play over the new sentence'): what is pushed after MarkMainEnd() is the line's effect tail
  // (reverb / echo). The caller's silent stream doesn't wait for it, so the next line starts on time; OnlyTailLeft() tells the next
  // line to let this player ring out under it instead of cutting it. `slack` samples of speech still queued count as the tail
  // too (WoW's clock and the device's drift a little).
  void MarkMainEnd() { std::lock_guard<std::mutex> lk(m_); mainEnd_ = pushed_; }
  bool OnlyTailLeft(size_t slack) {
    std::lock_guard<std::mutex> lk(m_);
    return mainEnd_ != (size_t)-1 && pushed_ > mainEnd_ && popped_ + slack >= mainEnd_ && !done_;
  }
  // Samples pushed that the feeder has not handed to the device yet (the device holds up to ~120 ms more).
  size_t Queued() { std::lock_guard<std::mutex> lk(m_); return pushed_ - popped_; }
  // No more audio: Wait() returns once the device has played everything.
  void Finish() { std::lock_guard<std::mutex> lk(m_); finished_ = true; cv_.notify_all(); }
  // True once all audio played (after Finish), or the player stopped/failed.
  bool Done() { std::lock_guard<std::mutex> lk(m_); return done_; }
  void Stop() { abort_ = true; std::lock_guard<std::mutex> lk(m_); cv_.notify_all(); }

 private:
  DirectPlayer(int rate, bool mute) : rate_(rate), mute_(mute) {}
  void Fail(const std::string& e) {
    std::lock_guard<std::mutex> lk(m_); err_ = e; state_ = 2; done_ = true; cv_.notify_all();
  }
  void Run() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool comInit = SUCCEEDED(hr);
    IMMDeviceEnumerator* en = nullptr; IMMDevice* dev = nullptr; IAudioClient* ac = nullptr; IAudioRenderClient* rc = nullptr;
    auto cleanup = [&] {
      if (rc) rc->Release(); if (ac) ac->Release(); if (dev) dev->Release(); if (en) en->Release();
      if (comInit) CoUninitialize();
    };
    WAVEFORMATEX wf = {};
    wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 1; wf.nSamplesPerSec = rate_; wf.wBitsPerSample = 16;
    wf.nBlockAlign = 2; wf.nAvgBytesPerSec = rate_ * 2;
    UINT32 frames = 0;
    if (FAILED(hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) ||
        FAILED(hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
        FAILED(hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac)) ||
        FAILED(hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                   3000000 /* 300 ms */, 0, &wf, nullptr)) ||
        FAILED(hr = ac->GetBufferSize(&frames)) ||
        FAILED(hr = ac->GetService(__uuidof(IAudioRenderClient), (void**)&rc))) {
      char b[64]; snprintf(b, sizeof b, "WASAPI setup failed, hr 0x%08lx", (unsigned long)hr);
      cleanup(); Fail(b); return;
    }
    { std::lock_guard<std::mutex> lk(m_); state_ = 1; cv_.notify_all(); }
    bool started = false;
    // 2026-12-01 (owner: closing the window still clicked with a 25 ms volume ramp, which the device applies in steps):
    // only ~120 ms go ahead into the device buffer (enough against a slow thread wake-up), the rest waits in q_, so a stop can fade the samples themselves: the
    // next 60 ms of the line, shaped by a raised-cosine curve, then silence.
    const UINT32 ahead = std::min<UINT32>(frames, (UINT32)(rate_ * 12 / 100));
    auto put = [&](const int16_t* x, size_t n) {  // writes n samples as room allows; false when the device failed
      size_t off = 0;
      while (off < n) {
        UINT32 pad = 0;
        if (FAILED(ac->GetCurrentPadding(&pad))) return false;
        size_t k = std::min<size_t>(n - off, frames - pad);
        if (!k) { Sleep(2); continue; }
        BYTE* p = nullptr;
        if (FAILED(rc->GetBuffer((UINT32)k, &p))) return false;
        memcpy(p, x + off, k * 2); rc->ReleaseBuffer((UINT32)k, 0); off += k;
      }
      return true;
    };
    for (;;) {
      if (abort_) break;
      UINT32 pad = 0;
      if (FAILED(ac->GetCurrentPadding(&pad))) break;
      UINT32 room = pad < ahead ? ahead - pad : 0;
      size_t n = 0; bool fin = false;
      {
        std::unique_lock<std::mutex> lk(m_);
        if (q_.empty() && !finished_) cv_.wait_for(lk, std::chrono::milliseconds(5));
        n = std::min<size_t>(room, q_.size()); fin = finished_ && q_.empty();
        if (n) {
          BYTE* p = nullptr;
          if (FAILED(rc->GetBuffer((UINT32)n, &p))) break;
          int16_t* d = (int16_t*)p;
          for (size_t i = 0; i < n; i++) { d[i] = mute_ ? 0 : q_.front(); q_.pop_front(); }
          popped_ += n;
          rc->ReleaseBuffer((UINT32)n, 0);
          fin = finished_ && q_.empty();
        }
      }
      // Start once ~60 ms are buffered (or the line is shorter), so the start doesn't underrun.
      if (!started && (pad + n >= (UINT32)(rate_ * 6 / 100) || fin)) { ac->Start(); started = true; }
      if (fin) {
        // Drain: wait until the device has played what it holds.
        while (!abort_ && SUCCEEDED(ac->GetCurrentPadding(&pad)) && pad > 0) Sleep(5);
        break;
      }
      if (!n) Sleep(started ? 3 : 1);
    }
    if (started && abort_) {
      // The fade: the next kFadeMs of the line (zeros past its end), raised-cosine down to silence, then let it play out.
      const size_t fn = (size_t)(rate_ * kFadeMs / 1000);
      std::vector<int16_t> fade(fn, 0);
      {
        std::lock_guard<std::mutex> lk(m_);
        for (size_t i = 0; i < fn && !q_.empty(); i++) { fade[i] = mute_ ? 0 : q_.front(); q_.pop_front(); }
      }
      for (size_t i = 0; i < fn; i++) fade[i] = (int16_t)(fade[i] * 0.5f * (1.f + std::cos(3.14159265f * (float)i / (float)fn)));
      if (put(fade.data(), fn)) {
        UINT32 pad = 0;
        while (SUCCEEDED(ac->GetCurrentPadding(&pad)) && pad > 0) Sleep(3);
      }
    }
    if (started) ac->Stop();
    ac->Reset();
    cleanup();
    std::lock_guard<std::mutex> lk(m_); done_ = true; cv_.notify_all();
  }

  static constexpr double kFadeMs = 60;
  int rate_; bool mute_;
  std::mutex m_; std::condition_variable cv_;
  std::deque<int16_t> q_;
  size_t pushed_ = 0, popped_ = 0, mainEnd_ = (size_t)-1;
  bool finished_ = false, done_ = false; int state_ = 0; std::string err_;
  std::atomic<bool> abort_{false};
};

}  // namespace st2
