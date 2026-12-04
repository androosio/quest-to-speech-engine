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
  double syn = 0, first = -1;
  std::vector<std::string> sents = st2::SplitSentences(argv[5]);
  for (size_t si = 0; si < sents.size(); si++) {
    const std::string& s = sents[si];
    auto a = std::chrono::steady_clock::now();
    double firstChunk = -1; pcm.clear();
    double hold = 0;
    const bool useShort = !shortSt.empty() && eng->Interj() && st2::LoneShort(s);
    bool ok = eng->Synthesize(s, useShort ? shortSt : style, getenv("ST2_SPEED") ? (float)atof(getenv("ST2_SPEED")) : 1.0f, [&](const float* x, size_t n, double h) {
      if (firstChunk < 0) { firstChunk = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count(); hold = h; }
      pcm.insert(pcm.end(), x, x + n); return true; }, &err, argc > 7 ? argv[7] : "en-us", getenv("ST2_TRIM") != nullptr && first < 0, useShort);
    if (!ok) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    double dt = firstChunk + hold;  // time to first audio incl. the anti-gap hold (= whole sentence when not streaming)
    if (first < 0) first = dt;
    if (getenv("ST2_PER_SENTENCE")) printf("  first audio %5.2fs (front %.2fs, hold %.2fs)  %3zu chars  %4.1fs audio  %s\n", dt, eng->LastFrontSec(), hold, s.size(), pcm.size() / (double)st2::kSampleRate, s.c_str());
    syn += dt;
    if (fx.Any()) { st2fx::Fx pf = fx; pf.shout = st2fx::EndsInBang(s); pcm = tail.Process(pf, pcm, st2::kSampleRate); auto pause = tail.Process({}, std::vector<float>(st2::kSampleRate / 8, 0.f), st2::kSampleRate);
      all.insert(all.end(), pcm.begin(), pcm.end()); all.insert(all.end(), pause.begin(), pause.end()); continue; }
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
