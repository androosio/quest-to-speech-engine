// Test CLI for the StyleTTS2 core (no SAPI): st2say <espeak_dir> <model.onnx> <style.bin> <out.wav> "text" [threads]
//   st2say --phonemes <espeak_dir> "text"     prints the phonemes and token ids (to compare with Python)
// Multi-model mode (model unloading test, 2026-11-28): env ST2_MODELS="a.onnx;b.onnx;..." (<model.onnx> is then ignored,
// pass "-"), ST2_MAX=N models kept loaded (default 0 = unlimited), optional ST2_IDLE=sec idle unload. Loads each model in
// turn (the style for all), synthesises the text once, and prints the process memory, loaded / in-memory model counts and
// the unloads after each; with ST2_IDLE it then sleeps past the idle time, trims the cache and prints memory again.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include "st2core.h"
#include "st2fx.h"

static void WriteWav(const std::string& path, const std::vector<float>& pcm) {
  std::ofstream f(path, std::ios::binary);
  uint32_t n = (uint32_t)pcm.size(), dataBytes = n * 2, rate = st2::kSampleRate, byteRate = rate * 2;
  uint16_t fmt = 1, ch = 1, align = 2, bits = 16;
  uint32_t riff = 36 + dataBytes, fmtLen = 16;
  f.write("RIFF", 4); f.write((char*)&riff, 4); f.write("WAVEfmt ", 8); f.write((char*)&fmtLen, 4);
  f.write((char*)&fmt, 2); f.write((char*)&ch, 2); f.write((char*)&rate, 4); f.write((char*)&byteRate, 4);
  f.write((char*)&align, 2); f.write((char*)&bits, 2); f.write("data", 4); f.write((char*)&dataBytes, 4);
  for (float x : pcm) { int16_t s = (int16_t)(std::max(-1.f, std::min(1.f, x)) * 32767); f.write((char*)&s, 2); }
}

static void PrintMemory(const char* what) {
  printf("  %-34s working set %6.0f MB  private %6.0f MB  loaded %d  in memory %d\n", what, st2::ProcessWorkingSetMB(),
         st2::ProcessPrivateMB(), st2::LoadedModelCount(), st2::AliveModelCount());
  for (const auto& e : st2::TakeEvictions()) printf("    unloaded %s\n", e.c_str());
  fflush(stdout);
}

static int MultiModel(char** argv, int threads) {
  std::string err, list = getenv("ST2_MODELS");
  std::vector<std::string> models;
  for (size_t a = 0; a <= list.size();) {
    size_t b = list.find(';', a);
    if (b == std::string::npos) b = list.size();
    if (b > a) models.push_back(list.substr(a, b - a));
    a = b + 1;
  }
  int maxLoaded = getenv("ST2_MAX") ? atoi(getenv("ST2_MAX")) : 0;
  double idle = getenv("ST2_IDLE") ? atof(getenv("ST2_IDLE")) : 0;
  st2::SetModelCachePolicy(maxLoaded, idle);
  std::vector<float> style, pcm;
  if (!st2::LoadStyle(argv[3], &style, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  printf("%zu models, max loaded %d, idle unload %.0fs, %d threads\n", models.size(), maxLoaded, idle, threads);
  PrintMemory("start");
  for (const auto& m : models) {
    auto t0 = std::chrono::steady_clock::now();
    bool loaded = false;
    std::string note;
    double load, syn;
    {
      auto eng = st2::GetSharedEngine(m, threads, &err, &note, getenv("ST2_STREAM") != nullptr, &loaded);
      if (!eng) { fprintf(stderr, "%s: %s\n", m.c_str(), err.c_str()); return 1; }
      load = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      auto t1 = std::chrono::steady_clock::now();
      if (!eng->Synthesize(argv[5], style, 1.0f, &pcm, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
      syn = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    }  // this test's reference dropped: the cache alone decides what stays in memory
    std::string base = m.substr(m.find_last_of("\\/") + 1);
    printf("%s: %s %.2fs, synth %.2fs for %.1fs audio\n", base.c_str(), loaded ? "loaded" : "cached", load, syn,
           pcm.size() / (double)st2::kSampleRate);
    PrintMemory(("after " + base).c_str());
  }
  WriteWav(argv[4], pcm);
  if (idle > 0) {
    std::this_thread::sleep_for(std::chrono::duration<double>(idle + 1));
    st2::TrimModelCache();
    PrintMemory("after idle trim");
  }
  return 0;
}

// ST2_LINE=1 (2026-12-05): one line as the game reads it, timed in real time (a model of st2sapi.cpp's flow, to measure a slow
// PC without the game). The addon asks for a sentence a piece: the first is made live ({trim}); when the client reports it
// started (Speak returned), the rest go to a prefetch worker, one after the other; each next piece is asked for when the one
// before has played (Speak's return + its length) and is taken from the cache, joined while it is being made, or made live.
// Prints, per sentence, how long after the audio before it ended it starts, and the gaps inside it.
// ST2_OLD_WAIT=1: a piece being prefetched is waited for to its end (the engine before 2026-12-05; with ST2_FIXED_PLAN=1).
#include <condition_variable>
#include <mutex>
static int LineSim(std::shared_ptr<st2::Engine> eng, const std::vector<std::string>& sents, const std::vector<float>& style, const char* voice) {
  using Clock = std::chrono::steady_clock;
  const auto T0 = Clock::now();
  auto now = [&] { return std::chrono::duration<double>(Clock::now() - T0).count(); };
  auto sleepUntil = [&](double t) { double d = t - now(); if (d > 0) std::this_thread::sleep_for(std::chrono::duration<double>(d)); };
  const bool oldWait = getenv("ST2_OLD_WAIT") != nullptr;
  struct Flight { std::vector<double> ready, len; double holdUntil = 0; bool finished = false; };
  const size_t N = sents.size();
  std::mutex m; std::condition_variable cv;
  std::vector<Flight> fl(N); std::vector<int> state(N, 0);  // 0 queued, 1 being made, 2 made, 3 taken over
  double due = 0; bool go = false, quit = false; int live = 0; std::string err;
  auto make = [&](size_t k, bool trim, double head) {  // fills fl[k] as the chunks come
    eng->Synthesize(sents[k], style, 1.0f, [&](const float*, size_t n, double hold) {
      std::lock_guard<std::mutex> lk(m);
      if (fl[k].ready.empty()) fl[k].holdUntil = now() + hold;
      fl[k].ready.push_back(now()); fl[k].len.push_back(n / (double)st2::kSampleRate);
      cv.notify_all(); return true; }, &err, voice, trim, false, true, head);
    std::lock_guard<std::mutex> lk(m); fl[k].finished = true; cv.notify_all();
  };
  std::thread worker([&] {
    for (size_t k = 1; k < N; k++) {
      double head;
      {
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return quit || (go && live == 0); });
        if (quit) return;
        if (state[k] != 0) continue;
        state[k] = 1; head = std::max(0.0, due - now());
      }
      make(k, false, head);
      std::lock_guard<std::mutex> lk(m);
      double len = 0; for (double d : fl[k].len) len += d;
      due = std::max(due, fl[k].holdUntil) + len; state[k] = 2;
    }
  });
  double audioEnd = 0, firstAudio = 0, waits = 0, gaps = 0, audio = 0, asked = 0;
  for (size_t k = 0; k < N; k++) {
    const double q = now(); int how;
    {
      std::unique_lock<std::mutex> lk(m);
      how = k == 0 ? 0 : state[k];
      if (how == 0) { state[k] = 3; live++; }
    }
    if (how == 0) { make(k, k == 0, 0); std::lock_guard<std::mutex> lk(m); live--; cv.notify_all(); }
    else { std::unique_lock<std::mutex> lk(m); cv.wait(lk, [&] { return fl[k].finished; }); }
    const double ret = now();  // Speak returns: the client starts playing its (silent) stream
    // When each chunk could be played: when it was ready, not before the piece was asked for; a prefetched piece that was
    // waited for whole (the old engine), when it was all made.
    const Flight& f = fl[k];
    double play = 0, gap = 0, len = 0, start = 0;
    for (size_t i = 0; i < f.ready.size(); i++) {
      double a = std::max(q, how == 1 && oldWait ? ret : f.ready[i]);
      if (i == 0) { start = how == 2 ? a : std::max(a, f.holdUntil); play = start; }
      else if (a > play) { gap += a - play; play = a; }
      play += f.len[i]; len += f.len[i];
    }
    static const char* names[] = {"made live", "joined while made", "from the cache"};
    printf("  sentence %zu: asked %5.2fs  starts %5.2fs  (%.2fs after the audio before it, %.2fs after asking)  gaps inside %.2fs  %4.1fs audio  %zu chunks  %s\n",
           k + 1, q, start, start - audioEnd, start - q, gap, len, f.ready.size(), names[how]);
    if (k == 0) firstAudio = start; else waits += start - audioEnd;
    gaps += gap; audio += len; audioEnd = play; asked = q;
    if (k == 0) { std::lock_guard<std::mutex> lk(m); due = ret + len; go = true; cv.notify_all(); }
    // The client reports the piece finished and the addon asks for the next: after a silent stream as long as the speech
    // (the old engine), or as long as what is left of it to play, + 0.17 s (st2sapi.cpp).
    sleepUntil(oldWait ? std::max(ret + len, play) : std::max(ret, play) + 0.17);
  }
  { std::lock_guard<std::mutex> lk(m); quit = true; cv.notify_all(); }
  worker.join();
  printf("line: first audio %.2fs  silence between sentences %.2fs  gaps inside sentences %.2fs  line over at %.2fs for %.1fs audio\n",
         firstAudio, waits, gaps, audioEnd, audio);
  (void)asked;
  return 0;
}

int main(int argc, char** argv) {
  std::string err;
  if (argc >= 4 && !strcmp(argv[1], "--phonemes")) {
    if (!st2::InitEspeak(argv[2], &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    for (const auto& s : st2::SplitSentences(argv[3])) {
      std::string p = st2::Phonemize(s, getenv("ST2_VOICE") ? getenv("ST2_VOICE") : "en-us", getenv("ST2_INTERJ") != nullptr);
      printf("%s\n", p.c_str());
      for (auto id : st2::Tokenize(p)) printf("%lld ", (long long)id);
      printf("\n");
    }
    return 0;
  }
  // st2say --to-ort <model.onnx>...: writes <model>.ort beside each (the engine then loads it without a cache; SaveOrtModel).
  if (argc >= 3 && !strcmp(argv[1], "--to-ort")) {
    std::string exe = argv[0], exeDir = exe.find_last_of("\\/") == std::string::npos ? "." : exe.substr(0, exe.find_last_of("\\/"));
    if (!st2::InitRuntime(exeDir, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    for (int i = 2; i < argc; i++) {
      std::string in = argv[i], out = in.size() > 5 && in.compare(in.size() - 5, 5, ".onnx") == 0 ? in.substr(0, in.size() - 5) + ".ort" : in + ".ort";
      auto t = std::chrono::steady_clock::now();
      if (!st2::SaveOrtModel(in, out, &err)) { fprintf(stderr, "%s: %s\n", in.c_str(), err.c_str()); return 1; }
      printf("%s  %.1fs\n", out.c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count());
    }
    return 0;
  }
  if (argc < 6) { fprintf(stderr, "usage: st2say <espeak_dir> <model.onnx> <style.bin> <out.wav> \"text\" [threads] [espeak_voice]\n"); return 2; }
  int threads = argc > 6 ? atoi(argv[6]) : 4;
  if (!st2::InitEspeak(argv[1], &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  std::string exe = argv[0], exeDir = exe.find_last_of("\\/") == std::string::npos ? "." : exe.substr(0, exe.find_last_of("\\/"));
  if (!st2::InitRuntime(exeDir, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  if (getenv("ST2_MODELS")) return MultiModel(argv, threads);
  auto t0 = std::chrono::steady_clock::now();
  std::string note;
  auto eng = st2::GetSharedEngine(argv[2], threads, &err, &note, getenv("ST2_STREAM") != nullptr);
  if (!eng) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  printf("device: %s\n", note.c_str());
  double load = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::vector<float> style, shortSt, all, pcm;
  if (!st2::LoadStyle(argv[3], &style, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  // ST2_SHORT=<N>_short.bin (2026-11-30): as the SAPI engine, a lone short sentence on an Interj model gets this style.
  if (getenv("ST2_SHORT") && !st2::LoadStyle(getenv("ST2_SHORT"), &shortSt, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  // ST2_FX="cyborg 0.75 110" | "suboct" | "ghost [wet]" (2026-12-03): the per-voice post-effect, per sentence with the tail carried
  // into the next one, as the SAPI engine does (st2fx.h).
  st2fx::Fx fx; st2fx::FxTail tail;
  if (const char* e = getenv("ST2_FX")) { char k[32] = {0}; double fa = 0, fb = 0, fc = 0; if (sscanf(e, "%31s %lf %lf %lf", k, &fa, &fb, &fc) >= 1) fx = st2fx::Parse(k, fa, fb, fc); }
  // Expressiveness test (2026-12-05): ST2_MIX="alpha,beta" (default 0.3,0.7), ST2_NOISE=<diffusion noise scale> (default 1),
  // ST2_SEED=<n> (fixes the diffusion's starting noise only: the graphs have random ops of their own, so takes still differ), ST2_SHOUT=<N>_shout.bin + ST2_SHOUTBLEND=0-1: a sentence
  // ending in "!" gets that share of the shout style, as the SAPI engine's ShoutBlend does.
  if (const char* e = getenv("ST2_MIX")) { float a = 0.3f, b = 0.7f; if (sscanf(e, "%f,%f", &a, &b) == 2) eng->SetMix(a, b); }
  if (const char* e = getenv("ST2_NOISE")) eng->SetNoiseScale((float)atof(e));
  if (const char* e = getenv("ST2_SEED")) eng->Seed((uint32_t)strtoul(e, nullptr, 10));
  // ST2_LIVELY=<N>_lively.bin + ST2_LIVELYBLEND=0-1 (2026-12-05, default 0.5): mixed into the calm style first, as the SAPI engine's LivelyBlend.
  if (const char* e = getenv("ST2_LIVELY")) {
    std::vector<float> lv;
    if (!st2::LoadStyle(e, &lv, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    const float w = getenv("ST2_LIVELYBLEND") ? (float)atof(getenv("ST2_LIVELYBLEND")) : 0.5f;
    for (size_t i = 0; i < style.size() && i < lv.size(); i++) style[i] = (1 - w) * style[i] + w * lv[i];
  }
  std::vector<float> shoutSt;
  const float shoutBlend = getenv("ST2_SHOUTBLEND") ? (float)atof(getenv("ST2_SHOUTBLEND")) : 0.f;
  if (getenv("ST2_SHOUT") && !st2::LoadStyle(getenv("ST2_SHOUT"), &shoutSt, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  // ST2_SHOUTSTRONG=0-1 (2026-12-05): graded shouts, st2::ShoutShare(sentence, ST2_SHOUTBLEND, ST2_SHOUTSTRONG) per sentence.
  const float shoutStrong = getenv("ST2_SHOUTSTRONG") ? (float)atof(getenv("ST2_SHOUTSTRONG")) : shoutBlend;
  auto styleFor = [&](const std::string& s) {
    const float w = shoutSt.size() == style.size() ? st2::ShoutShare(s, shoutBlend, shoutStrong) : 0.f;
    if (w <= 0) return style;
    std::vector<float> st = style;
    for (size_t i = 0; i < style.size(); i++) st[i] = (1 - w) * style[i] + w * shoutSt[i];
    return st;
  };
  double syn = 0, first = -1;
  std::vector<std::string> sents = st2::SplitSentences(argv[5]);
  // Short-sentence check (2026-12-05): ST2_NOSPLIT=1 synthesises the whole text as ONE piece (what joining a short sentence to the
  // next would give); ST2_EACH=1 also writes every sentence to <out minus .wav>_<n>.wav (one model load for many test sentences).
  if (getenv("ST2_NOSPLIT")) sents = {argv[5]};
  // ST2_PRIME=1 (2026-12-05): the first sentence made once before the timed run, as chunks, so the engine knows this PC's
  // generator speed as it does in a game after its first line (the adaptive chunk plan starts from it).
  if (getenv("ST2_PRIME") && !sents.empty())
    eng->Synthesize(sents[0], style, 1.0f, [](const float*, size_t, double) { return true; }, &err, argc > 7 ? argv[7] : "en-us");
  if (getenv("ST2_LINE")) { printf("load %.2fs\n", load); return LineSim(eng, sents, style, argc > 7 ? argv[7] : "en-us"); }
  for (size_t si = 0; si < sents.size(); si++) {
    const std::string& s = sents[si];
    auto a = std::chrono::steady_clock::now();
    double firstChunk = -1; pcm.clear();
    double hold = 0;
    const bool useShort = !shortSt.empty() && eng->Interj() && st2::LoneShort(s);
    if (getenv("ST2_DEBUG_SHOUT")) fprintf(stderr, "shout %.2f: %s\n", shoutSt.empty() ? 0.f : st2::ShoutShare(s, shoutBlend, shoutStrong), s.c_str());
    bool ok = eng->Synthesize(s, useShort ? shortSt : styleFor(s), getenv("ST2_SPEED") ? (float)atof(getenv("ST2_SPEED")) : 1.0f, [&](const float* x, size_t n, double h) {
      if (firstChunk < 0) { firstChunk = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count(); hold = h; }
      pcm.insert(pcm.end(), x, x + n); return true; }, &err, argc > 7 ? argv[7] : "en-us", getenv("ST2_TRIM") != nullptr && first < 0, useShort);
    if (!ok) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    double dt = firstChunk + hold;  // time to first audio incl. the anti-gap hold (= whole sentence when not streaming)
    if (first < 0) first = dt;
    double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();  // the whole sentence made
    if (getenv("ST2_PER_SENTENCE")) printf("  first audio %5.2fs (front %.2fs, hold %.2fs)  made in %5.2fs  %3zu chars  %4.1fs audio  %s\n", dt, eng->LastFrontSec(), hold, total, s.size(), pcm.size() / (double)st2::kSampleRate, s.c_str());
    syn += dt;
    if (fx.Any()) { st2fx::Fx pf = fx; pf.shout = st2fx::EndsInBang(s); pcm = tail.Process(pf, pcm, st2::kSampleRate); auto pause = tail.Process({}, std::vector<float>(st2::kSampleRate / 8, 0.f), st2::kSampleRate);
      all.insert(all.end(), pcm.begin(), pcm.end()); all.insert(all.end(), pause.begin(), pause.end()); continue; }
    if (getenv("ST2_EACH")) { std::string o = argv[4]; o = o.substr(0, o.size() - 4) + "_" + std::to_string(si + 1) + ".wav"; WriteWav(o, pcm); }
    all.insert(all.end(), pcm.begin(), pcm.end());
    all.insert(all.end(), st2::kSampleRate / 8, 0.f);  // short pause between sentences
  }
  if (fx.Any()) { auto t = tail.Flush(); all.insert(all.end(), t.begin(), t.end()); }
  WriteWav(argv[4], all);
  if (getenv("ST2_PROFILE")) printf("profile %s\n", eng->EndProfiling().c_str());
  double audio = all.size() / (double)st2::kSampleRate;
  printf("load %.2fs  first audio %.2fs  sum of first-audio times %.2fs for %.1fs audio\n", load, first, syn, audio);
  return 0;
}
