#include "st2core.h"

#ifdef _WIN32
// onnxruntime is loaded by full path from the engine's folder (InitRuntime), never by name: Windows ships its own
// older onnxruntime.dll in System32, and WoW's process must not pick that one up.
#define ORT_API_MANUAL_INIT
#endif
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <unordered_map>

#ifdef _WIN32
#include <windows.h>
#endif

// ---- minimal espeak-ng C API (speak_lib.h), loaded dynamically so the engine can locate libespeak-ng next to it ----
extern "C" {
typedef int (*espeak_Initialize_t)(int output, int buflength, const char* path, int options);
typedef int (*espeak_SetVoiceByName_t)(const char* name);
typedef const char* (*espeak_TextToPhonemes_t)(const void** textptr, int textmode, int phonememode);
}
#ifdef _WIN32
#define LIBHANDLE HMODULE
static LIBHANDLE OpenLib(const std::string& dir) {
  std::string p = dir + "\\libespeak-ng.dll";
  return LoadLibraryExA(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
}
static void* Sym(LIBHANDLE h, const char* n) { return (void*)GetProcAddress(h, n); }
#else
#include <dlfcn.h>
#define LIBHANDLE void*
static LIBHANDLE OpenLib(const std::string& dir) {
  std::string p = dir + "/libespeak-ng.so.1";
  void* h = dlopen(p.c_str(), RTLD_NOW);
  if (!h) h = dlopen((dir + "/libespeak-ng.so").c_str(), RTLD_NOW);
  return h;
}
static void* Sym(LIBHANDLE h, const char* n) { return dlsym(h, n); }
#endif

namespace st2 {

bool InitRuntime(const std::string& dir, std::string* err) {
#ifdef _WIN32
  static std::mutex m; static bool done = false;
  std::lock_guard<std::mutex> lk(m);
  if (done) return true;
  std::string p = dir + "\\st2_onnxruntime.dll";
  HMODULE h = LoadLibraryExA(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!h) { *err = "cannot load " + p; return false; }
  typedef const OrtApiBase*(ORT_API_CALL * GetApiBase_t)();
  auto gab = (GetApiBase_t)GetProcAddress(h, "OrtGetApiBase");
  if (!gab) { *err = "OrtGetApiBase missing in " + p; return false; }
  const OrtApi* api = gab()->GetApi(ORT_API_VERSION);
  if (!api) { *err = "onnxruntime API version mismatch"; return false; }
  Ort::InitApi(api);
  done = true;
#else
  (void)dir; (void)err;
#endif
  return true;
}

static std::mutex g_espeakMutex;
static espeak_TextToPhonemes_t g_t2p = nullptr;
static espeak_SetVoiceByName_t g_setv = nullptr;
static std::string g_voice;

// Library dir = directory holding libespeak-ng; dataDir = its espeak-ng-data parent directory.
bool InitEspeak(const std::string& dataDir, std::string* err) {
  std::lock_guard<std::mutex> lk(g_espeakMutex);
  if (g_t2p) return true;
  LIBHANDLE h = OpenLib(dataDir);
  if (!h) { *err = "cannot load libespeak-ng from " + dataDir; return false; }
  auto init = (espeak_Initialize_t)Sym(h, "espeak_Initialize");
  auto setv = (espeak_SetVoiceByName_t)Sym(h, "espeak_SetVoiceByName");
  auto t2p = (espeak_TextToPhonemes_t)Sym(h, "espeak_TextToPhonemes");
  if (!init || !setv || !t2p) { *err = "libespeak-ng is missing symbols"; return false; }
  // AUDIO_OUTPUT_SYNCHRONOUS = 0x02; path = directory that CONTAINS espeak-ng-data
  if (init(0x02, 0, dataDir.c_str(), 0) <= 0) { *err = "espeak_Initialize failed (data dir " + dataDir + ")"; return false; }
  if (setv("en-us") != 0) { *err = "espeak voice en-us not found"; return false; }
  g_t2p = t2p; g_setv = setv; g_voice = "en-us";
  return true;
}

// ---- UTF-8 helpers ----
static std::vector<char32_t> Decode(const std::string& s) {
  std::vector<char32_t> out;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    char32_t cp; int n;
    if (c < 0x80) { cp = c; n = 1; }
    else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
    else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
    else { cp = c & 0x07; n = 4; }
    for (int k = 1; k < n && i + k < s.size(); k++) cp = (cp << 6) | (s[i + k] & 0x3F);
    out.push_back(cp); i += n;
  }
  return out;
}
static std::string Encode(const std::vector<char32_t>& v) {
  std::string o;
  for (char32_t c : v) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 0x3F)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
  }
  return o;
}

// phonemizer's default punctuation marks (preserved, then split into their own tokens like word_tokenize does).
static const std::u32string kPunct = U";:,.!?¡¿—…«»“”";

static std::string PhonemizeChunk(const std::string& text) {
  // espeak_TextToPhonemes returns one clause per call; phonemizer joins them with spaces.
  // phonememode 0x02 = IPA (with stress marks, phonemizer's with_stress=True keeps them).
  std::string out;
  const void* p = text.c_str();
  while (p) {
    const char* r = g_t2p(&p, 1 /*espeakCHARS_UTF8*/, 0x02);
    if (r && *r) { if (!out.empty()) out += ' '; out += r; }
  }
  return out;
}

std::string Phonemize(const std::string& utf8Text, const std::string& voice) {
  std::lock_guard<std::mutex> lk(g_espeakMutex);
  if (!g_t2p) return {};
  if (voice != g_voice) { if (g_setv(voice.c_str()) != 0) g_setv("en-us"); g_voice = voice; }  // per-voice accent (en-029, en-gb-scotland...)
  // Quotes: nltk turns " into `` and '' which TextCleaner mostly drops; dropping them up front is equivalent enough.
  std::vector<char32_t> in;
  for (char32_t c : Decode(utf8Text)) {
    if (c == U'"' || c == U'“' || c == U'”' || c == U'«' || c == U'»') continue;
    if (c == U'’' || c == U'‘') c = U'\'';
    if (c == U'\r' || c == U'\n' || c == U'\t') c = U' ';
    in.push_back(c);
  }
  std::vector<char32_t> chunk, res;
  auto flush = [&]() {
    std::string t = Encode(chunk); chunk.clear();
    if (t.find_first_not_of(' ') == std::string::npos) return;
    for (char32_t c : Decode(PhonemizeChunk(t))) res.push_back(c);
  };
  for (char32_t c : in) {
    if (kPunct.find(c) != std::u32string::npos) {
      flush();
      while (!res.empty() && res.back() == U' ') res.pop_back();
      if (!res.empty()) res.push_back(U' ');
      res.push_back(c); res.push_back(U' ');
    } else chunk.push_back(c);
  }
  flush();
  // collapse whitespace, trim
  std::vector<char32_t> o;
  for (char32_t c : res) {
    if (c == U' ' && (o.empty() || o.back() == U' ')) continue;
    o.push_back(c);
  }
  while (!o.empty() && o.back() == U' ') o.pop_back();
  return Encode(o);
}

// TextCleaner symbol table (styletts2 repo text_utils.py), id = index.
static const std::unordered_map<char32_t, int64_t>& Symbols() {
  static std::unordered_map<char32_t, int64_t> m = [] {
    std::u32string syms = U"$";
    syms += U";:,.!?¡¿—…\"«»“” ";
    syms += U"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    syms += U"ɑɐɒæɓʙβɔɕçɗɖðʤəɘɚɛɜɝɞɟʄɡɠɢʛɦɧħɥʜɨɪʝɭɬɫɮʟɱɯɰŋɳɲɴøɵɸθœɶʘɹɺɾɻʀʁɽʂʃʈʧʉʊʋⱱʌɣɤʍχʎʏʑʐʒʔʡʕʢǀǁǂǃˈˌːˑʼʴʰʱʲʷˠˤ˞↓↑→↗↘'̩'ᵻ";
    std::unordered_map<char32_t, int64_t> r;
    for (size_t i = 0; i < syms.size(); i++) r[syms[i]] = (int64_t)i;  // later duplicates win, as in the Python dict
    return r;
  }();
  return m;
}

std::vector<int64_t> Tokenize(const std::string& phonemes) {
  std::vector<int64_t> ids{0};
  const auto& m = Symbols();
  for (char32_t c : Decode(phonemes)) {
    auto it = m.find(c);
    if (it != m.end()) ids.push_back(it->second);
  }
  return ids;
}

std::vector<std::string> SplitSentences(const std::string& text) {
  std::vector<char32_t> t = Decode(text), cur;
  std::vector<std::string> out;
  auto push = [&]() {
    std::string s = Encode(cur); cur.clear();
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    if (a != std::string::npos) out.push_back(s.substr(a, b - a + 1));
  };
  for (size_t i = 0; i < t.size(); i++) {
    cur.push_back(t[i]);
    bool end = (t[i] == U'.' || t[i] == U'!' || t[i] == U'?' || t[i] == U'…' || t[i] == U'\n');
    bool nextSpace = (i + 1 >= t.size() || t[i + 1] == U' ' || t[i + 1] == U'\n' || t[i + 1] == U'"');
    if (end && nextSpace) { while (i + 1 < t.size() && t[i + 1] == U'"') cur.push_back(t[++i]); push(); }
    else if (cur.size() > 300 && (t[i] == U',' || t[i] == U';')) push();  // very long sentence: split at a comma
  }
  push();
  return out;
}


bool LoadStyle(const std::string& path, std::vector<float>* style, std::string* err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) { *err = "cannot open style " + path; return false; }
  style->assign(kStyleDim, 0.f);
  f.read(reinterpret_cast<char*>(style->data()), kStyleDim * sizeof(float));
  if (f.gcount() != (std::streamsize)(kStyleDim * sizeof(float))) { *err = "style file too short: " + path; return false; }
  return true;
}

// ---- ONNX engine ----
static bool FileExists(const std::string& p) { std::ifstream f(p, std::ios::binary); return (bool)f; }
#ifdef _WIN32
static std::wstring Wide(const std::string& s) {
  std::wstring w(s.size(), L' ');
  w.resize(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], (int)w.size()));
  return w;
}
#endif
static std::string OptimizedCachePath(const std::string& model) {
  std::string dir;
#ifdef _WIN32
  char buf[MAX_PATH]; DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", buf, MAX_PATH);
  if (!n || n >= MAX_PATH) return {};
  dir = std::string(buf) + "\\StyleTTS2 Voices";
  CreateDirectoryA(dir.c_str(), nullptr);
  WIN32_FILE_ATTRIBUTE_DATA fa;
  if (!GetFileAttributesExA(model.c_str(), GetFileExInfoStandard, &fa)) return {};
  unsigned long long key = ((unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow) ^ ((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime);
  std::string base = model.substr(model.find_last_of("\\/") + 1);
  return dir + "\\" + base + "." + std::to_string(key) + ".ort";
#else
  (void)model; (void)dir; return {};
#endif
}

struct Engine::Impl {
  std::vector<char> wholeBytes, frontBytes, genBytes;  // cached .ort files the sessions use in place: declared first, destroyed last
  std::unique_ptr<Ort::Session> whole, front, gen;
  Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
};

Engine::~Engine() = default;

// One session, with a per-machine cache of its optimised graph (CPU-specific): the first load optimises and saves it
// (~1.3 s), later loads read it with optimisation off (~0.5 s). Keyed by model size + mtime so a new model rebuilds it.
// Sessions use the process-wide thread pool (GlobalEnv): the streaming front and generator then share one set of
// threads, so neither's idle spinning sits on cores the other needs (separate pools made the first chunk 3x slower),
// and spinning stays on (turning it off cost 10-25%).
// Cached loads read the .ort file into memory once and let onnxruntime use its weights in place
// (session.use_ort_model_bytes_directly / _for_initializers) instead of copying every initializer out of it; the
// buffer must outlive the session (kept in Engine::Impl).
static std::unique_ptr<Ort::Session> OpenSession(Ort::Env& env, const std::string& path, std::vector<char>* bytes) {
  Ort::SessionOptions so;
  so.DisablePerSessionThreads();
  AddCustomOps(so);  // fused Snake/AdaIN ops (generator graphs made by styletts2/speed/runtime/fuse_*.py): exact, 25-35% faster
  so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
  std::string cache = OptimizedCachePath(path);
  if (!cache.empty() && FileExists(cache)) {
    std::ifstream f(cache, std::ios::binary | std::ios::ate);
    bytes->resize((size_t)f.tellg()); f.seekg(0); f.read(bytes->data(), (std::streamsize)bytes->size());
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_DISABLE_ALL);
    so.AddConfigEntry("session.use_ort_model_bytes_directly", "1");
    so.AddConfigEntry("session.use_ort_model_bytes_for_initializers", "1");
    return std::make_unique<Ort::Session>(env, bytes->data(), bytes->size(), so);
  }
#ifdef _WIN32
  std::wstring wcache = Wide(cache);
  if (!cache.empty()) so.SetOptimizedModelFilePath(wcache.c_str());
  return std::make_unique<Ort::Session>(env, Wide(path).c_str(), so);
#else
  if (!cache.empty()) so.SetOptimizedModelFilePath(cache.c_str());
  return std::make_unique<Ort::Session>(env, path.c_str(), so);
#endif
}

static std::string WithSuffix(const std::string& model, const std::string& suffix) {
  std::string base = model;
  if (base.size() > 5 && base.compare(base.size() - 5, 5, ".onnx") == 0) base.resize(base.size() - 5);
  return base + suffix;
}

// One onnxruntime environment with one intra-op thread pool for the whole process (all voices and models): its size
// comes from the first voice loaded (the token's Threads value).
static Ort::Env& GlobalEnv(int threads) {
  static std::unique_ptr<Ort::Env> env;
  static std::mutex m;
  std::lock_guard<std::mutex> lk(m);
  if (!env) {
    Ort::ThreadingOptions to;
    to.SetGlobalIntraOpNumThreads(threads);
    to.SetGlobalInterOpNumThreads(1);
    to.SetGlobalSpinControl(true);
    env = std::make_unique<Ort::Env>(to, ORT_LOGGING_LEVEL_WARNING, "st2");
  }
  return *env;
}

bool Engine::Load(const std::string& modelPath, int threads, std::string* err, std::string* note, bool allowStreaming) {
  try {
    impl_ = std::make_unique<Impl>();
    Ort::Env& env = GlobalEnv(threads);
    std::string fp = WithSuffix(modelPath, ".front.onnx"), gp = WithSuffix(modelPath, ".gen.onnx");
    streaming_ = allowStreaming && FileExists(fp) && FileExists(gp);
    Ort::Session* first;
    auto T = [] { return std::chrono::steady_clock::now(); };
    auto S = [](std::chrono::steady_clock::time_point a) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count(); };
    char tm[96] = "";
    if (streaming_) {
      auto t0 = T(); impl_->front = OpenSession(env, fp, &impl_->frontBytes); double tf = S(t0);
      t0 = T(); impl_->gen = OpenSession(env, gp, &impl_->genBytes); double tg = S(t0);
      snprintf(tm, sizeof tm, ": front %.2fs, generator %.2fs", tf, tg);
      first = impl_->front.get();
    } else {
      impl_->whole = OpenSession(env, modelPath, &impl_->wholeBytes);
      first = impl_->whole.get();
    }
    Ort::AllocatorWithDefaultOptions a;
    for (size_t i = 0; i < first->GetInputCount(); i++) {
      std::string n = first->GetInputNameAllocated(i, a).get();
      if (n == "noise") hasNoise_ = true;
      if (n == "mix") hasMix_ = true;
    }
    if (note) *note = std::string(streaming_ ? "streaming (front + generator)" : "whole sentence") + tm;
    return true;
  } catch (const std::exception& e) {
    *err = std::string("onnxruntime: ") + e.what();
    return false;
  }
}

// Inputs shared by the whole model and the front graph: tokens, style, speed (+ mix, noise when the graph has them).
struct FrontInputs {
  std::vector<float> sty, sp, noise, mix;
  std::vector<int64_t> ids;
  int64_t tshape[2], sshape[2] = {1, kStyleDim}, pshape[1] = {1}, nshape[3] = {1, 1, kStyleDim}, mshape[1] = {2};
  std::vector<Ort::Value> in;
  std::vector<const char*> names{"tokens", "style", "speed"};
};
static void MakeInputs(FrontInputs& f, const Ort::MemoryInfo& mem, const std::vector<int64_t>& ids, const std::vector<float>& style,
                       float speed, bool hasMix, float ma, float mb, bool hasNoise, std::mt19937& rng) {
  f.ids = ids; f.sty = style; f.sp = {speed}; f.mix = {ma, mb}; f.noise.resize(kStyleDim);
  std::normal_distribution<float> nd(0.f, 1.f);
  for (auto& x : f.noise) x = nd(rng);
  f.tshape[0] = 1; f.tshape[1] = (int64_t)f.ids.size();
  f.in.push_back(Ort::Value::CreateTensor<int64_t>(mem, f.ids.data(), f.ids.size(), f.tshape, 2));
  f.in.push_back(Ort::Value::CreateTensor<float>(mem, f.sty.data(), f.sty.size(), f.sshape, 2));
  f.in.push_back(Ort::Value::CreateTensor<float>(mem, f.sp.data(), 1, f.pshape, 1));
  if (hasMix) { f.names.push_back("mix"); f.in.push_back(Ort::Value::CreateTensor<float>(mem, f.mix.data(), 2, f.mshape, 1)); }
  if (hasNoise) { f.names.push_back("noise"); f.in.push_back(Ort::Value::CreateTensor<float>(mem, f.noise.data(), f.noise.size(), f.nshape, 3)); }
}

static constexpr size_t kEndTrim = 50;  // the model ends with a short pulse (same trim as the Python demo)
// Short fades at both ends of every sentence: the trim above (and the model's own start) can leave the waveform
// mid-swing, and the step to the silence between sentences is heard as a soft click (user, 2026-11-26).
static constexpr size_t kFadeIn = 120, kFadeOut = 480;  // 5 ms, 20 ms at 24 kHz
// Index to start a trimmed sentence at: 25 ms before the first sample above the speech threshold (the model's leading
// silence is ~1e-5, speech peaks ~0.1-0.5); npos when there is no sound in [0, n).
static constexpr float kSpeechThreshold = 0.02f;
static constexpr size_t kPreRoll = 600;
static size_t SpeechStart(const float* p, size_t n) {
  for (size_t i = 0; i < n; i++) if (std::fabs(p[i]) > kSpeechThreshold) return i > kPreRoll ? i - kPreRoll : 0;
  return std::string::npos;
}
static void FadeIn(float* p, size_t n) { for (size_t i = 0; i < n && i < kFadeIn; i++) p[i] *= (float)i / kFadeIn; }
static void FadeOut(float* p, size_t n) {
  size_t m = std::min(n, kFadeOut);
  for (size_t i = 0; i < m; i++) p[n - m + i] *= (float)(m - 1 - i) / m;
}

bool Engine::RunWhole(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead) {
  FrontInputs f;
  MakeInputs(f, impl_->mem, ids, style, speed, hasMix_, mixAlpha_, mixBeta_, hasNoise_, rng_);
  const char* outName = "wav";
  auto out = impl_->whole->Run(Ort::RunOptions{nullptr}, f.names.data(), f.in.data(), f.in.size(), &outName, 1);
  const float* w = out[0].GetTensorData<float>();
  size_t n = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
  if (n > kEndTrim) n -= kEndTrim;
  size_t s0 = trimLead ? SpeechStart(w, n) : 0;
  if (s0 == std::string::npos) s0 = 0;
  std::vector<float> y(w + s0, w + n);
  FadeIn(y.data(), y.size()); FadeOut(y.data(), y.size());
  onChunk(y.data(), y.size(), 0.0);
  return true;
}

// Streaming, as styletts2/speed/stream/stream.py (the reference implementation it was checked against).
bool Engine::RunStreaming(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead) {
  FrontInputs f;
  MakeInputs(f, impl_->mem, ids, style, speed, hasMix_, mixAlpha_, mixBeta_, hasNoise_, rng_);
  const char* fout[3] = {"gx", "har", "ref"};
  auto tFront = std::chrono::steady_clock::now();
  auto fr = impl_->front->Run(Ort::RunOptions{nullptr}, f.names.data(), f.in.data(), f.in.size(), fout, 3);
  lastFrontSec_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - tFront).count();
  auto gshape = fr[0].GetTensorTypeAndShapeInfo().GetShape();  // [1, C, F]
  const int64_t C = gshape[1], F = gshape[2];
  const float* gx = fr[0].GetTensorData<float>();
  const float* har = fr[1].GetTensorData<float>();
  const size_t harLen = fr[1].GetTensorTypeAndShapeInfo().GetElementCount();
  std::vector<float> ref(fr[2].GetTensorData<float>(), fr[2].GetTensorData<float>() + fr[2].GetTensorTypeAndShapeInfo().GetElementCount());
  int64_t rshape[2] = {1, (int64_t)ref.size()};

  // chunk plan: [0, first), then growing chunks; no tiny last chunk
  std::vector<int64_t> b{0, std::min<int64_t>(trimLead ? kFirstChunkTrim : kFirstChunk, F)};
  for (int64_t size = kChunk; b.back() < F; size = std::min<int64_t>(size * 2, kMaxChunk)) b.push_back(std::min(b.back() + size, F));
  if (b.size() > 3 && b[b.size() - 1] - b[b.size() - 2] < kChunk / 3) b.erase(b.end() - 2);

  const int XF = kCrossfade * kHop;
  std::vector<float> fade(XF), tail, gwin, hwin, y;
  for (int i = 0; i < XF; i++) fade[i] = 0.5f - 0.5f * std::cos(3.14159265f * i / (XF - 1));
  const char* gin[3] = {"gx", "har", "ref"};
  const char* gout = "wav";
  auto window = [&](size_t k, int64_t* a, int64_t* xe, int64_t* z) {
    int64_t s = b[k], e = b[k + 1];
    *xe = e == F ? e : std::min<int64_t>(F, e + kCrossfade);
    *a = std::max<int64_t>(0, s - kContext); *z = std::min<int64_t>(F, *xe + kContext);
  };
  double rate = 0;
  bool started = false, firstOut = true;
  // Anti-gap hold, worked out when the first audio goes out (chunk k0, starting `from` samples in): from this CPU's
  // generator speed, when each later chunk will be ready vs how much audio will have played by then; hold the start by
  // the worst shortfall (+20%) so playback never runs dry mid-sentence.
  auto holdFor = [&](size_t k0, size_t from) {
    double ready = 0, worst = 0;
    for (size_t j = k0 + 1; j + 1 < b.size(); j++) {
      int64_t ja, jxe, jz;
      window(j, &ja, &jxe, &jz);
      ready += rate * (jz - ja);
      double played = ((b[j] - b[k0]) * (double)kHop - (double)from) / kSampleRate;
      worst = std::max(worst, ready - played);
    }
    return worst * 1.2;
  };
  for (size_t k = 0; k + 1 < b.size(); k++) {
    int64_t s = b[k], e = b[k + 1];
    bool last = e == F;
    int64_t a, xe, z;
    window(k, &a, &xe, &z);
    const int64_t W = z - a;
    auto t0 = std::chrono::steady_clock::now();
    gwin.resize((size_t)(C * W));
    for (int64_t c = 0; c < C; c++) std::copy(gx + c * F + a, gx + c * F + z, gwin.begin() + c * W);
    size_t h0 = (size_t)a * kHop, h1 = std::min(harLen, (size_t)z * kHop);
    hwin.assign(har + h0, har + h1);
    int64_t gs[3] = {1, C, W}, hs[3] = {1, 1, (int64_t)hwin.size()};
    std::vector<Ort::Value> in;
    in.push_back(Ort::Value::CreateTensor<float>(impl_->mem, gwin.data(), gwin.size(), gs, 3));
    in.push_back(Ort::Value::CreateTensor<float>(impl_->mem, hwin.data(), hwin.size(), hs, 3));
    in.push_back(Ort::Value::CreateTensor<float>(impl_->mem, ref.data(), ref.size(), rshape, 2));
    auto out = impl_->gen->Run(Ort::RunOptions{nullptr}, gin, in.data(), in.size(), &gout, 1);
    if (k == 0) rate = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / W;  // s per window frame
    const float* w = out[0].GetTensorData<float>();
    size_t wn = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
    size_t y0 = (size_t)(s - a) * kHop, y1 = std::min(wn, (size_t)(xe - a) * kHop);
    y.assign(w + y0, w + y1);
    for (size_t i = 0; i < tail.size() && i < y.size(); i++) y[i] = tail[i] * (1 - fade[i]) + y[i] * fade[i];
    size_t n = last ? y.size() : std::min(y.size(), (size_t)(e - s) * kHop);  // this chunk's final samples
    if (last) {
      if (y.size() > kEndTrim) y.resize(y.size() - kEndTrim);
      n = y.size();
    } else {
      tail.assign(y.begin() + n, y.end());
    }
    // Leading silence: until the first sound, emit nothing (trimLead) and start 25 ms before it, faded in.
    size_t from = 0;
    if (!started) {
      from = trimLead ? SpeechStart(y.data(), n) : 0;
      if (from == std::string::npos) { if (!last) continue; from = 0; }  // all silence so far: nothing to play yet
      started = true;
      FadeIn(y.data() + from, n - from);
    }
    if (last) FadeOut(y.data() + from, n - from);
    if (!onChunk(y.data() + from, n - from, firstOut ? holdFor(k, from) : 0.0) || last) return true;  // stopped, or done
    firstOut = false;
  }
  return true;
}

bool Engine::Synthesize(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                        std::string* err, const std::string& voice, bool trimLead) {
  // Nothing speakable (e.g. the addon's "." preload ping that makes SAPI load a voice's model early): no audio at all,
  // so the ping doesn't hold up WoW's speech queue (it used to render ~0.9 s of near-silence).
  if (std::none_of(sentence.begin(), sentence.end(), [](char ch) { return std::isalnum((unsigned char)ch) || (unsigned char)ch >= 0x80; }))
    return true;
  std::vector<int64_t> ids = Tokenize(Phonemize(sentence, voice));
  if (ids.size() < 2) return true;
  if (ids.size() > 510) ids.resize(510);  // PL-BERT position limit
  std::lock_guard<std::mutex> lk(runMutex_);
  try {
    return streaming_ ? RunStreaming(ids, style, speed, onChunk, trimLead) : RunWhole(ids, style, speed, onChunk, trimLead);
  } catch (const std::exception& e) {
    *err = std::string("onnxruntime: ") + e.what();
    return false;
  }
}

bool Engine::Synthesize(const std::string& sentence, const std::vector<float>& style, float speed,
                        std::vector<float>* pcm, std::string* err, const std::string& voice) {
  pcm->clear();
  return Synthesize(sentence, style, speed, [pcm](const float* p, size_t n, double) { pcm->insert(pcm->end(), p, p + n); return true; },
                    err, voice);
}

std::shared_ptr<Engine> GetSharedEngine(const std::string& modelPath, int threads, std::string* err, std::string* note,
                                        bool allowStreaming) {
  static std::mutex m;
  // Strong references: a model stays loaded for the life of the process (WoW may create a new SAPI voice object
  // per line; with weak references the ~1.7 s load would repeat whenever the last one was released).
  static std::map<std::string, std::shared_ptr<Engine>> cache;
  std::lock_guard<std::mutex> lk(m);
  if (auto e = cache[modelPath]) return e;
  auto e = std::make_shared<Engine>();
  if (!e->Load(modelPath, threads, err, note, allowStreaming)) return nullptr;
  std::vector<float> warm, style(kStyleDim, 0.f); std::string werr;
  auto t0 = std::chrono::steady_clock::now();
  e->Synthesize("Hi.", style, 1.0f, &warm, &werr);  // first run is ~1 s slower: pay it at load, not on a quest line
  if (note) { char b[48]; snprintf(b, sizeof b, ", warm-up %.2fs", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()); *note += b; }
  cache[modelPath] = e;
  return e;
}

}  // namespace st2
