// SAPI 5 text-to-speech engine for StyleTTS2 voices (in-process COM DLL, x64). WoW's C_VoiceChat.SpeakText
// reaches it through SAPI like the Spoken Players engine: one voice token per model, the speaker chosen by a
// "{sp:N}" code at the start of the text (the Quest To Speech addon's protocol), SAPI <silence> tags honoured.
//
// Voice token values (HKLM\SOFTWARE\Microsoft\Speech\Voices\Tokens\<token>), written by install.ps1:
//   CLSID      this engine's CLSID
//   ModelPath  full path of the .onnx model
//   StyleDir   folder with <speaker>_calm.bin (and optional <speaker>_shout.bin; optional <speaker>_short.bin = the style for a
//              lone short sentence on a short-line-trained model, 2026-11-30), float32[256] each, and optional
//              gains.txt: "<speaker> <dB>" per line, each speaker's gain to a common loudness (measured offline; a
//              speaker not listed gets 0 dB). Output goes through a soft limiter, so a gain never clips.
//              fx.txt (2026-12-03, optional): "<speaker> <effect> [a] [b]" per line, a post-effect on that voice (st2fx.h):
//              cyborg [amount] [f0] (mechagnome), suboct (earthen), ghost [wet] (ethereal). Such a voice is synthesised a whole
//              sentence at a time (no streaming within the sentence); reverb / echo tails run on into the next piece.
//   DataDir    folder holding libespeak-ng.dll and espeak-ng-data\ (the engine DLL's folder by default)
//   Threads    onnxruntime threads (DWORD; 0 or absent = physical cores - 2, clamped to 2..8: leaves cores for WoW; with 4 cores
//              or fewer: one per core when the cores run two threads each, else all cores but one)
//   EspeakVoice espeak-ng voice for the phonemes (default en-us; en-029 for trolls, as the model was trained)
//   Streaming  1 = stream sentences in chunks when <model>.front/.gen.onnx exist (DWORD, default 0: WoW renders a whole
//              utterance before playing it, so chunking only adds overlap work there; whole-sentence is fastest)
//   ShoutBlend 0-100: how much of the shout style a sentence ending in "!" gets (DWORD, default 0)
//   ShoutStrong 0-100 (2026-12-05, players: 'shouted lines are too tame'; owner's blind shout test: graded 20/80 won 14 of 24): the
//              share for a clear shout instead (st2::ShoutShare: 4 words or fewer and not a greeting/thanks/praise/reply, an ALL-CAPS
//              word, or "!!"); other "!" sentences keep ShoutBlend (DWORD, default 80; at or below ShoutBlend = no grading)
//   LivelyBlend 0-100 (2026-12-05, owner's blind lively-blend test: half won Best 11 of 23, fully lively 'most lively' 15 of 23): how
//              much of the speaker's lively style (<speaker>_lively.bin: animated lines read in its own voice) is mixed into its calm
//              style, before the shout blend (DWORD, default 50; no lively file = calm as is). lively.txt in the style folder
//              (optional): "<speaker> <0-100>" per line overrides it for that voice
//   speed.txt  (style folder, optional; 2026-12-11, owner: the dracthyr voices are slow, 'x1.25 is much better'): "<speaker> <factor>"
//              per line, the voice's own reading speed (0.5-2.0) multiplied into the rate's speed (the model's own durations, not a
//              time stretch); the result stays within the rate's 0.5-2.5
//   MaxModels  models kept loaded at once, least recently used unloaded first (DWORD; 0 = unlimited; absent or 0xFFFFFFFF =
//              auto: a tenth of the PC's RAM / the model's estimated loaded size (max(200 MB, 1.25 x file size): c5 models
//              are ~195 MB in WoW), at least 2 — as Spoken Players sizes its cache; 16 GB -> 8, 96 GB -> 48). A hard cap:
//              room is made before a load starts (a model still speaking a line is freed when that line ends)
//   IdleMinutes unload a model unused for this long (DWORD, default 15, 0 = never); checked every 30 s
// Models are shared by every voice that names the same ModelPath, and loaded on demand: Speak reloads an unloaded model
// (~1.2 s; the addon's silent "{sp:0}." preload ping on mouseover hides most of it). MaxModels and IdleMinutes are
// process-wide; the last voice object created sets them (install.ps1 writes the same values to every token).
// Errors and timings go to %LOCALAPPDATA%\StyleTTS2 Voices\st2sapi.log: one "voice" line per voice object (ready time, process memory) and one
// "line" line per Speak (time to first audio, synthesis time vs audio length), and one line per model unload/reload.
//
// Control codes at the start of the text (the addon's protocol): {sp:N} speaker; {trim} drop the model's ~0.2 s of
// leading silence from the first sentence (the start of a line); {pre} prefetch: synthesise the text's sentences in
// the background into a cache and return at once with no audio. WoW renders a whole utterance before it plays any of
// it, so a line's later pieces are only quick if their audio is already cached when WoW asks for them.
// {nocomp} (2026-12-03): no compressor on this line (the addon's "Compress voices" setting off); the soft limiter stays.
// {fx:<effect> [a] [b] [c]} (2026-12-10): this line's post-effect in place of the speaker's own (fx.txt), with fx.txt's names and
// amounts ("{fx:ghost 0.5}"); {fx:none} reads it dry. The addon gives one NPC an effect (a spirit) without a voice of its own.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sapi.h>
#include <sapiddk.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <set>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "st2core.h"
#include "st2resample.h"
#include "st2play.h"
#include "st2fx.h"

// {6B0E7E21-5C3F-4D8A-9F0B-2A4C1E9D7B31}
static const CLSID CLSID_St2Engine = {0x6b0e7e21, 0x5c3f, 0x4d8a, {0x9f, 0x0b, 0x2a, 0x4c, 0x1e, 0x9d, 0x7b, 0x31}};
static HMODULE g_module = nullptr;
static std::atomic<long> g_objects{0}, g_locks{0};

static std::string ModuleDir() {
  char p[MAX_PATH]; GetModuleFileNameA(g_module, p, MAX_PATH);
  std::string s(p); return s.substr(0, s.find_last_of("\\/"));
}
// Log file: %LOCALAPPDATA%\StyleTTS2 Voices\st2sapi.log (the model cache's folder), else %TEMP%\st2sapi.log.
static void Log(const std::string& msg) {
  // UTF-16 paths: a Windows user name the ANSI code page cannot hold still gets its log beside the model cache.
  wchar_t buf[MAX_PATH]; std::wstring paths[2];
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (n && n < MAX_PATH) { std::wstring d = std::wstring(buf) + L"\\StyleTTS2 Voices"; CreateDirectoryW(d.c_str(), nullptr); paths[0] = d + L"\\st2sapi.log"; }
  n = GetTempPathW(MAX_PATH, buf);
  if (n && n < MAX_PATH) paths[1] = std::wstring(buf) + L"st2sapi.log";
  for (auto& p : paths) {
    if (p.empty()) continue;
    // Once per process: a log over 4 MB becomes st2sapi.log.old (replacing the last one), so it never grows without end.
    static std::once_flag trimmed;
    std::call_once(trimmed, [&p] {
      WIN32_FILE_ATTRIBUTE_DATA fa;
      if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa) && (fa.nFileSizeHigh || fa.nFileSizeLow > 4u << 20))
        MoveFileExW(p.c_str(), (p + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    });
    FILE* f = _wfopen(p.c_str(), L"a");
    if (!f) continue;
    SYSTEMTIME t; GetLocalTime(&t);
    char exe[MAX_PATH]; GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const char* base = strrchr(exe, '\\');
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d [%s %lu] %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
            base ? base + 1 : exe, GetCurrentProcessId(), msg.c_str());
    fclose(f);
    return;
  }
}
static double Secs(std::chrono::steady_clock::time_point a) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
}
static double ProcessMB() { return st2::ProcessWorkingSetMB(); }
static std::string Fmt(const char* f, ...) {
  char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); return b;
}
// One log line per model unloaded since the last call, with the process memory after it.
static void LogEvictions() {
  for (const auto& e : st2::TakeEvictions())
    Log(Fmt("model %s unloaded, process memory %.0f MB (private %.0f MB), %d loaded, %d in memory", e.c_str(), ProcessMB(),
            st2::ProcessPrivateMB(), st2::LoadedModelCount(), st2::AliveModelCount()));
}
// Idle unloading: one detached thread for the process, every 30 s (the DLL is never unloaded: DllCanUnloadNow).
static void StartTrimThread() {
  static std::once_flag once;
  std::call_once(once, [] {
    std::thread([] {
      for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(30));
        st2::TrimModelCache();
        LogEvictions();
      }
    }).detach();
  });
}
// MaxModels "auto" (2026-11-28): a tenth of physical RAM divided by the model's estimated loaded size, at least 2.
static int AutoMaxModels(const std::string& modelPath, double* ramGB) {
  MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms);
  double ramMB = GlobalMemoryStatusEx(&ms) ? ms.ullTotalPhys / 1048576.0 : 8192.0;
  *ramGB = ramMB / 1024.0;
  double fileMB = 0;
  WIN32_FILE_ATTRIBUTE_DATA fa;
  if (GetFileAttributesExA(modelPath.c_str(), GetFileExInfoStandard, &fa))
    fileMB = ((unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow) / 1048576.0;
  double perModelMB = std::max(200.0, 1.25 * fileMB);
  return std::max(2, std::min(1000, (int)(ramMB / 10.0 / perModelMB)));
}
// Physical cores - 2 (WoW keeps its own main and render threads busy), clamped to 2..8 (more gained little in tests).
// 2026-12-05: with 4 cores or fewer that left 2 threads, too few on a slow CPU (a Steam Deck, 4 cores / 8 threads, made a
// sentence in half the time with 4 as with 2, idle and beside 4 busy threads; 3 and 6 were slower than 4). So up to 4 cores:
// one thread per core when each core runs two threads (the game keeps the cores' other halves), else all cores but one.
static int AutoThreadsFor(int cores, int logical) {
  if (cores <= 0) cores = 4;
  if (cores <= 4) return std::max(2, logical > cores ? cores : cores - 1);
  return std::max(2, std::min(8, cores - 2));
}
static int AutoThreads() {
  DWORD len = 0;
  GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
  std::vector<char> buf(len);
  int cores = 0, logical = 0;
  if (len && GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf.data(), &len))
    for (DWORD off = 0; off < len; cores++) {
      auto* info = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf.data() + off);
      for (WORD g = 0; g < info->Processor.GroupCount; g++)
        for (KAFFINITY m = info->Processor.GroupMask[g].Mask; m; m &= m - 1) logical++;
      off += info->Size;
    }
  return AutoThreadsFor(cores, logical);
}
static double NowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static std::string Utf8(const wchar_t* w, size_t n) {
  if (!n) return {};
  int len = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, nullptr, 0, nullptr, nullptr);
  std::string s(len, '\0'); WideCharToMultiByte(CP_UTF8, 0, w, (int)n, &s[0], len, nullptr, nullptr); return s;
}
static std::string TokenString(ISpObjectToken* tok, const wchar_t* name, const std::string& def) {
  wchar_t* v = nullptr;
  if (FAILED(tok->GetStringValue(name, &v)) || !v) return def;
  std::string s = Utf8(v, wcslen(v)); CoTaskMemFree(v); return s;
}
static DWORD TokenDword(ISpObjectToken* tok, const wchar_t* name, DWORD def) {
  DWORD v; return SUCCEEDED(tok->GetDWORD(name, &v)) ? v : def;
}

// One unit of output, in order: a sentence to synthesise, or silence.
// Up to about -1.4 dBFS a sample passes unchanged; above, it bends smoothly towards full scale instead of clipping, so a
// speaker's loudness gain can lift the rare loud peak without the crackle of a hard clip.
static inline float SoftLimit(float x) {
  const float t = 0.85f, a = std::fabs(x);
  if (a <= t) return x;
  const float y = t + (1.f - t) * std::tanh((a - t) / (1.f - t));
  return x < 0 ? -y : y;
}

// 2026-12-03 (owner in game: 'the voices sound a little quiet in game and maybe need a bit of compression/limiting so they cut
// through better'): every line goes through this before the soft limiter. RMS detector (10 ms), threshold -20 dBFS, ratio 2.5:1,
// 6 dB soft knee, attack 5 ms / release 120 ms on the gain, +7 dB makeup: the voices (gains.txt: ~-16 dBFS active RMS) come out
// ~4-5 dB louder and denser, the peaks held by SoftLimit. One per line (state carries across its chunks). ST2_COMP=0 turns it off.
struct Compressor {
  static constexpr double kThr = -20, kRatio = 2.5, kKnee = 6, kMakeup = 7;
  double ms = 0, gDb = 0, aRms, aAtt, aRel;
  bool on;
  explicit Compressor(double sr) : aRms(1 - std::exp(-1 / (0.010 * sr))), aAtt(1 - std::exp(-1 / (0.005 * sr))),
                                   aRel(1 - std::exp(-1 / (0.120 * sr))) { const char* e = getenv("ST2_COMP"); on = !(e && *e == '0'); }
  void Run(std::vector<float>& x) {
    if (!on) return;
    for (auto& v : x) {
      ms += aRms * ((double)v * v - ms);
      const double lvl = 10 * std::log10(ms + 1e-12), over = lvl - kThr;
      double gr = 0;
      if (over >= kKnee / 2) gr = (1 / kRatio - 1) * over;
      else if (over > -kKnee / 2) { const double o = over + kKnee / 2; gr = (1 / kRatio - 1) * o * o / (2 * kKnee); }
      const double target = gr + kMakeup;
      gDb += (target < gDb ? aAtt : aRel) * (target - gDb);
      v = (float)(v * std::pow(10.0, gDb / 20));
    }
  }
};

// The voice's effect for one piece: knows whether the piece is a shout (ends in '!'), for effects that open up on shouts (aspect).
static st2fx::Fx PieceFx(st2fx::Fx fx, const std::string& text) { fx.shout = st2fx::EndsInBang(text); return fx; }

// The addon's control codes, taken off the front of a request's first spoken text. Only a run of them at the very start
// counts (the addon always sends them there: Queue.lua): a "{stop}" or "{pre}" further in is text like any other, so a
// line that merely contains one (a chat message read by the client's own text to speech) cannot cut the playback, mute
// itself or queue prefetch work.
struct Codes { int speaker = 0; bool any = false, stop = false, prefetch = false, trim = false, noComp = false, hasFx = false; st2fx::Fx fx; };
static Codes TakeCodes(std::string& text) {
  Codes c; size_t i = 0;
  auto lit = [&](const char* s) { size_t n = strlen(s); if (text.compare(i, n, s) != 0) return false; i += n; return true; };
  auto num = [&](const char* s, int* v) {  // s, 1-18 digits, '}'
    size_t n = strlen(s), j = i + n, d = j;
    if (text.compare(i, n, s) != 0) return false;
    while (d < text.size() && d - j < 18 && std::isdigit((unsigned char)text[d])) d++;
    if (d == j || d >= text.size() || text[d] != '}') return false;
    if (v) *v = (int)std::min<long long>(1000000, strtoll(text.c_str() + j, nullptr, 10));
    i = d + 1; return true;
  };
  // "{fx:" effect name (lower-case letters), up to three amounts (digits, '.', '-'), separated by spaces, '}'; at most 64 characters
  auto fx = [&](st2fx::Fx* out) {
    static const char kFx[] = "{fx:"; const size_t n = sizeof kFx - 1;
    if (text.compare(i, n, kFx) != 0) return false;
    const size_t e = text.find('}', i + n);
    if (e == std::string::npos || e - i > 64) return false;
    std::vector<std::string> parts; std::string cur;
    for (size_t j = i + n; j < e; j++) {
      const char ch = text[j];
      if (ch == ' ') { if (!cur.empty()) parts.push_back(cur); cur.clear(); continue; }
      if (!(std::islower((unsigned char)ch) || std::isdigit((unsigned char)ch) || ch == '.' || ch == '-')) return false;
      cur += ch;
    }
    if (!cur.empty()) parts.push_back(cur);
    if (parts.empty() || parts.size() > 4) return false;
    for (char ch : parts[0]) if (!std::islower((unsigned char)ch)) return false;
    double v[3] = {0, 0, 0};
    for (size_t k = 1; k < parts.size(); k++) {
      char* end = nullptr; v[k - 1] = strtod(parts[k].c_str(), &end);
      if (!end || *end || !std::isfinite(v[k - 1])) return false;
    }
    *out = parts[0] == "none" ? st2fx::Fx{} : st2fx::Parse(parts[0], v[0], v[1], v[2]);
    i = e + 1; return true;
  };
  for (;;) {
    size_t at = i;
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) i++;
    if (num("{sp:", &c.speaker)) { c.any = true; continue; }
    if (num("{u:", nullptr)) { c.any = true; continue; }  // the addon's per-request counter: dropped
    if (lit("{stop}")) { c.stop = c.any = true; continue; }
    if (lit("{pre}")) { c.prefetch = c.any = true; continue; }
    if (lit("{trim}")) { c.trim = c.any = true; continue; }
    if (lit("{nocomp}")) { c.noComp = c.any = true; continue; }
    if (fx(&c.fx)) { c.hasFx = c.any = true; continue; }
    i = at; break;
  }
  text.erase(0, i);
  return c;
}
static bool Spoken(const SPVTEXTFRAG* f) {
  return f->State.eAction == SPVA_Speak || f->State.eAction == SPVA_Pronounce || f->State.eAction == SPVA_SpellOut;
}
static constexpr int kMaxSilenceMs = 10000;  // a <silence> tag's most: the addon's pauses are well under a second

struct Piece { std::string text; int speaker = 0; float speed = 1.f; float volume = 1.f; int silenceMs = 0; };

// Synthesise-ahead: a detached worker renders pieces in order while Speak writes the finished ones, so a PC only
// has to keep up with real time; an abort returns at once (the worker drops the rest after its current sentence).
// Prefetch cache: sentences synthesised in the background ({pre} requests), keyed by model|speaker|speed|text. A live
// request takes a cached sentence at once, plays one in progress from the chunks made so far (2026-12-05: it used to wait
// for all of it, seconds on a slow CPU), or takes a queued one over. The worker starts a
// job only when no live request is synthesising (and not within 100 ms of a prefetch request, so the line's first
// piece, sent just after it, gets the CPU first).
struct PrefetchCache {
  struct Job { std::shared_ptr<st2::Engine> eng; std::string key, text, voice; std::vector<float> style; float speed; bool shortStyle; bool whole; };
  // A sentence being made: its chunks so far. holdUntil: the first must not start playing before (steady-clock seconds).
  struct Flight { std::vector<std::vector<float>> chunks; double holdUntil = 0; bool finished = false; };
  std::mutex m; std::condition_variable cv;
  std::deque<Job> queue;
  std::map<std::string, std::shared_ptr<Flight>> flights;  // the running job's
  // When the next prefetched sentence's turn to play is expected (steady-clock seconds): the end of the line's piece before
  // it. The engine plans a sentence's chunks against it: one chunk when it is made in time, else chunks that can be played
  // as they come.
  double due = 0;
  std::map<std::string, std::vector<float>> done;
  std::deque<std::string> order;  // insertion order of done, for the size cap
  std::set<std::string> running;
  int live = 0;
  double notBefore = 0;
  bool started = false;
  static constexpr size_t kMax = 64;
  static constexpr size_t kMaxQueue = 64;  // sentences waiting: more are dropped (they are synthesised when their line comes)
};
static PrefetchCache g_pre;
static std::atomic<double> g_lineEnd{0};  // when the piece spoken last ends (steady-clock seconds): Speak's return + its length
static double NowSec2() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void PrefetchWorker() {
  for (;;) {
    PrefetchCache::Job job;
    auto fl = std::make_shared<PrefetchCache::Flight>();
    double head = 0;
    {
      std::unique_lock<std::mutex> lk(g_pre.m);
      for (;;) {
        if (!g_pre.queue.empty() && g_pre.live == 0 && NowSec2() >= g_pre.notBefore) break;
        g_pre.cv.wait_for(lk, std::chrono::milliseconds(20));
      }
      job = std::move(g_pre.queue.front()); g_pre.queue.pop_front();
      g_pre.running.insert(job.key);
      g_pre.flights[job.key] = fl;
      head = std::max(0.0, g_pre.due - NowSec2());
    }
    std::string err; bool ok = false;
    // Nothing may leave a thread of the caller's process: an uncaught exception would close WoW.
    try {
      ok = job.eng->Synthesize(job.text, job.style, job.speed, [&](const float* x, size_t n, double hold) {
        std::lock_guard<std::mutex> lk(g_pre.m);
        if (fl->chunks.empty()) fl->holdUntil = NowSec2() + hold;
        fl->chunks.emplace_back(x, x + n);
        g_pre.cv.notify_all();
        return true;
      }, &err, job.voice, false, job.shortStyle, !job.whole, head);
    }
    catch (const std::exception& e) { Log(std::string("prefetch: ") + e.what()); }
    catch (...) { Log("prefetch: unknown error"); }
    std::vector<float> pcm;
    std::lock_guard<std::mutex> lk(g_pre.m);
    if (!ok) fl->chunks.clear();  // as before: a failed sentence is cached as nothing
    for (const auto& c : fl->chunks) pcm.insert(pcm.end(), c.begin(), c.end());
    fl->finished = true;
    g_pre.flights.erase(job.key);
    g_pre.running.erase(job.key);
    // The sentence after this one comes when this one has played: from its turn, or from when it could start.
    g_pre.due = std::max(g_pre.due, fl->holdUntil) + pcm.size() / (double)st2::kSampleRate;
    g_pre.done[job.key] = std::move(pcm); g_pre.order.push_back(job.key);
    while (g_pre.order.size() > PrefetchCache::kMax) { g_pre.done.erase(g_pre.order.front()); g_pre.order.pop_front(); }
    g_pre.cv.notify_all();
  }
}

struct Pipeline {
  std::mutex m; std::condition_variable cv;
  std::deque<std::vector<float>> done;
  std::deque<double> holdUntil;  // per chunk in done: steady-clock seconds before which it must not start (0 = none)
  bool finished = false, failed = false; std::atomic<bool> abort{false};
  std::vector<float> endTail;  // an effect voice's tail after the line's last sentence (2026-12-03): direct playback plays it under the next line
};

// 2026-12-01: the rate the engine delivers: the caller's own when it asks for plain 16 bit mono PCM at 8-48 kHz (WoW asks for
// 16 kHz), so SAPI converts nothing (its converter has no anti-alias filter); otherwise the model's 24 kHz.
static int OutRate(const GUID* id, const WAVEFORMATEX* t) {
  if (id && *id == SPDFID_WaveFormatEx && t && t->wFormatTag == WAVE_FORMAT_PCM && t->nChannels == 1 && t->wBitsPerSample == 16 &&
      t->nSamplesPerSec >= 8000 && t->nSamplesPerSec <= 48000) return (int)t->nSamplesPerSec;
  return st2::kSampleRate;
}

// The direct player still playing (st2play.h), process-wide: a new line or a {stop} request cuts it.
static std::mutex g_directM;
static std::weak_ptr<st2::DirectPlayer> g_directLast;
static std::vector<std::weak_ptr<st2::DirectPlayer>> g_directTails;  // earlier lines still ringing out their effect tails (2026-12-03)

class St2Engine : public ISpTTSEngine, public ISpObjectWithToken {
 public:
  St2Engine() { g_objects++; }
  virtual ~St2Engine() { if (token_) token_->Release(); g_objects--; }

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == __uuidof(ISpTTSEngine)) *ppv = static_cast<ISpTTSEngine*>(this);
    else if (riid == __uuidof(ISpObjectWithToken)) *ppv = static_cast<ISpObjectWithToken*>(this);
    else { *ppv = nullptr; return E_NOINTERFACE; }
    AddRef(); return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override { ULONG r = --refs_; if (!r) delete this; return r; }

  // ISpObjectWithToken
  STDMETHODIMP SetObjectToken(ISpObjectToken* tok) override {
    if (!tok) return E_INVALIDARG;
    if (token_) token_->Release();
    token_ = tok; token_->AddRef();
    std::string dir = ModuleDir(), err;
    std::string data = TokenString(tok, L"DataDir", dir), model = TokenString(tok, L"ModelPath", dir + "\\model.onnx");
    styleDir_ = TokenString(tok, L"StyleDir", dir + "\\styles");
    voice_ = TokenString(tok, L"EspeakVoice", "en-us");
    LoadGains(); LoadFx(); LoadLively(); LoadSpeed();
    streaming_ = TokenDword(tok, L"Streaming", 1) != 0;  // 2026-12-01: default on: a model streams when its .front/.gen pair is installed
    direct_ = TokenDword(tok, L"DirectPlayback", 1) != 0;  // default ON (owner 2026-12-01); 0 = through SAPI/WoW
    shoutBlend_ = std::min<DWORD>(100, TokenDword(tok, L"ShoutBlend", 0)) / 100.f;
    shoutStrong_ = std::min<DWORD>(100, TokenDword(tok, L"ShoutStrong", 80)) / 100.f;
    livelyBlend_ = std::min<DWORD>(100, TokenDword(tok, L"LivelyBlend", 50)) / 100.f;
    threads_ = (int)TokenDword(tok, L"Threads", 0);
    if (threads_ <= 0) threads_ = AutoThreads();
    DWORD maxTok = TokenDword(tok, L"MaxModels", 0xFFFFFFFF);
    double ramGB = 0;
    int maxModels = maxTok == 0xFFFFFFFF ? AutoMaxModels(model, &ramGB) : (int)std::min<DWORD>(1000, maxTok);
    std::string maxNote = maxModels == 0 ? std::string("no model limit")
                        : Fmt("max %d models%s", maxModels, ramGB > 0 ? Fmt(" (auto, %.0f GB RAM)", ramGB).c_str() : "");
    DWORD idleMin = std::min<DWORD>(100000, TokenDword(tok, L"IdleMinutes", 15));
    st2::SetModelCachePolicy(maxModels, idleMin * 60.0);
    StartTrimThread();
    modelPath_ = model;
    model_ = model.substr(model.find_last_of("\\/") + 1);
    // Load the model now (the voice is usually created just before its first line), but keep no reference: Speak
    // asks the cache for it each time, so an idle model can be unloaded while this voice object lives on.
    auto t0 = std::chrono::steady_clock::now();
    bool loaded = false;
    std::shared_ptr<st2::Engine> eng;
    if (!st2::InitRuntime(dir, &err) || !st2::InitEspeak(data, &err) ||
        !(eng = st2::GetSharedEngine(modelPath_, threads_, &err, &loadNote_, streaming_, &loaded))) {
      Log("SetObjectToken: " + err); return E_FAIL;
    }
    double dt = Secs(t0);
    Log(Fmt("voice %s ready in %.2fs (%s, %d threads, %s, idle unload %lu min), process memory %.0f MB", model_.c_str(), dt,
            loaded ? ("model loaded: " + loadNote_).c_str() : (std::string("model already loaded, ") + (eng->Streaming() ? "streaming" : "whole sentence")).c_str(),
            threads_, maxNote.c_str(), (unsigned long)idleMin, ProcessMB()));
    eng.reset();
    LogEvictions();  // a load over MaxModels unloaded the least recently used model
    return S_OK;
  }
  STDMETHODIMP GetObjectToken(ISpObjectToken** tok) override {
    if (!tok) return E_POINTER;
    *tok = token_; if (token_) token_->AddRef(); return token_ ? S_OK : S_FALSE;
  }

  // ISpTTSEngine
  STDMETHODIMP GetOutputFormat(const GUID* targetId, const WAVEFORMATEX* target, GUID* fmtId, WAVEFORMATEX** wfx) override {
    if (!fmtId || !wfx) return E_POINTER;
    // 2026-12-01: in game the voice sounds like a lower sample rate (owner's recording: -8..-10 dB at 5-11 kHz and images above
    // 12 kHz that a 24 kHz engine can't make): log the format the caller (WoW's audio output) asks SAPI for, once per format.
    {
      std::string t = !target ? std::string("none") : Fmt("tag %u, %lu Hz, %u bit, %u ch", (unsigned)target->wFormatTag,
          (unsigned long)target->nSamplesPerSec, (unsigned)target->wBitsPerSample, (unsigned)target->nChannels);
      std::string id = !targetId ? "null" : *targetId == SPDFID_WaveFormatEx ? "WaveFormatEx" : *targetId == SPDFID_Text ? "Text" :
          *targetId == GUID_NULL ? "GUID_NULL" : "other";
      static std::mutex fm; static std::set<std::string> seen;
      std::lock_guard<std::mutex> lk(fm);
      if (seen.insert(id + t).second) Log(Fmt("output format asked for: %s, %s -> the engine delivers %d Hz 16 bit mono", id.c_str(), t.c_str(), OutRate(targetId, target)));
    }
    const DWORD outRate = (DWORD)OutRate(targetId, target);
    *fmtId = SPDFID_WaveFormatEx;
    auto* w = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
    if (!w) return E_OUTOFMEMORY;
    w->wFormatTag = WAVE_FORMAT_PCM; w->nChannels = 1; w->nSamplesPerSec = outRate; w->wBitsPerSample = 16;
    w->nBlockAlign = 2; w->nAvgBytesPerSec = outRate * 2; w->cbSize = 0;
    *wfx = w; return S_OK;
  }

  // Nothing may leave a COM method as a C++ exception (out of memory, a regex's limits): it would close the caller, WoW.
  STDMETHODIMP Speak(DWORD, REFGUID, const WAVEFORMATEX* fmt, const SPVTEXTFRAG* frags, ISpTTSEngineSite* site) override {
    if (!site) return E_POINTER;
    try { return SpeakImpl(fmt, frags, site); }
    catch (const std::exception& e) { Log(std::string("Speak: ") + e.what()); }
    catch (...) { Log("Speak: unknown error"); }
    return E_FAIL;
  }
  HRESULT SpeakImpl(const WAVEFORMATEX* fmt, const SPVTEXTFRAG* frags, ISpTTSEngineSite* site) {
    // {stop} (2026-12-01): the addon stopped reading (window closed): WoW's StopSpeakingText can't reach audio the engine
    // plays itself, so the addon follows it with a silent "{stop}" request. Cut the direct playback; say nothing.
    // The codes: at the start of the first spoken text only (TakeCodes).
    const SPVTEXTFRAG* codeFrag = nullptr; std::string codeText; Codes codes;
    for (const SPVTEXTFRAG* f = frags; f && !codeFrag; f = f->pNext)
      if (Spoken(f) && f->pTextStart) { codeFrag = f; codeText = Utf8(f->pTextStart, f->ulTextLen); codes = TakeCodes(codeText); }
    if (codes.stop) {
      std::lock_guard<std::mutex> lk(g_directM);
      if (auto old = g_directLast.lock()) { old->Stop(); Log("stop: direct playback cut"); }
      for (auto& w : g_directTails) if (auto t = w.lock()) t->Stop();
      g_directTails.clear();
      // 2026-12-28: the sentences still waiting to be prefetched were the stopped line's (a book's whole next page, when
      // the book is closed): dropped, not synthesised for nobody. The one being made is finished and kept.
      std::deque<PrefetchCache::Job> dropped;  // freed after unlocking: a job may hold a model's last reference
      { std::lock_guard<std::mutex> pk(g_pre.m); dropped.swap(g_pre.queue); }
      if (!dropped.empty()) Log(Fmt("stop: %zu prefetch sentences dropped", dropped.size()));
      return S_OK;
    }
    // The model first, before parsing: also for the addon's silent "{sp:0}." preload ping, so it reloads an unloaded model.
    auto tStart = std::chrono::steady_clock::now();
    std::shared_ptr<st2::Engine> engine = Eng();
    if (!engine) return E_FAIL;
    long rate = 0; USHORT vol = 100;
    site->GetRate(&rate); site->GetVolume(&vol);
    // Gather pieces: text fragments split into sentences, silences kept in place. The first "{sp:N}" sets the speaker.
    std::vector<Piece> pieces; const int speaker = codes.speaker; const bool prefetch = codes.prefetch, trimCode = codes.trim, noComp = codes.noComp;
    for (const SPVTEXTFRAG* f = frags; f; f = f->pNext) {
      float speed = (float)std::pow(3.0, std::max(-10L, std::min(10L, rate + f->State.RateAdj)) / 10.0);
      speed = std::max(0.5f, std::min(2.5f, speed));
      float volume = vol / 100.f * f->State.Volume / 100.f;
      if (f->State.eAction == SPVA_Silence) { Piece p; p.silenceMs = (int)std::min<ULONG>(kMaxSilenceMs, f->State.SilenceMSecs); pieces.push_back(p); continue; }
      if (!Spoken(f)) continue;
      std::string text = f == codeFrag ? codeText : Utf8(f->pTextStart, f->ulTextLen);
      for (auto& s : st2::SplitSentences(text)) { Piece p; p.text = s; p.speed = speed; p.volume = volume; pieces.push_back(p); }
    }
    // 2026-12-11 the voice's own reading speed (speed.txt) on top of the rate's.
    const float voiceSpeed = SpeedFor(speaker);
    for (auto& p : pieces) { p.speaker = speaker; p.speed = std::max(0.5f, std::min(2.5f, p.speed * voiceSpeed)); }
    std::vector<float> calm, shout, shortSt, lively; std::string err;
    if (!LoadSpeakerStyles(speaker, &calm, &shout, &shortSt, &lively, &err)) { Log("Speak: " + err); return E_FAIL; }
    // 2026-12-05 lively blend: the speaker's lively style mixed into its calm one (LivelyBlend, lively.txt per voice).
    if (const float lw = LivelyFor(speaker); lw > 0 && lively.size() == calm.size())
      for (size_t i = 0; i < calm.size(); i++) calm[i] = (1 - lw) * calm[i] + lw * lively[i];
    // The speaker's loudness gain (gains.txt) rides on each piece's volume: cached audio is stored without it.
    const float gain = GainFor(speaker);
    for (auto& p : pieces) p.volume *= gain;
    const st2fx::Fx fx = codes.hasFx ? codes.fx : FxFor(speaker);  // 2026-12-03 per-voice post-effect (fx.txt); 2026-12-10 or the line's {fx:}

    // 2026-11-30: a lone short sentence on a short-line-trained model gets the speaker's short style (<N>_short.bin).
    auto useShort = [&](const Piece& p) { return !shortSt.empty() && engine->Interj() && st2::LoneShort(p.text); };
    auto styleFor = [&](const Piece& p) {
      if (useShort(p)) return shortSt;
      std::vector<float> st = calm;
      // 2026-12-05 graded: ShoutBlend for an exclaimed sentence, ShoutStrong for a clear shout (st2::ShoutShare).
      const float w = shout.empty() ? 0.f : st2::ShoutShare(p.text, shoutBlend_, shoutStrong_);
      if (w > 0)
        for (int i = 0; i < st2::kStyleDim; i++) st[i] = (1 - w) * calm[i] + w * shout[i];
      return st;
    };
    // The style folder is part of the key (2026-12-01): a model's male and female voices share it and both have a speaker N,
    // so Tyrande's prefetched sentence was played as Malfurion's (night elf female/male sp:4, same quest line).
    auto keyFor = [&](const Piece& p) { return model_ + "|" + styleDir_ + "|" + std::to_string(speaker) + "|" + std::to_string((int)(p.speed * 100)) + "|" + p.text; };
    if (prefetch) {
      std::lock_guard<std::mutex> lk(g_pre.m);
      if (!g_pre.started) { std::thread(PrefetchWorker).detach(); g_pre.started = true; }
      int n = 0;
      for (const auto& p : pieces) {
        if (p.silenceMs || p.text.empty()) continue;
        std::string k = keyFor(p);
        if (g_pre.done.count(k) || g_pre.running.count(k)) continue;
        bool queued = false;
        for (const auto& j : g_pre.queue) if (j.key == k) { queued = true; break; }
        if (queued) continue;
        if (g_pre.queue.size() >= PrefetchCache::kMaxQueue) break;
        g_pre.queue.push_back({engine, k, p.text, voice_, styleFor(p), p.speed, useShort(p), fx.Any()}); n++;
      }
      g_pre.notBefore = NowSec2() + 0.1;
      // These follow the piece that plays now: their turn comes when it ends (g_lineEnd; now, when that is not known).
      if (n) g_pre.due = std::max(g_lineEnd.load(), NowSec2());
      g_pre.cv.notify_all();
      Log(Fmt("prefetch %s sp:%d: %d sentences queued", model_.c_str(), speaker, n));
      return S_OK;
    }
    std::vector<std::string> keys; std::vector<std::vector<float>> styles; std::vector<char> shorts;
    for (const auto& p : pieces) { keys.push_back(keyFor(p)); styles.push_back(styleFor(p)); shorts.push_back(useShort(p)); }

    size_t chars = 0; for (auto& p : pieces) chars += p.text.size();
    auto pl = std::make_shared<Pipeline>();
    std::string voice = voice_;
    {
      std::lock_guard<std::mutex> lk(g_pre.m); g_pre.live++;  // the prefetch worker waits while a line is synthesising
    }
    // If Speak leaves by an exception from here on: the worker stops and the direct player is cut.
    std::shared_ptr<st2::DirectPlayer> dp;
    struct OnThrow {
      std::shared_ptr<Pipeline> pl; std::shared_ptr<st2::DirectPlayer>* dp; int n = std::uncaught_exceptions();
      ~OnThrow() { if (std::uncaught_exceptions() > n) { pl->abort = true; if (*dp) (*dp)->Stop(); } }
    } onThrow{pl, &dp};
    try {
    std::thread([pl, pieces, engine, voice, keys, styles, shorts, trimCode, fx]() {
      bool first = true;
      st2fx::FxTail tail;  // an effect voice's reverb / echo tail, mixed into the next piece
      try {
      for (size_t pi = 0; pi < pieces.size(); pi++) {
        const auto& p = pieces[pi];
        if (pl->abort) break;
        std::string e;
        auto push = [&pl](std::vector<float>&& pcm, double holdUntil = 0) {
          std::lock_guard<std::mutex> lk(pl->m); pl->done.push_back(std::move(pcm)); pl->holdUntil.push_back(holdUntil); pl->cv.notify_all();
        };
        if (p.silenceMs) { push(tail.Process({}, std::vector<float>((size_t)st2::kSampleRate * p.silenceMs / 1000, 0.f), st2::kSampleRate)); continue; }
        bool trim = first && trimCode;  // {trim}: the line's first sentence; its leading silence is pure waiting
        // Prefetched? Take it, wait for it if it is being made, or take a queued job over.
        // 2026-12-28: also for the line's first sentence ({trim}): a book's next page is prefetched whole while the page
        // before it is read, and its first sentence used to be made a second time (0.4 s on a PC at each page). Cached
        // audio has the model's leading silence, so that is cut here (st2::TrimLead).
        std::vector<float> cached; bool have = false;
        std::shared_ptr<PrefetchCache::Flight> fl;  // the sentence is being prefetched right now
        {
          PrefetchCache::Job taken;  // declared before the lock: if it held a model's last reference, the model is freed after unlocking
          std::unique_lock<std::mutex> lk(g_pre.m);
          auto f = g_pre.flights.find(keys[pi]);
          if (f != g_pre.flights.end()) fl = f->second;
          auto it = g_pre.done.find(keys[pi]);
          if (it != g_pre.done.end()) { cached = it->second; have = true; }
          for (auto q = g_pre.queue.begin(); q != g_pre.queue.end(); ++q) if (q->key == keys[pi]) { taken = std::move(*q); g_pre.queue.erase(q); break; }
        }
        if (fl) {
          // Its chunks as they come (an effect voice: all of it first, then the effect), the first not before its hold.
          // {trim}: nothing until the first sound. The hold was planned with the leading silence played, so the first
          // sound comes no sooner than it would have with it: the later chunks are then ready in time as planned.
          std::vector<float> all; bool lead = trim, firstOut = true; size_t cut = 0;
          for (size_t taken = 0;;) {
            std::vector<float> c; double until = 0;
            {
              std::unique_lock<std::mutex> lk(g_pre.m);
              while (fl->chunks.size() <= taken && !fl->finished && !pl->abort) g_pre.cv.wait_for(lk, std::chrono::milliseconds(10));
              if (fl->chunks.size() <= taken) break;  // all taken, or stopped
              c = fl->chunks[taken]; until = fl->holdUntil; taken++;
            }
            if (fx.Any()) { all.insert(all.end(), c.begin(), c.end()); continue; }
            if (lead) {
              const size_t s = st2::TrimLead(&c);
              if (s == std::string::npos) { cut += c.size(); continue; }  // silence so far
              cut += s; lead = false;
            }
            until = firstOut ? until + cut / (double)st2::kSampleRate : 0; firstOut = false;
            for (auto& v : c) v *= p.volume;
            push(std::move(c), until);
          }
          if (fx.Any()) {
            if (trim) st2::TrimLead(&all);
            for (auto& v : all) v *= p.volume;
            push(tail.Process(PieceFx(fx, p.text), all, st2::kSampleRate));
          }
          first = false;
          continue;
        }
        if (have) {
          if (trim) st2::TrimLead(&cached);
          for (auto& v : cached) v *= p.volume;
          push(fx.Any() ? tail.Process(PieceFx(fx, p.text), cached, st2::kSampleRate) : std::move(cached));
          first = false;
          continue;
        }
        std::vector<float> whole;  // effect voices: the whole sentence first, then the effect
        bool ok = engine->Synthesize(p.text, styles[pi], p.speed, [&](const float* x, size_t n, double hold) {
          std::vector<float> c(x, x + n);
          for (auto& v : c) v *= p.volume;
          if (fx.Any()) { whole.insert(whole.end(), c.begin(), c.end()); return !pl->abort.load(); }
          push(std::move(c), hold > 0 && first ? NowSec() + hold : 0);
          first = false;
          return !pl->abort.load();
        }, &e, voice, trim, shorts[pi] != 0, !fx.Any());
        if (!ok) { Log("Synthesize: " + e); std::lock_guard<std::mutex> lk(pl->m); pl->failed = true; break; }
        if (fx.Any()) { push(tail.Process(PieceFx(fx, p.text), whole, st2::kSampleRate)); first = false; }
      }
      { auto t = tail.Flush(); if (!t.empty() && !pl->abort) { std::lock_guard<std::mutex> lk(pl->m); pl->endTail = std::move(t); } }
      // Nothing may leave this thread: an uncaught exception would close WoW. The line ends where it failed.
      } catch (const std::exception& ex) { Log(std::string("synthesis thread: ") + ex.what()); std::lock_guard<std::mutex> lk(pl->m); pl->failed = true; }
      catch (...) { Log("synthesis thread: unknown error"); std::lock_guard<std::mutex> lk(pl->m); pl->failed = true; }
      { std::lock_guard<std::mutex> lk(g_pre.m); g_pre.live--; g_pre.cv.notify_all(); }
      std::lock_guard<std::mutex> lk(pl->m); pl->finished = true; pl->cv.notify_all();
    }).detach();
    } catch (...) {  // the thread never started: it will not give the prefetch worker its turn back
      std::lock_guard<std::mutex> lk(g_pre.m); g_pre.live--; g_pre.cv.notify_all();
      throw;
    }

    // The format SAPI agreed (GetOutputFormat): 16 bit mono at the caller's rate; other rates go through st2::Resampler.
    const int outRate = (fmt && fmt->wFormatTag == WAVE_FORMAT_PCM && fmt->nChannels == 1 && fmt->wBitsPerSample == 16 &&
                         fmt->nSamplesPerSec >= 8000 && fmt->nSamplesPerSec <= 48000) ? (int)fmt->nSamplesPerSec : st2::kSampleRate;
    st2::Resampler rs(st2::kSampleRate, outRate);
    std::vector<int16_t> buf; std::vector<float> res;
    // 2026-12-01 direct playback (token DirectPlayback=1, WoW only): the engine plays the 24 kHz audio itself and the caller gets
    // silence of the same length. ST2_DIRECT=1/0 (environment) forces it on/off in any process; ST2_DIRECT_MUTE=1 plays zeros (tests).
    if (DirectWanted() && chars > 1) {  // not for the addon's silent "{sp:0}." preload ping
      std::lock_guard<std::mutex> lk(g_directM);
      // A new line cuts the one still playing, unless only its effect tail is left: that rings out under this line (2026-12-03).
      if (auto old = g_directLast.lock()) {
        if (old->OnlyTailLeft((size_t)(st2::kSampleRate * 0.4))) g_directTails.push_back(old); else old->Stop();
      }
      g_directTails.erase(std::remove_if(g_directTails.begin(), g_directTails.end(), [](const std::weak_ptr<st2::DirectPlayer>& w) { return w.expired(); }), g_directTails.end());
      const char* mu = getenv("ST2_DIRECT_MUTE");
      dp = st2::DirectPlayer::Start(st2::kSampleRate, mu && *mu == '1');
      if (!dp->ok()) { static std::atomic<bool> told{false}; if (!told.exchange(true)) Log("direct playback unavailable (" + dp->err() + "): normal path"); dp.reset(); }
      else g_directLast = dp;
    }
    size_t inTotal = 0, silenceOut = 0; std::vector<float> zeros;
    auto write = [&](const std::vector<float>& x) {  // false: aborted or the site refused
      buf.resize(x.size());
      for (size_t i = 0; i < x.size(); i++) buf[i] = (int16_t)(SoftLimit(x[i]) * 32767.f);
      // Write in ~100 ms chunks so an abort is noticed quickly.
      for (size_t off = 0; off < buf.size(); off += outRate / 10) {
        if (site->GetActions() & SPVES_ABORT) return false;
        ULONG n = (ULONG)std::min<size_t>(outRate / 10, buf.size() - off) * 2, written = 0;
        if (FAILED(site->Write(buf.data() + off, n, &written))) return false;
      }
      return true;
    };
    double firstAudio = -1; size_t samples = 0; bool aborted = false;
    Compressor comp(st2::kSampleRate); if (noComp) comp.on = false;
    auto logLine = [&]() {
      Log(Fmt("line %s sp:%d %zu chars: first speech %.2fs, done %.2fs for %.1fs audio%s%s", model_.c_str(), speaker, chars,
              firstAudio, Secs(tStart), samples / (double)st2::kSampleRate, aborted ? " (stopped early)" : "",
              dp ? Fmt(" (direct playback, 24 kHz; SAPI volume %u; %.1fs left to play)", (unsigned)vol, silenceOut / (double)outRate).c_str() : ""));
    };
    for (;;) {
      std::vector<float> pcm;
      {
        std::unique_lock<std::mutex> lk(pl->m);
        while (pl->done.empty() && !pl->finished) {
          pl->cv.wait_for(lk, std::chrono::milliseconds(50));
          if (site->GetActions() & SPVES_ABORT) { pl->abort = true; aborted = true; logLine(); return S_OK; }
        }
        if (pl->done.empty()) break;
        pcm = std::move(pl->done.front()); pl->done.pop_front();
        double until = pl->holdUntil.front(); pl->holdUntil.pop_front();
        while (NowSec() < until && !pl->finished) {  // anti-gap hold before the first sentence (see st2::ChunkFn)
          pl->cv.wait_for(lk, std::chrono::milliseconds(10));
          if (site->GetActions() & SPVES_ABORT) { pl->abort = true; aborted = true; logLine(); return S_OK; }
        }
      }
      // first speech, not a SAPI <silence> piece (all zeros; the addon starts each line with a 0 ms one)
      if (firstAudio < 0 && std::any_of(pcm.begin(), pcm.end(), [](float x) { return x != 0.f; })) firstAudio = Secs(tStart);
      samples += pcm.size();
      comp.Run(pcm);
      if (dp) {
        std::vector<int16_t> d(pcm.size());
        for (size_t i = 0; i < pcm.size(); i++) d[i] = (int16_t)(SoftLimit(pcm[i]) * 32767.f);
        dp->Push(d.data(), d.size());
        inTotal += pcm.size();
        // The caller's silence is written at the end (below), as long as the speech still has to play by then.
        if (site->GetActions() & SPVES_ABORT) { dp->Stop(); pl->abort = true; aborted = true; logLine(); return S_OK; }
        continue;
      }
      res.clear(); rs.Push(pcm.data(), pcm.size(), &res);
      if (!write(res)) { pl->abort = true; aborted = (site->GetActions() & SPVES_ABORT) != 0; if (aborted) logLine(); return S_OK; }
    }
    // The effect tail after the last sentence (2026-12-03). Direct playback: the player plays it, but the caller's silent stream
    // ends with the speech, so the next line starts on time and this tail rings under it. Normal path: it has to be in the stream,
    // so it is cut to 0.5 s (a whole ghost tail held the next sentence back ~2 s).
    std::vector<float> endTail; { std::lock_guard<std::mutex> lk(pl->m); endTail.swap(pl->endTail); }
    comp.Run(endTail);
    if (dp) {
      // 2026-12-05: the caller plays its silent stream from now, when the whole request is made, but the speech has been playing
      // since its first chunk. The stream used to be as long as the speech, so the client reported the piece finished that much
      // after its last word: nothing on a fast PC, seconds of dead air before the next sentence on a slow one (a Steam Deck made
      // a 6 s sentence in 5 s: 4 s of it). So: as long as what is still to play (queued here + what the device holds, ~120 ms)
      // and a little more, since the next request cuts a line that is still speaking; never longer than the speech.
      const size_t left = std::min(inTotal, dp->Queued() + (size_t)(st2::kSampleRate * 0.17));
      zeros.assign((size_t)((unsigned long long)left * outRate / st2::kSampleRate), 0.f); silenceOut = zeros.size();
      if (!write(zeros)) { dp->Stop(); pl->abort = true; aborted = (site->GetActions() & SPVES_ABORT) != 0; if (aborted) logLine(); return S_OK; }
      dp->MarkMainEnd();
      if (!endTail.empty()) {
        std::vector<int16_t> d(endTail.size());
        for (size_t i = 0; i < endTail.size(); i++) d[i] = (int16_t)(SoftLimit(endTail[i]) * 32767.f);
        dp->Push(d.data(), d.size());
      }
    } else if (!endTail.empty()) {
      st2fx::CapTail(endTail, (size_t)(st2::kSampleRate * 0.5));
      res.clear(); rs.Push(endTail.data(), endTail.size(), &res);
      if (!res.empty()) write(res);
      samples += endTail.size();
    }
    res.clear(); if (!dp) rs.Flush(&res);
    if (!res.empty()) write(res);
    if (dp) dp->Finish();  // the player plays the rest on its own thread; the caller's silent stream runs as long as the speech
    // the caller starts playing its stream now: the real speech, or the silence written for what is left of it
    if (chars > 1) g_lineEnd = NowSec() + (dp ? silenceOut / (double)outRate : samples / (double)st2::kSampleRate);
    logLine();
    return S_OK;
  }

 private:
  // This voice's model from the shared cache (a map lookup; reloads it when it was unloaded). Callers keep the returned
  // shared_ptr for as long as they use the engine, so an unload never frees a model mid-line.
  std::shared_ptr<st2::Engine> Eng() {
    if (modelPath_.empty()) return nullptr;
    auto t0 = std::chrono::steady_clock::now();
    bool loaded = false;
    std::string err, note;
    auto e = st2::GetSharedEngine(modelPath_, threads_, &err, &note, streaming_, &loaded);
    if (!e) { Log("Speak: cannot load model " + model_ + ": " + err); return nullptr; }
    if (loaded) {
      Log(Fmt("model %s reloaded in %.2fs (%s), process memory %.0f MB (private %.0f MB), %d loaded", model_.c_str(), Secs(t0),
              note.c_str(), ProcessMB(), st2::ProcessPrivateMB(), st2::LoadedModelCount()));
      LogEvictions();
    }
    return e;
  }
  // gains.txt in the style folder: "<speaker> <dB>" per line ('#' starts a comment), clamped to -12..+18 dB.
  void LoadGains() {
    gains_.clear();
    FILE* f = nullptr;
    if (fopen_s(&f, (styleDir_ + "\\gains.txt").c_str(), "r") != 0 || !f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
      int sp; float db;
      if (line[0] != '#' && sscanf_s(line, "%d %f", &sp, &db) == 2 && sp >= 0)
        gains_[sp] = std::pow(10.f, std::max(-12.f, std::min(18.f, db)) / 20.f);
    }
    fclose(f);
    Log(Fmt("gains: %zu speakers in %s\\gains.txt", gains_.size(), styleDir_.c_str()));
  }
  // fx.txt in the style folder (2026-12-03): "<speaker> <effect> [a] [b]" per line ('#' starts a comment), see st2fx.h.
  void LoadFx() {
    fx_.clear();
    FILE* f = nullptr;
    if (fopen_s(&f, (styleDir_ + "\\fx.txt").c_str(), "r") != 0 || !f) return;
    char line[160];
    while (fgets(line, sizeof line, f)) {
      int sp; char kind[32] = {0}; double a = 0, b = 0, c3 = 0;
      if (line[0] != '#' && sscanf_s(line, "%d %31s %lf %lf %lf", &sp, kind, (unsigned)sizeof kind, &a, &b, &c3) >= 2 && sp >= 0) fx_[sp] = st2fx::Parse(kind, a, b, c3);
    }
    fclose(f);
    Log(Fmt("fx: %zu speakers in %s\\fx.txt", fx_.size(), styleDir_.c_str()));
  }
  // lively.txt in the style folder (2026-12-05): "<speaker> <0-100>" per line ('#' starts a comment), the voice's own LivelyBlend.
  void LoadLively() {
    lively_.clear();
    FILE* f = nullptr;
    if (fopen_s(&f, (styleDir_ + "\\lively.txt").c_str(), "r") != 0 || !f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
      int sp, pct;
      if (line[0] != '#' && sscanf_s(line, "%d %d", &sp, &pct) == 2 && sp >= 0) lively_[sp] = std::max(0, std::min(100, pct)) / 100.f;
    }
    fclose(f);
    Log(Fmt("lively: %zu voice overrides in %s\\lively.txt", lively_.size(), styleDir_.c_str()));
  }
  // speed.txt in the style folder (2026-12-11): "<speaker> <factor>" per line ('#' starts a comment), the voice's own reading speed.
  void LoadSpeed() {
    speed_.clear();
    FILE* f = nullptr;
    if (fopen_s(&f, (styleDir_ + "\\speed.txt").c_str(), "r") != 0 || !f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
      int sp; double k = 1;
      if (line[0] != '#' && sscanf_s(line, "%d %lf", &sp, &k) == 2 && sp >= 0 && k > 0) speed_[sp] = (float)std::max(0.5, std::min(2.0, k));
    }
    fclose(f);
    Log(Fmt("speed: %zu voices in %s\\speed.txt", speed_.size(), styleDir_.c_str()));
  }
  float SpeedFor(int speaker) const { auto it = speed_.find(speaker); return it == speed_.end() ? 1.f : it->second; }
  float LivelyFor(int speaker) const { auto it = lively_.find(speaker); return it == lively_.end() ? livelyBlend_ : it->second; }
  st2fx::Fx FxFor(int speaker) const { auto it = fx_.find(speaker); return it == fx_.end() ? st2fx::Fx{} : it->second; }
  float GainFor(int speaker) const { auto it = gains_.find(speaker); return it == gains_.end() ? 1.f : it->second; }
  bool LoadSpeakerStyles(int speaker, std::vector<float>* calm, std::vector<float>* shout, std::vector<float>* shortSt, std::vector<float>* lively,
                         std::string* err) {
    std::string base = styleDir_ + "\\" + std::to_string(speaker);
    if (!st2::LoadStyle(base + "_calm.bin", calm, err)) {
      if (speaker == 0 || !st2::LoadStyle(styleDir_ + "\\0_calm.bin", calm, err)) return false;  // unknown speaker: 0
      base = styleDir_ + "\\0";
    }
    std::string e2;
    if (!st2::LoadStyle(base + "_shout.bin", shout, &e2)) shout->clear();
    if (!st2::LoadStyle(base + "_short.bin", shortSt, &e2)) shortSt->clear();  // 2026-11-30, optional
    if (!st2::LoadStyle(base + "_lively.bin", lively, &e2)) lively->clear();  // 2026-12-05, optional
    return true;
  }
  std::atomic<ULONG> refs_{1};
  ISpObjectToken* token_ = nullptr;
  std::string modelPath_, styleDir_, voice_ = "en-us", model_, loadNote_;
  std::map<int, float> gains_;  // speaker -> linear gain (gains.txt)
  std::map<int, st2fx::Fx> fx_;  // speaker -> post-effect (fx.txt)
  std::map<int, float> lively_;  // speaker -> its own LivelyBlend (lively.txt)
  std::map<int, float> speed_;  // speaker -> its own reading speed (speed.txt)
  int threads_ = 0;
  bool streaming_ = false;
  bool direct_ = false;  // token DirectPlayback
  // Direct playback for this call: ST2_DIRECT=1/0 forces it; else the token, and only in WoW (a file render must stay in SAPI).
  bool DirectWanted() const {
    const char* e = getenv("ST2_DIRECT");
    if (e && *e) return *e == '1';
    if (!direct_) return false;
    char exe[MAX_PATH]; GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const char* b = strrchr(exe, '\\'); b = b ? b + 1 : exe;
    return _strnicmp(b, "wow", 3) == 0;
  }
  float shoutBlend_ = 0.f, shoutStrong_ = 0.8f, livelyBlend_ = 0.5f;
};

class Factory : public IClassFactory {
 public:
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (riid == IID_IUnknown || riid == IID_IClassFactory) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
    if (outer) return CLASS_E_NOAGGREGATION;
    auto* e = new (std::nothrow) St2Engine();
    if (!e) return E_OUTOFMEMORY;
    HRESULT hr = e->QueryInterface(riid, ppv); e->Release(); return hr;
  }
  STDMETHODIMP LockServer(BOOL lock) override { lock ? g_locks++ : g_locks--; return S_OK; }
};
static Factory g_factory;

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) { g_module = h; DisableThreadLibraryCalls(h); }
  return TRUE;
}
STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
  if (clsid != CLSID_St2Engine) return CLASS_E_CLASSNOTAVAILABLE;
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) Log("engine DLL loaded, creating voice");
  return g_factory.QueryInterface(riid, ppv);
}
// Never unload the DLL: the model cache, the detached synthesis/prefetch/trim threads live for the process (models
// themselves are unloaded by the cache: MaxModels, IdleMinutes).
STDAPI DllCanUnloadNow() { return S_FALSE; }
// 2026-12-13: rundll32.exe "<install>\st2sapi.dll",ConvertModel <model.onnx>  writes <model>.ort beside it (st2core
// SaveOrtModel: this engine's onnxruntime and custom ops), which the engine then loads without a per-user cache. The setup
// (and install.ps1) run it for every model after installing: an .ort file only fits the onnxruntime that wrote it, so it is
// made where the engine is installed, not downloaded. Written to <model>.ort.tmp first, then moved over <model>.ort, so a
// stopped conversion leaves no half file. Exit code (ExitProcess: rundll32 has none of its own): 0 = made, 1 = failed;
// either way one line in the engine log.
extern "C" void CALLBACK ConvertModelW(HWND, HINSTANCE, LPWSTR cmdLine, int) {
  std::wstring w = cmdLine ? cmdLine : L"";
  while (!w.empty() && (w.back() == L' ' || w.back() == L'\t' || w.back() == L'"')) w.pop_back();
  size_t b = w.find_first_not_of(L" \t\"");
  w = b == std::wstring::npos ? L"" : w.substr(b);
  const std::string onnx = Utf8(w.c_str(), (ULONG)w.size());
  std::string err;
  bool ok = false;
  auto t0 = std::chrono::steady_clock::now();
  if (onnx.size() <= 5 || _stricmp(onnx.c_str() + onnx.size() - 5, ".onnx") != 0) err = "not an .onnx file";
  else if (st2::InitRuntime(ModuleDir(), &err)) {
    const std::string ort = onnx.substr(0, onnx.size() - 5) + ".ort", tmp = ort + ".tmp";
    const std::wstring wt = std::wstring(w.begin(), w.end() - 5) + L".ort.tmp", wo = std::wstring(w.begin(), w.end() - 5) + L".ort";
    ok = st2::SaveOrtModel(onnx, tmp, &err);
    if (ok && !MoveFileExW(wt.c_str(), wo.c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; err = Fmt("cannot rename %s (error %lu)", tmp.c_str(), GetLastError()); }
    if (!ok) DeleteFileW(wt.c_str());
  }
  Log(ok ? Fmt("converted %s to .ort in %.2fs", onnx.c_str(), Secs(t0)) : "ConvertModel " + onnx + ": " + err);
  ExitProcess(ok ? 0 : 1);
}
// Registration (COM class + voice tokens) is done by install.ps1, not regsvr32.
STDAPI DllRegisterServer() { return S_OK; }
STDAPI DllUnregisterServer() { return S_OK; }
