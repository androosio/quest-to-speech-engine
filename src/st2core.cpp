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
#include <condition_variable>
#include <regex>
#include <map>
#include <set>
#include <unordered_map>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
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

// Interjections espeak spells out as letter names ("Hm" -> "aitch-em"): fixed IPA instead, matched on whole words,
// case-insensitive, first pattern wins. MUST equal styletts2/interj.py TABLE (parity: styletts2/interj_parity.py).
// One exception since 2026-12-09: Shh. Its trained spelling (\u02c8\u0283\u02d0) comes out as a vowel + sh on the v2 models, alone and inside
// a sentence ("Shh, quiet." heard as "Azure, quiet" on 5 of 5 voices), so the engine says it as "shush" (\u0283\u02c8\u028c\u0283).
static const char* InterjIpa(const std::string& w) {
  static const std::vector<std::pair<std::regex, const char*>> table = [] {
    const auto f = std::regex::icase | std::regex::ECMAScript;
    // ST2_SHH=<hex of UTF-8 IPA> (tests, 2026-12-09): another spelling for Shh without a rebuild (hex: a Windows environment is not UTF-8)
    static std::string shhTest;
    if (const char* h = getenv("ST2_SHH"))
      for (size_t i = 0; h[i] && h[i + 1]; i += 2) shhTest += (char)std::stoi(std::string(h + i, 2), nullptr, 16);
    return std::vector<std::pair<std::regex, const char*>>{
      {std::regex("hmph", f), u8"h\u02c8m\u0329\u02d0f"}, {std::regex("hr+m+", f), u8"h\u02c8\u0279\u0329m"},
      {std::regex("m+h+m+", f), u8"m\u0329h\u02c8m\u0329\u02d0"}, {std::regex("h+m+", f), u8"h\u02c8m\u0329\u02d0"},
      {std::regex("mm+", f), u8"\u02c8m\u0329\u02d0"}, {std::regex("grr+", f), u8"\u0261\u02c8\u0279\u0329\u02d0"},
      {std::regex("shh+", f), !shhTest.empty() ? shhTest.c_str() : u8"\u0283\u02c8\u028c\u0283"}, {std::regex("pff+t*", f), u8"p\u02c8f\u02d0t"}};
  }();
  if (w.size() > 16) return nullptr;
  for (const auto& e : table) if (std::regex_match(w, e.first)) return e.second;
  return nullptr;
}
static bool IsWordChar(char32_t c) { return c >= 0x80 || c == U'_' || (c < 0x80 && std::isalnum((int)c)); }  // Python \w

std::string Phonemize(const std::string& utf8Text, const std::string& voice, bool interj) {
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
  for (size_t i = 0; i < in.size(); i++) {
    char32_t c = in[i];
    if (interj && IsWordChar(c) && (i == 0 || !IsWordChar(in[i - 1]))) {  // start of a word: an interjection?
      size_t j = i; while (j < in.size() && IsWordChar(in[j])) j++;
      std::string w = Encode(std::vector<char32_t>(in.begin() + i, in.begin() + j));
      if (const char* ipa = InterjIpa(w)) {
        flush();
        res.push_back(U' '); for (char32_t x : Decode(ipa)) res.push_back(x); res.push_back(U' ');
        i = j - 1; continue;
      }
    }
    // 2026-12-03 (owner in game: "10,000 years" was read "ten, zero zero zero"): a comma between digit groups ("10,000", "1,250,000")
    // and a point between digits ("3.5") are part of the number, not punctuation: they stay in the chunk, so espeak reads "ten thousand",
    // "three point five". Only a comma followed by exactly three digits counts as a thousands separator ("1, 2, 3" still splits).
    auto dig = [&](size_t k) { return k < in.size() && in[k] >= U'0' && in[k] <= U'9'; };
    if ((c == U',' || c == U'.') && i > 0 && dig(i - 1) && dig(i + 1) &&
        (c == U'.' || (dig(i + 2) && dig(i + 3) && !dig(i + 4)))) {
      if (c == U'.') chunk.push_back(c);  // the thousands comma is dropped: espeak reads "10000" as ten thousand
      continue;
    }
    if (kPunct.find(c) != std::u32string::npos) {
      flush();
      while (!res.empty() && res.back() == U' ') res.pop_back();
      // 2026-11-29: as nltk's word_tokenize in training: a run of 2+ dots ("...") is ONE token (was ". . ."), and "…" stays
      // attached to the word before it ("ˈoʊ…"). Every ellipsis reached the models as tokens they never saw in training.
      if (c == U'…') { res.push_back(c); res.push_back(U' '); continue; }
      if (!res.empty()) res.push_back(U' ');
      res.push_back(c);
      if (c == U'.') while (i + 1 < in.size() && in[i + 1] == U'.') { res.push_back(U'.'); i++; }
      res.push_back(U' ');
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

static const int kMinSentenceLetters = 8;  // ASCII letters and digits
// 2026-11-30: the speaker's short style is used ONLY for a line made of nothing but bare interjections the model says well
// alone (SpokenBare: "Hmm?", "Huh?", "Ugh."). It was used for every lone line up to 6 words, but the owner's blind tests on the
// top-up models (topup_ab / topup_abc pages) found it duller with artifacts at the end on real words and phrases: the calm
// style is as good on single words and much better on 2-3 word lines. PLAN.md 2026-11-30 (option 1).
static bool SpokenBare(const std::string& s);
float ShoutShare(const std::string& s, float base, float strong) {
  size_t e = s.find_last_not_of(" \t\r\n\"')");
  if (e == std::string::npos || s[e] != '!') return 0.f;
  if (strong <= base) return base;
  if (s.find("!!") != std::string::npos) return strong;
  int words = 0; bool caps = false; std::string w;
  auto flush = [&] {
    if (w.empty()) return;
    words++;
    int up = 0, lo = 0; for (unsigned char ch : w) { up += std::isupper(ch) ? 1 : 0; lo += std::islower(ch) ? 1 : 0; }
    if (up >= 2 && lo == 0 && w != "OK") caps = true;
    w.clear();
  };
  std::string first;
  for (unsigned char ch : s) { if (std::isalpha(ch) || ch == '\'') w += (char)ch; else { if (first.empty() && !w.empty()) first = w; flush(); } }
  if (first.empty()) first = w;
  flush();
  if (caps) return strong;
  // A short greeting, thanks, praise or reply is excited, not shouted ("Welcome, welcome!", "Thank you!", "Excellent!", "I'm OK!").
  static const std::regex gentle("hello|hi|hey|welcome|greetings|thanks?|wonderful|excellent|splendid|marvelous|great|good|well|"
                                 "oh|ah|aha|yes|yay|hooray|indeed|congratulations|farewell|goodbye|bye|cheers|i|i'm|you're|we're|"
                                 "it's|that's|what|how|my|so|perfect|amazing|finally|of", std::regex::icase | std::regex::ECMAScript);
  return (words <= 4 && !std::regex_match(first, gentle)) ? strong : base;
}

bool LoneShort(const std::string& s) {
  return std::any_of(s.begin(), s.end(), [](unsigned char ch) { return std::isalpha(ch); }) && SpokenBare(s);
}

static bool BareInterjectionsOnly(const std::string& s);
// 2026-12-03 (owner: 'a sentence ending in "!" is not paused like a period ... it should keep shout style though. for example
// "Hello! can you help?"'): a sentence is a piece of its own from 2 letters on (was 8), unless it is bare interjections only.
// The v2 models were trained on short lines and every lone short sentence tested came out at a normal length (0.3-0.9 s);
// the old v1 models take short ones through SynthesizeShort. So "Hello!" gets its own pause and the shout blend.
static const int kJoinLetters = 2;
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
  // A sentence of fewer than kJoinLetters letters, or of bare interjections only ("Hmm.", "Eh?"), is never synthesised alone:
  // it joins the sentence after it (the last one joins the one before). (Up to 2026-12-03 every sentence under 8 letters
  // joined: the v1 models garbled a lone "Eh?" into seconds of noise.) The addon cuts its pieces by this same rule
  // (Text.Sentences), so each piece is one cache key.
  auto letters = [](const std::string& s) { int n = 0; for (unsigned char c : s) n += std::isalnum(c) ? 1 : 0; return n; };
  std::vector<std::string> merged;
  std::string acc;
  for (auto& s : out) {
    acc = acc.empty() ? s : acc + " " + s;
    if (letters(acc) >= kJoinLetters && !BareInterjectionsOnly(acc)) { merged.push_back(acc); acc.clear(); }
  }
  if (!acc.empty()) { if (merged.empty()) merged.push_back(acc); else merged.back() += " " + acc; }
  return merged;
}


// Paths are UTF-8 (the voice token's values; %LOCALAPPDATA% read as UTF-16): on Windows files are opened by their UTF-16
// name, so a non-ASCII Windows user name or install folder works (2026-12-03: the ANSI name was converted as UTF-8,
// which pointed the cache at a folder that does not exist).
#ifdef _WIN32
static std::wstring Wide(const std::string& s) {
  std::wstring w(s.size(), L' ');
  w.resize(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], (int)w.size()));
  return w;
}
static std::string Narrow(const std::wstring& w) {
  std::string s(w.size() * 3, ' ');
  s.resize(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], (int)s.size(), nullptr, nullptr));
  return s;
}
static std::ifstream OpenIn(const std::string& path, std::ios::openmode mode) { return std::ifstream(Wide(path), mode); }
#else
static std::ifstream OpenIn(const std::string& path, std::ios::openmode mode) { return std::ifstream(path, mode); }
#endif

bool LoadStyle(const std::string& path, std::vector<float>* style, std::string* err) {
  std::ifstream f = OpenIn(path, std::ios::binary);
  if (!f) { *err = "cannot open style " + path; return false; }
  style->assign(kStyleDim, 0.f);
  f.read(reinterpret_cast<char*>(style->data()), kStyleDim * sizeof(float));
  if (f.gcount() != (std::streamsize)(kStyleDim * sizeof(float))) { *err = "style file too short: " + path; return false; }
  return true;
}

// ---- ONNX engine ----
static bool FileExists(const std::string& p) { std::ifstream f = OpenIn(p, std::ios::binary); return (bool)f; }
static std::string OptimizedCachePath(const std::string& model) {
  std::string dir;
#ifdef _WIN32
  wchar_t buf[MAX_PATH]; DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (!n || n >= MAX_PATH) return {};
  dir = Narrow(buf) + "\\StyleTTS2 Voices";
  CreateDirectoryW(Wide(dir).c_str(), nullptr);
  WIN32_FILE_ATTRIBUTE_DATA fa;
  if (!GetFileAttributesExW(Wide(model).c_str(), GetFileExInfoStandard, &fa)) fa = {};  // only its .ort is there: for DeleteOldCaches
  unsigned long long key = ((unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow) ^ ((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime);
  std::string base = model.substr(model.find_last_of("\\/") + 1);
  return dir + "\\" + base + "." + std::to_string(key) + ".ort";
#else
  (void)model; (void)dir; return {};
#endif
}

// 2026-12-03: a model's cache is named after its size and time, so every update of a model left the old cache behind
// (~200 MB each: 12 GB on the dev PC). Each time a model is loaded, its other caches go: every
// <model file>.<digits>.ort in the folder but `cache` itself. One still being read by another process stays (the
// delete fails) and goes the next time. Two different copies of a same-named model (a dev build beside an install)
// replace each other's cache: each then optimises again when it loads (~1 s).
// keep false (2026-12-13): `cache` goes too (the model now loads from its .ort: none of its caches is needed).
static void DeleteOldCaches(const std::string& cache, bool keep = true) {
#ifdef _WIN32
  size_t slash = cache.find_last_of('\\'), keyDot = cache.rfind('.', cache.size() - 5);  // the '.' before <key>.ort
  if (slash == std::string::npos || keyDot == std::string::npos || keyDot < slash) return;
  const std::string dir = cache.substr(0, slash + 1), stem = cache.substr(slash + 1, keyDot - slash);  // "<model file>."
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(Wide(dir + stem + "*.ort").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::string name = Narrow(fd.cFileName);
    if (name.size() <= stem.size() + 4 || _strnicmp(name.c_str(), stem.c_str(), stem.size()) != 0) continue;
    const std::string key = name.substr(stem.size(), name.size() - stem.size() - 4);
    if (key.find_first_not_of("0123456789") != std::string::npos) continue;  // "x.onnx." must not take "x.onnx.old.1.ort"
    if (!keep || _stricmp((dir + name).c_str(), cache.c_str()) != 0) DeleteFileW(Wide(dir + name).c_str());
  } while (FindNextFileW(h, &fd));
  FindClose(h);
#else
  (void)cache; (void)keep;
#endif
}

struct Engine::Impl {
  std::vector<char> wholeBytes, frontBytes, genBytes;  // cached .ort files the sessions use in place: declared first, destroyed last
  std::unique_ptr<Ort::Session> whole, front, gen;
  Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
};

Engine::~Engine() = default;

// Session options every model gets (the .ort, cache and plain paths below add their own on top).
static Ort::SessionOptions BaseOptions() {
  Ort::SessionOptions so;
  so.DisablePerSessionThreads();
  AddCustomOps(so);  // fused Snake/AdaIN ops (generator graphs made by styletts2/speed/runtime/fuse_*.py): exact, 25-35% faster
  so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
  so.SetLogSeverityLevel(3);  // fp16-stored models list their weights as graph inputs: one warning per weight otherwise
  if (const char* prof = getenv("ST2_PROFILE")) {  // diagnostics only (st2say): per-node timings, see Engine::EndProfiling
#ifdef _WIN32
    so.EnableProfiling(Wide(prof).c_str());
#else
    so.EnableProfiling(prof);
#endif
  }
  return so;
}

// <model>.ort for <model>.onnx ("" for other names).
static std::string OrtFileFor(const std::string& path) {
  return path.size() > 5 && path.compare(path.size() - 5, 5, ".onnx") == 0 ? path.substr(0, path.size() - 5) + ".ort" : "";
}

// One session, with a per-machine cache of its optimised graph (CPU-specific): the first load optimises and saves it
// (~1.3 s), later loads read it with optimisation off (~0.5 s). Keyed by model size + mtime so a new model rebuilds it.
// Sessions use the process-wide thread pool (GlobalEnv): the streaming front and generator then share one set of
// threads, so neither's idle spinning sits on cores the other needs (separate pools made the first chunk 3x slower),
// and spinning stays on (turning it off cost 10-25%).
// Cached loads read the .ort file into memory once and let onnxruntime use its weights in place
// (session.use_ort_model_bytes_directly / _for_initializers) instead of copying every initializer out of it; the
// buffer must outlive the session (kept in Engine::Impl).
// 2026-12-13: a model shipped in onnxruntime's own format, <model>.ort beside <model>.onnx (written by SaveOrtModel at the
// portable "basic" level), is read in place like the cache below but with optimisation ON, so the rest is done at load
// (~0.04 s for the front): no per-machine cache file and no slow first load (Deck in WoW: front 5.25 s -> ~0.6 s). An .ort file
// is tied to the onnxruntime version that wrote it: if it will not open (a mismatch, a damaged file), the .onnx and its cache
// are used as before and *how says why.
// 2026-12-16: the setup deletes a model's .onnx once its .ort is made and opens (two copies were ~4 GB on the disk), so the
// .onnx is usually not there to fall back on: then the error says to run the setup, which downloads it again.
static std::unique_ptr<Ort::Session> OpenSession(Ort::Env& env, const std::string& path, std::vector<char>* bytes, std::string* how) {
  std::string ort = OrtFileFor(path);
  if (!ort.empty() && FileExists(ort)) {
    try {
      std::ifstream f = OpenIn(ort, std::ios::binary | std::ios::ate);
      bytes->resize((size_t)f.tellg()); f.seekg(0); f.read(bytes->data(), (std::streamsize)bytes->size());
      if (!f) throw std::runtime_error("cannot read the file");
      Ort::SessionOptions so = BaseOptions();
      so.AddConfigEntry("session.use_ort_model_bytes_directly", "1");
      so.AddConfigEntry("session.use_ort_model_bytes_for_initializers", "1");
      auto s = std::make_unique<Ort::Session>(env, bytes->data(), bytes->size(), so);
      *how = " (.ort)";
      // Caches of this model from engines before 1.4.0 (~150 MB each, per Windows user): unused while the .ort opens.
      std::string cache = OptimizedCachePath(path);
      if (!cache.empty()) DeleteOldCaches(cache, false);
      return s;
    } catch (const std::exception& e) {
      bytes->clear(); bytes->shrink_to_fit();
      std::string msg = e.what();
      if (msg.size() > 120) msg.resize(120);
      if (!FileExists(path)) throw std::runtime_error("cannot open " + ort + " (" + msg + "): run the voice engine setup again");
      *how = " (.ort failed: " + msg + "; used the .onnx)";
    }
  }
  Ort::SessionOptions so = BaseOptions();
  std::string cache = OptimizedCachePath(path);
  if (!cache.empty()) DeleteOldCaches(cache);  // on every load, not only when a new cache is written: old ones are there already
  if (!cache.empty() && FileExists(cache)) {
    std::ifstream f = OpenIn(cache, std::ios::binary | std::ios::ate);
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

// Whether a model's file is installed, as <model>.onnx or as its .ort alone.
static bool ModelExists(const std::string& onnx) { return FileExists(onnx) || FileExists(OrtFileFor(onnx)); }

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
    const char* spin = getenv("ST2_SPIN");  // tests: ST2_SPIN=0 turns the idle spinning off
    to.SetGlobalSpinControl(!(spin && *spin == '0'));
    env = std::make_unique<Ort::Env>(to, ORT_LOGGING_LEVEL_WARNING, "st2");
    // The Windows onnxruntime.dll logs usage events (model file names and hashes, run counts and durations, errors)
    // to Windows' diagnostic data service, which may upload them to Microsoft. Players never agreed to that: off.
    env->DisableTelemetryEvents();
  }
  return *env;
}

// 2026-12-13: <onnx> saved in onnxruntime's own format at the portable "basic" level, for OpenSession to load without a cache.
// Uses this build's onnxruntime and custom ops, so the file matches the engine that ships with it (st2say --to-ort).
// True only if the file written also opens: the setup then deletes the .onnx.
bool SaveOrtModel(const std::string& onnx, const std::string& out, std::string* err) {
  try {
    Ort::Env& env = GlobalEnv(1);
    Ort::SessionOptions so = BaseOptions();
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);
    so.AddConfigEntry("session.save_model_format", "ORT");
#ifdef _WIN32
    std::wstring w = Wide(out);
    so.SetOptimizedModelFilePath(w.c_str());
    { Ort::Session s(env, Wide(onnx).c_str(), so); }
#else
    so.SetOptimizedModelFilePath(out.c_str());
    { Ort::Session s(env, onnx.c_str(), so); }
#endif
    std::ifstream f = OpenIn(out, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("no " + out + " was written");
    std::vector<char> bytes((size_t)f.tellg());
    f.seekg(0); f.read(bytes.data(), (std::streamsize)bytes.size());
    if (!f) throw std::runtime_error("cannot read " + out);
    Ort::SessionOptions check = BaseOptions();
    check.AddConfigEntry("session.load_model_format", "ORT");
    Ort::Session s(env, bytes.data(), bytes.size(), check);
    return true;
  } catch (const std::exception& e) {
    *err = std::string("onnxruntime: ") + e.what();
    return false;
  }
}

bool Engine::Load(const std::string& modelPath, int threads, std::string* err, std::string* note, bool allowStreaming) {
  interj_ = getenv("ST2_INTERJ") != nullptr || FileExists(WithSuffix(modelPath, ".interj"));
  try {
    impl_ = std::make_unique<Impl>();
    Ort::Env& env = GlobalEnv(threads);
    std::string fp = WithSuffix(modelPath, ".front.onnx"), gp = WithSuffix(modelPath, ".gen.onnx");
    streaming_ = allowStreaming && ModelExists(fp) && ModelExists(gp);
    Ort::Session* first;
    auto T = [] { return std::chrono::steady_clock::now(); };
    auto S = [](std::chrono::steady_clock::time_point a) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count(); };
    std::string tm, howF, howG, howW;
    if (streaming_) {
      auto t0 = T(); impl_->front = OpenSession(env, fp, &impl_->frontBytes, &howF); double tf = S(t0);
      t0 = T(); impl_->gen = OpenSession(env, gp, &impl_->genBytes, &howG); double tg = S(t0);
      char b[64];
      snprintf(b, sizeof b, ": front %.2fs", tf); tm = b + howF;
      snprintf(b, sizeof b, ", generator %.2fs", tg); tm += b + howG;
      first = impl_->front.get();
    } else {
      impl_->whole = OpenSession(env, modelPath, &impl_->wholeBytes, &howW);
      tm = howW;
      first = impl_->whole.get();
    }
    Ort::AllocatorWithDefaultOptions a;
    for (size_t i = 0; i < first->GetInputCount(); i++) {
      std::string n = first->GetInputNameAllocated(i, a).get();
      if (n == "noise") hasNoise_ = true;
      if (n == "mix") hasMix_ = true;
    }
    for (size_t i = 0; i < first->GetOutputCount(); i++)  // 2026-11-28: optional; older models keep the 50-sample end trim
      if (std::string(first->GetOutputNameAllocated(i, a).get()) == "dur") hasDur_ = true;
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
                       float speed, bool hasMix, float ma, float mb, bool hasNoise, float noiseScale, std::mt19937& rng) {
  f.ids = ids; f.sty = style; f.sp = {speed}; f.mix = {ma, mb}; f.noise.resize(kStyleDim);
  std::normal_distribution<float> nd(0.f, 1.f);
  for (auto& x : f.noise) x = noiseScale * nd(rng);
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
// 2026-11-28: end-of-sentence pop. Some fine-tunes put a loud broadband burst (up to 1.6x the speech peak, ~50 ms) in the
// frames of the sentence's FINAL PUNCTUATION token (phonemes "... bˈæk ." -> k=4, pause (space)=10, "."=2 frames); it starts
// ~1 frame before that token. Same fix as the Python renderer (styletts2/render_ckpt.py infer(), owner confirmed by ear):
// cut the audio at the end of the pause token minus up to 2 of its frames (at least 1 pause frame is kept), in place of the
// 50-sample end trim. Needs the graph's "dur" output (per-token durations in frames of 600 samples, export_onnx.py).
// Returns false (keep the old trim) when the last token is not one of .!?,;:… (the Python test is on the phoneme
// string's last character; Tokenize keeps all of these, so testing the last token id is the same).
static constexpr int64_t kFinalPauseKeep = 2;  // duration frames of 600 samples = 50 ms
struct EndCut { int64_t keep = 0, total = 0, pause = 0; };  // keep the first `keep` of `total` duration frames
static bool FindEndCut(const std::vector<int64_t>& ids, const int64_t* dur, size_t T, EndCut* c) {
  static const std::vector<int64_t> punct = [] {
    std::vector<int64_t> v;
    for (char32_t ch : std::u32string(U".!?,;:…")) v.push_back(Symbols().at(ch));
    return v;
  }();
  if (!dur || T < 3 || T != ids.size() || std::find(punct.begin(), punct.end(), ids.back()) == punct.end()) return false;
  int64_t sum = 0;
  for (size_t i = 0; i + 1 < T; i++) sum += dur[i];
  int64_t k = std::min<int64_t>(2, std::max<int64_t>(0, dur[T - 2] - 1));
  // 2026-11-30: the pause before the final punctuation is 13-20 frames (0.33-0.5 s) and the models breathe in it (owner: "a short
  // breath sound at the end"); keep only kFinalPauseKeep frames (50 ms) of it, owner's pick on the pause page ("sounds the best
  // across the board"). Only when that token IS the pause (a space), so a word is never clipped.
  static const int64_t space = Symbols().at(U' ');
  if (ids[T - 2] == space) k = std::max<int64_t>(k, dur[T - 2] - kFinalPauseKeep);
  c->keep = sum - k; c->total = sum + dur[T - 1]; c->pause = dur[T - 2];
  return c->keep > 0 && c->total > 0;
}

static void FadeIn(float* p, size_t n) { for (size_t i = 0; i < n && i < kFadeIn; i++) p[i] *= (float)i / kFadeIn; }
size_t TrimLead(std::vector<float>* pcm) {
  const size_t s = SpeechStart(pcm->data(), pcm->size());
  if (s == std::string::npos) return s;
  pcm->erase(pcm->begin(), pcm->begin() + s);
  FadeIn(pcm->data(), pcm->size());
  return s;
}
static void FadeOut(float* p, size_t n) {
  size_t m = std::min(n, kFadeOut);
  for (size_t i = 0; i < m; i++) p[n - m + i] *= (float)(m - 1 - i) / m;
}

// 2026-11-28: the CPU arena keeps its peak (and grows with line length) between lines; shrinking it after each run returns
// that memory (fp32 ~100-170 MB per model, ~half of an fp16/int8 model's working set) at no measurable speed cost
// (bench_fp16_2026-11-28.csv: RTF within noise at 4 and 8 threads). Not used per streaming generator chunk.
static Ort::RunOptions ShrinkingRunOptions() {
  Ort::RunOptions ro;
  ro.AddConfigEntry("memory.enable_memory_arena_shrinkage", "cpu:0");
  return ro;
}

bool Engine::RunWhole(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead,
                      std::vector<int64_t>* durOut) {
  FrontInputs f;
  MakeInputs(f, impl_->mem, ids, style, speed, hasMix_, mixAlpha_, mixBeta_, hasNoise_, noiseScale_, rng_);
  const char* outNames[2] = {"wav", "dur"};
  auto out = impl_->whole->Run(ShrinkingRunOptions(), f.names.data(), f.in.data(), f.in.size(), outNames, hasDur_ ? 2 : 1);
  const float* w = out[0].GetTensorData<float>();
  size_t n = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
  EndCut ec;  // 2026-11-28: drop the final punctuation token's frames (the end-of-sentence pop), see FindEndCut
  // ST2_NO_ENDCUT=1 (tests, 2026-11-30): no end cut; prints where it would have cut ("endcut_keep <samples after the lead trim>").
  const bool noCut = getenv("ST2_NO_ENDCUT") != nullptr;
  size_t nCut = 0;
  if (hasDur_ && durOut) durOut->assign(out[1].GetTensorData<int64_t>(), out[1].GetTensorData<int64_t>() + out[1].GetTensorTypeAndShapeInfo().GetElementCount());
  if (hasDur_ && FindEndCut(ids, out[1].GetTensorData<int64_t>(), out[1].GetTensorTypeAndShapeInfo().GetElementCount(), &ec))
    nCut = std::min(n, (size_t)ec.keep * (n / (size_t)ec.total));  // samples per duration frame = len // sum(dur), as Python
  if (nCut && !noCut) n = nCut;
  else if (n > kEndTrim) n -= kEndTrim;
  size_t s0 = trimLead ? SpeechStart(w, n) : 0;
  if (s0 == std::string::npos) s0 = 0;
  if (noCut && nCut > s0) fprintf(stderr, "endcut_keep %zu pause %lld spf %zu\n", nCut - s0, (long long)ec.pause, n / (size_t)ec.total);
  std::vector<float> y(w + s0, w + n);
  FadeIn(y.data(), y.size()); FadeOut(y.data(), y.size());
  onChunk(y.data(), y.size(), 0.0);
  return true;
}

// 2026-12-05 slow CPUs (a player's Steam Deck: over 10 s from text to voice). Measured on one (4 Zen 2 cores): the generator
// takes ~6.4 ms per 12.5 ms frame at 2 threads, and the fixed plan below (16/32, 48, 96, 192 frames, each with up to 68 frames
// of overlap) then costs 1.4-2x a single pass and holds a 6 s sentence back 1.7 s (2.5 s with a game's load). So the plan
// adapts: the generator's speed on this PC is learned from every chunk (process-wide: the models share one architecture),
// and where the fixed plan would need a hold, the chunks are sized so each is ready when the audio before it has played:
// fewer, larger chunks, down to the whole sentence at once. A PC fast enough for the fixed plan keeps it unchanged.
namespace {
constexpr double kFrameSec = (double)Engine::kHop / kSampleRate;
constexpr double kFixedFrames = 6;    // a chunk takes ~ speed * (window frames + kFixedFrames)
constexpr double kPlanMargin = 1.15;  // plans assume the generator this much slower than measured
constexpr int64_t kMinChunk = 32, kLeadGuess = 21;  // frames; the leading silence {trim} drops, before it is known
struct GenSpeed { std::mutex m; double secPerFrame = 0; };
GenSpeed& Speed() { static GenSpeed g; return g; }
double KnownSpeed() { auto& g = Speed(); std::lock_guard<std::mutex> lk(g.m); return g.secPerFrame; }
void LearnSpeed(double secPerFrame) {
  auto& g = Speed(); std::lock_guard<std::mutex> lk(g.m);
  g.secPerFrame = g.secPerFrame > 0 ? 0.7 * g.secPerFrame + 0.3 * secPerFrame : secPerFrame;
}
struct ChunkPlanner {
  int64_t F, Fe;  // frames the front made, frames to emit
  double speed;   // seconds per window frame
  int64_t Window(int64_t s, int64_t e) const {
    int64_t xe = e == Fe ? e : std::min<int64_t>(F, e + Engine::kCrossfade);
    return std::min<int64_t>(F, xe + Engine::kContext) - std::max<int64_t>(0, s - Engine::kContext);
  }
  double Cost(int64_t s, int64_t e) const { return speed * (Window(s, e) + kFixedFrames); }
  // The hold a plan needs (v[0] = 0, v[1] = the first chunk's end): time 0 = the first chunk is ready; the first `lead` frames
  // are not played. The worst lateness of a later chunk against the audio played by then.
  double Hold(const std::vector<int64_t>& v, int64_t lead) const {
    double ready = 0, worst = 0;
    for (size_t j = 1; j + 1 < v.size(); j++) {
      ready += Cost(v[j], v[j + 1]);
      worst = std::max(worst, ready - (v[j] - lead) * kFrameSec);
    }
    return worst;
  }
  // Chunks from `pos` on, each the largest that is ready in time when playback starts `hold` s after time 0, appended to *out.
  // False when one of at least kMinChunk frames can't be.
  bool Fit(int64_t pos, int64_t lead, double hold, std::vector<int64_t>* out, double* work = nullptr) const {
    double ready = 0;
    while (pos < Fe) {
      const double due = hold + (pos - lead) * kFrameSec;
      int64_t e = Fe;
      if (ready + Cost(pos, Fe) > due) {
        const int64_t window = (int64_t)((due - ready) / speed - kFixedFrames);
        e = pos + window - (pos - std::max<int64_t>(0, pos - Engine::kContext)) - Engine::kCrossfade - Engine::kContext;
        if (Fe - e < kMinChunk) e = Fe - kMinChunk;  // no tiny last chunk
        if (e - pos < kMinChunk) return false;
      }
      ready += Cost(pos, e);
      if (out) out->push_back(e);
      pos = e;
    }
    if (work) *work = ready;
    return true;
  }
  // The hold with which the rest (from `pos`) follows without a gap, and that plan appended to *out; *score = the hold plus
  // kWorkWeight of the plan's work. The least hold needs many small chunks, each with its overlap: a little more hold can
  // save much work (the next sentence is made after this one, and has to be ready when this one ends), so up to 0.4 s more
  // is taken where that scores better.
  static constexpr double kWorkWeight = 0.3;
  // floor: playback can't start sooner than this anyway (a prefetched sentence, whose turn comes later).
  double MinHold(int64_t pos, int64_t lead, std::vector<int64_t>* out, double* score = nullptr, double floor = 0) const {
    if (pos >= Fe) { if (score) *score = floor; return floor; }
    double lo = floor, hi = std::max(floor, Cost(pos, Fe) + std::max<int64_t>(0, lead - pos) * kFrameSec);  // the rest as one chunk always fits
    if (Fit(pos, lead, floor, nullptr)) hi = floor;
    else for (int i = 0; i < 12; i++) { double mid = (lo + hi) / 2; (Fit(pos, lead, mid, nullptr) ? hi : lo) = mid; }
    double best = hi, bestScore = 1e30, work = 0;
    for (int i = 0; i <= 4; i++)
      if (Fit(pos, lead, hi + 0.1 * i, nullptr, &work) && hi + 0.1 * i + kWorkWeight * work < bestScore) { best = hi + 0.1 * i; bestScore = best + kWorkWeight * work; }
    Fit(pos, lead, best, out);
    if (score) *score = bestScore;
    return best;
  }
};
}  // namespace

// Streaming, as styletts2/speed/stream/stream.py (the reference implementation it was checked against).
// live: someone hears the chunks as they come. Else (an effect voice, a short sentence's tries) the sentence is one
// chunk: no overlap to compute twice. headStart: seconds from this call before which playback can't start anyway (a prefetched
// sentence: the one before it is still playing): the plan may use that time, down to one chunk when the whole sentence fits in it.
bool Engine::RunStreaming(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead, bool live, double headStart,
                          std::vector<int64_t>* durOut) {
  const auto tCall = std::chrono::steady_clock::now();
  auto headLeft = [&] { return std::max(0.0, headStart - std::chrono::duration<double>(std::chrono::steady_clock::now() - tCall).count()); };
  FrontInputs f;
  MakeInputs(f, impl_->mem, ids, style, speed, hasMix_, mixAlpha_, mixBeta_, hasNoise_, noiseScale_, rng_);
  const char* fout[4] = {"gx", "har", "ref", "dur"};
  auto tFront = std::chrono::steady_clock::now();
  auto fr = impl_->front->Run(ShrinkingRunOptions(), f.names.data(), f.in.data(), f.in.size(), fout, hasDur_ ? 4 : 3);
  lastFrontSec_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - tFront).count();
  auto gshape = fr[0].GetTensorTypeAndShapeInfo().GetShape();  // [1, C, F]
  const int64_t C = gshape[1], F = gshape[2];
  const float* gx = fr[0].GetTensorData<float>();
  const float* har = fr[1].GetTensorData<float>();
  const size_t harLen = fr[1].GetTensorTypeAndShapeInfo().GetElementCount();
  std::vector<float> ref(fr[2].GetTensorData<float>(), fr[2].GetTensorData<float>() + fr[2].GetTensorTypeAndShapeInfo().GetElementCount());
  int64_t rshape[2] = {1, (int64_t)ref.size()};
  // 2026-11-28: end-of-sentence pop (see FindEndCut): emit only the frames before the cut, Fe of F. gx frames per duration
  // frame = F / sum(dur) (2: 600 samples per duration frame, kHop = 300). Chunks past the cut are not generated; the last
  // chunk ends at Fe, but its generator window may still read right-context frames past it (as Python's whole decoder does).
  int64_t Fe = F;
  bool endCut = false;
  EndCut ec;
  if (hasDur_ && durOut) durOut->assign(fr[3].GetTensorData<int64_t>(), fr[3].GetTensorData<int64_t>() + fr[3].GetTensorTypeAndShapeInfo().GetElementCount());
  if (hasDur_ && FindEndCut(ids, fr[3].GetTensorData<int64_t>(), fr[3].GetTensorTypeAndShapeInfo().GetElementCount(), &ec) &&
      F / ec.total > 0) {
    Fe = std::min(F, ec.keep * (F / ec.total));
    endCut = true;
  }

  // chunk plan. Fixed: [0, first), then growing chunks; no tiny last chunk. ST2_FIXED_PLAN=1 (tests): always that one.
  const int64_t firstFixed = std::min<int64_t>(trimLead ? kFirstChunkTrim : kFirstChunk, Fe);
  std::vector<int64_t> b{0, firstFixed};
  for (int64_t size = kChunk; b.back() < Fe; size = std::min<int64_t>(size * 2, kMaxChunk)) b.push_back(std::min(b.back() + size, Fe));
  if (b.size() > 3 && b[b.size() - 1] - b[b.size() - 2] < kChunk / 3) b.erase(b.end() - 2);
  const bool adapt = live && !getenv("ST2_FIXED_PLAN");
  const bool trace = getenv("ST2_TRACE") != nullptr;
  ChunkPlanner planner{F, Fe, KnownSpeed() * kPlanMargin};
  const double head = headLeft();
  if (!live) b = {0, Fe};
  else if (adapt && planner.speed > 0 && head > 0 && planner.Cost(0, Fe) <= head) b = {0, Fe};  // made before its turn: one chunk
  else if (adapt && planner.speed > 0 && (head > 0 || planner.Hold(b, trimLead ? kLeadGuess : 0) > 0.05)) {
    // The first chunk that gives the earliest gapless start at the speed learned so far; the rest is planned again once this
    // sentence's first chunk has been timed.
    const int64_t lead = trimLead ? kLeadGuess : 0;
    double fixedWork = planner.Cost(0, firstFixed);
    for (size_t j = 1; j + 1 < b.size(); j++) fixedWork += planner.Cost(b[j], b[j + 1]);
    double best = planner.Cost(0, firstFixed) + std::max(planner.Hold(b, lead), head - planner.Cost(0, firstFixed)) + ChunkPlanner::kWorkWeight * fixedWork;
    for (int64_t c = firstFixed;; c = std::min(c + 8, Fe)) {
      std::vector<int64_t> v{0, c};
      double score = 0;
      planner.MinHold(c, lead, &v, &score, std::max(0.0, head - planner.Cost(0, c)));
      const double t = (1 + ChunkPlanner::kWorkWeight) * planner.Cost(0, c) + score;  // first audio + the weighted work
      if (t < best * 0.97) { best = t; b = v; }
      if (c == Fe) break;
    }
    if (trace) fprintf(stderr, "plan: first chunk %lld of %lld frames, %zu chunks (head start %.2fs)\n", (long long)b[1], (long long)Fe, b.size() - 1, head);
  }

  const int XF = kCrossfade * kHop;
  std::vector<float> fade(XF), tail, gwin, hwin, y;
  for (int i = 0; i < XF; i++) fade[i] = 0.5f - 0.5f * std::cos(3.14159265f * i / (XF - 1));
  const char* gin[3] = {"gx", "har", "ref"};
  const char* gout = "wav";
  auto window = [&](size_t k, int64_t* a, int64_t* xe, int64_t* z) {
    int64_t s = b[k], e = b[k + 1];
    *xe = e == Fe ? e : std::min<int64_t>(F, e + kCrossfade);
    *a = std::max<int64_t>(0, s - kContext); *z = std::min<int64_t>(F, *xe + kContext);
  };
  double rate = 0;  // generator seconds per (window frame + kFixedFrames), from this sentence's first chunk
  bool started = false, firstOut = true;
  // Anti-gap hold, worked out when the first audio goes out (chunk k0, starting `from` samples in): from this CPU's
  // generator speed, when each later chunk will be ready vs how much audio will have played by then; hold the start by
  // the worst shortfall (+20%) so playback never runs dry mid-sentence.
  auto holdFor = [&](size_t k0, size_t from) {
    double ready = 0, worst = 0;
    for (size_t j = k0 + 1; j + 1 < b.size(); j++) {
      int64_t ja, jxe, jz;
      window(j, &ja, &jxe, &jz);
      ready += rate * (jz - ja + kFixedFrames);
      double played = ((b[j] - b[k0]) * (double)kHop - (double)from) / kSampleRate;
      worst = std::max(worst, ready - played);
    }
    return worst * 1.2;
  };
  for (size_t k = 0; k + 1 < b.size(); k++) {
    int64_t s = b[k], e = b[k + 1];
    bool last = e == Fe;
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
    // (a long sentence in one chunk grows the arena like a whole-model run: give that back)
    auto out = impl_->gen->Run(W > 2 * kMaxChunk ? ShrinkingRunOptions() : Ort::RunOptions{nullptr}, gin, in.data(), in.size(), &gout, 1);
    const double chunkSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (k == 0) rate = chunkSec / (W + kFixedFrames);
    if (genRan_) LearnSpeed(chunkSec / (W + kFixedFrames));  // not a model's first run: that one can be slower
    if (trace) fprintf(stderr, "chunk %zu: frames %lld window %lld made in %.3fs\n", k, (long long)(e - s), (long long)W, chunkSec);
    const float* w = out[0].GetTensorData<float>();
    size_t wn = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
    size_t y0 = (size_t)(s - a) * kHop, y1 = std::min(wn, (size_t)(xe - a) * kHop);
    y.assign(w + y0, w + y1);
    for (size_t i = 0; i < tail.size() && i < y.size(); i++) y[i] = tail[i] * (1 - fade[i]) + y[i] * fade[i];
    size_t n = last ? y.size() : std::min(y.size(), (size_t)(e - s) * kHop);  // this chunk's final samples
    if (last) {
      if (!endCut && y.size() > kEndTrim) y.resize(y.size() - kEndTrim);  // with the end cut: ends exactly at Fe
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
    // The rest planned again at the speed just measured (the PC may be busier or freer than it was), when the plan needs a hold.
    if (k == 0 && adapt && !last) {
      planner.speed = rate * kPlanMargin;
      const int64_t lead = started ? (int64_t)(from / kHop) : trimLead ? kLeadGuess : 0;
      const double floor = headLeft(), now = std::max(planner.Hold(b, lead), floor);
      if (now > 0.05) {
        std::vector<int64_t> v{0, b[1]};
        const double h = planner.MinHold(b[1], lead, &v, nullptr, floor);
        if (h < now * 0.95 || (h <= now && v.size() < b.size())) b = v;  // a shorter wait, or the same with less work
        if (trace) fprintf(stderr, "plan: hold %.2fs -> %.2fs, %zu chunks\n", now, std::min(h, now), b.size() - 1);
      }
    }
    if (last) genRan_ = true;
    if (!onChunk(y.data() + from, n - from, firstOut ? holdFor(k, from) : 0.0) || last) return true;  // stopped, or done
    firstOut = false;
  }
  return true;
}

// A sentence of under kMinSentenceLetters letters that SplitSentences could not join to another (a whole line of "Eh?"
// or "Huh?"). The models were trained on almost no one-word clips and none of a bare sound, and on such a short input
// they often run off into seconds of noise; the output is also random from run to run. So: a pause ("... ") goes in
// front, which steadies the model (garbles 10/48 -> 2/192 in tests) and is trimmed off again; a result that sounds
// longer than kShortOkSec is made again, up to kShortTries times, the shortest kept; and what is still too long is cut
// at kShortCapSec with a short fade, so a garble can never run on for seconds.
static constexpr double kShortOkSec = 1.0, kShortCapSec = 1.1;
static constexpr int kShortTries = 4;
static double SoundingSeconds(const std::vector<float>& w, size_t* first = nullptr) {
  size_t a = 0, b = w.size();
  while (a < b && std::fabs(w[a]) < 0.02f) a++;
  while (b > a && std::fabs(w[b - 1]) < 0.02f) b--;
  if (first) *first = a;
  return (b - a) / (double)kSampleRate;
}

// 2026-11-29: a sentence made only of bare interjections ("Hmm?", "Eh?", "Hmph!", "Uh..."): no model says these well yet
// (short-line top-up pilot: still nonsense on lone words, PLAN.md 2026-11-29), so a line that is only that is not spoken.
// Inside a longer sentence (SplitSentences joins them) they are spoken as usual. Real one-word replies (Yes. Aye! Indeed.) are;
// not a lone Hey! (2026-11-30: weird on every pilot take, same eɪ vowel as Eh?).
// 2026-12-09 (owner: "'hey' is completely silent"): Hey is spoken again, as an ordinary short word. With the carrier route
// (SynthesizeInContext, 2026-12-05) "Hey" / "Hey!" / "Hey." came out right 14 of 15 on 5 shipped voices (Whisper).
static bool BareInterjectionsOnly(const std::string& s) {
  static const std::regex word("h+m+|m+h*m+|hmph|hr+m+|gr+|sh+|pf+t*|eh+|uh+|huh+|oh+|ah+|er+m?|um+|ugh+|heh+|ha+|bah|tsk|aha|ahem|phew|psst|meh",
                               std::regex::icase | std::regex::ECMAScript);
  int words = 0; std::string w;
  auto done = [&]() { if (w.empty()) return true; words++; bool ok = std::regex_match(w, word); w.clear(); return ok; };
  for (unsigned char ch : s) {
    if (std::isalpha(ch)) w += (char)ch;
    else if (std::isdigit(ch) || ch >= 0x80) return false;
    else if (!done()) return false;
  }
  return done() && words > 0;
}

// 2026-11-30: bare interjections that ARE spoken alone with the speaker's short style on an Interj model: the ones in the
// short-line training set (voicepack-v2/text/short_lines.txt) that sound right. Not Eh? and Shh! (owner: bad on every
// checkpoint, short_style2 page 2026-11-30), nor Mhm (bad 5/5, engine_short page), nor the untrained Pfft, Psst, Ahem, Meh, Hrm. PLAN.md 2026-11-30.
static bool SpokenBare(const std::string& s) {
  static const std::regex word("h+m+|mm+|hmph|gr+|uh+|huh+|oh+|ah+|er+m?|um+|ugh+|heh+|ha+|bah|tsk|aha|phew",
                               std::regex::icase | std::regex::ECMAScript);
  std::string w;
  for (unsigned char ch : s) {
    if (std::isalpha(ch)) { w += (char)ch; continue; }
    if (!w.empty() && !std::regex_match(w, word)) return false;
    w.clear();
  }
  return w.empty() || std::regex_match(w, word);
}

bool Engine::SynthesizeShort(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                             std::string* err, const std::string& voice) {
  std::vector<int64_t> ids = Tokenize(Phonemize("... " + sentence, voice));
  if (ids.size() < 2) return true;
  if (ids.size() > 510) ids.resize(510);  // PL-BERT position limit (few ASCII letters, but many others: a long non-English line)
  std::vector<float> best;
  double bestLen = 1e9;
  std::lock_guard<std::mutex> lk(runMutex_);
  try {
    for (int attempt = 0; attempt < kShortTries; attempt++) {
      std::vector<float> pcm;
      // 2026-12-01: the streaming pair has no whole-sentence session (RunWhole on it crashed the engine at its "Hi." warm-up).
      auto collect = [&pcm](const float* p, size_t n, double) { pcm.insert(pcm.end(), p, p + n); return true; };
      if (!(streaming_ ? RunStreaming(ids, style, speed, collect, true, false, 0) : RunWhole(ids, style, speed, collect, true)))
        return false;
      double len = SoundingSeconds(pcm);
      if (len < bestLen) { bestLen = len; best.swap(pcm); }
      if (bestLen <= kShortOkSec) break;
    }
  } catch (const std::exception& e) {
    *err = std::string("onnxruntime: ") + e.what();
    return false;
  }
  size_t first = 0;
  if (SoundingSeconds(best, &first) > kShortCapSec) {
    size_t end = std::min(best.size(), first + (size_t)(kShortCapSec * kSampleRate)), fade = kSampleRate * 8 / 100;
    best.resize(end);
    for (size_t i = 0; i < fade && i < end; i++) best[end - 1 - i] *= (float)i / fade;
  }
  return best.empty() || onChunk(best.data(), best.size(), 0);
}

// 2026-12-09: every sentence ends in punctuation. Without it a short one ("Hi", "I see") had no token to cut at and was said
// alone instead of with the carrier (engine test page, 5 voices: "Hi" / "Yes" / "Go" wrong 11 of 15, up to 5 s of noise; with a
// full stop 44 of 45 right), and a long one ended early with a click (owner: "'shhhh! I hear someone' without the ending period,
// I hear a slight click"; 0.4-0.7 s shorter, last word clipped on 2 of 8): the end cut works on the final punctuation token.
// So a sentence with none gets a full stop; closing quotes and brackets after the last word are looked past, not counted.
// ST2_NO_ADD_STOP=1 (tests): the old way.
static std::string WithEndStop(const std::string& in) {
  if (getenv("ST2_NO_ADD_STOP")) return in;
  std::string s = in;
  while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
  size_t e = s.size();
  auto ends = [&](const char* x) { size_t n = strlen(x); return e >= n && s.compare(e - n, n, x) == 0; };
  for (;;) {  // look past closers: " ' ) ] } and the curly quotes / guillemet
    if (e && strchr("\"')]}", s[e - 1])) { e--; continue; }
    if (ends("\xE2\x80\x9D") || ends("\xE2\x80\x99")) { e -= 3; continue; }
    if (ends("\xC2\xBB")) { e -= 2; continue; }
    break;
  }
  if (!e || strchr(".!?,;:", s[e - 1]) || ends("\xE2\x80\xA6")) return s;
  return s + ".";
}

bool Engine::Synthesize(const std::string& sentenceIn, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                        std::string* err, const std::string& voice, bool trimLead, bool shortStyle, bool live, double headStart) {
  const std::string sentence = WithEndStop(sentenceIn);
  // Nothing speakable (e.g. the addon's "." preload ping that makes SAPI load a voice's model early): no audio at all,
  // so the ping doesn't hold up WoW's speech queue (it used to render ~0.9 s of near-silence).
  if (std::none_of(sentence.begin(), sentence.end(), [](char ch) { return std::isalnum((unsigned char)ch) || (unsigned char)ch >= 0x80; }))
    return true;
  int letters = 0;
  for (unsigned char c : sentence) letters += std::isalnum(c) ? 1 : 0;
  // A lone line of bare interjections is not spoken on a model without the Interj marker (BareInterjectionsOnly).
  // ST2_SPEAK_BARE=1 (tests): speak them all.
  // 2026-12-09: on an Interj model they are all spoken, through the carrier route below with the style given (the short style
  // for the ones SpokenBare lists, as before). Heard on the engine test page with the mute off: Eh? Mhm. Psst! Meh. Ahem. sound
  // good; Shh did not until the table said it as "shush" (InterjIpa).
  if (letters < kMinSentenceLetters && BareInterjectionsOnly(sentence) && !getenv("ST2_SPEAK_BARE") && !interj_)
    return true;
  // (Not a long line with few ASCII letters, e.g. one in another script: that is no short sentence, and four tries of it take long.)
  // ST2_V2SHORT=1 (2026-12-05 short-sentence check): the v2 (interj) models take short sentences through SynthesizeShort too.
  if (letters < kMinSentenceLetters && (!interj_ || getenv("ST2_V2SHORT")) && sentence.size() < 64) return SynthesizeShort(sentence, style, speed, onChunk, err, voice);
  // 2026-12-05 short-sentence check (voicepack-v2/short_check*.py, 27 voices x 22 sentences, Whisper): a lone short sentence on the
  // v2 models is often garbled ('Sit, sit.' -> 'Z said' 31% right, 'Hurry!' 72%, 'Hello!' 76%); said joined to the next sentence it is
  // right 95% of the time. So it is said with a carrier sentence after it and cut at its own end: it keeps its own piece, pause and
  // style. ST2_NO_CONTEXT=1 (tests): the old way.
  if (letters < kMinSentenceLetters && interj_ && sentence.size() < 64 && !getenv("ST2_NO_CONTEXT")) {
    std::lock_guard<std::mutex> lk(runMutex_);
    try {
      return SynthesizeInContext(sentence, style, speed, onChunk, voice, trimLead, live, headStart);
    } catch (const std::exception& e) {
      *err = std::string("onnxruntime: ") + e.what();
      return false;
    }
  }
  std::vector<int64_t> ids = Tokenize(Phonemize(sentence, voice, interj_));
  if (getenv("ST2_DEBUG_PHON")) fprintf(stderr, "phon[%s]: %s\n", interj_ ? "interj" : "espeak", Phonemize(sentence, voice, interj_).c_str());
  if (ids.size() < 2) return true;
  if (ids.size() > 510) ids.resize(510);  // PL-BERT position limit
  std::lock_guard<std::mutex> lk(runMutex_);
  try {
    return streaming_ ? RunStreaming(ids, style, speed, onChunk, trimLead, live, headStart) : RunWhole(ids, style, speed, onChunk, trimLead);
  } catch (const std::exception& e) {
    *err = std::string("onnxruntime: ") + e.what();
    return false;
  }
}

// The carrier: plain, calm, and long enough that the model says the short sentence as the start of a line, not as all of it.
// ST2_CARRIER (tests) replaces it.
static const char* kCarrier = "And that is all I have to say about it.";
bool Engine::SynthesizeInContext(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                                 const std::string& voice, bool trimLead, bool live, double headStart) {
  static const int64_t space = Symbols().at(U' ');
  static const std::vector<int64_t> punct = [] {
    std::vector<int64_t> v;
    for (char32_t ch : std::u32string(U".!?,;:…")) v.push_back(Symbols().at(ch));
    return v;
  }();
  std::vector<int64_t> head = Tokenize(Phonemize(sentence, voice, interj_));
  if (head.size() < 2) return true;
  std::vector<int64_t> tail = Tokenize(Phonemize(getenv("ST2_CARRIER") ? getenv("ST2_CARRIER") : kCarrier, voice, interj_));
  // The cut needs the model's durations and a head that ends in punctuation (FindEndCut); otherwise the head alone, the old way.
  if (!hasDur_ || head.size() < 3 || tail.size() < 2 || std::find(punct.begin(), punct.end(), head.back()) == punct.end())
    return streaming_ ? RunStreaming(head, style, speed, onChunk, trimLead, live, headStart) : RunWhole(head, style, speed, onChunk, trimLead);
  std::vector<int64_t> ids = head;
  ids.push_back(space);
  ids.insert(ids.end(), tail.begin() + 1, tail.end());  // tail[0] is the leading pad
  if (ids.size() > 510) ids.resize(510);
  // All of it is generated, then cut: generating only up to the cut (the carrier's frames as 32 frames of right context, or as all of
  // it with the head in chunks) was worse (owner's voices, 6 x 6 sentences x 6 takes, Whisper exact: 69% / 85% vs 92%; today 51%), and
  // a shorter carrier too ('So be it.' 74%, 'And that is all there is.' 88%). Costs the carrier's render before the first audio
  // (~0.5 s on an 8-thread desktop) on a line that opens with a short sentence; later ones are made while the one before plays.
  std::vector<float> pcm; std::vector<int64_t> dur;
  auto collect = [&pcm](const float* p, size_t n, double) { pcm.insert(pcm.end(), p, p + n); return true; };
  if (!(streaming_ ? RunStreaming(ids, style, speed, collect, false, false, 0, &dur) : RunWhole(ids, style, speed, collect, false, &dur))) return false;
  EndCut ec;
  if (dur.size() != ids.size() || !FindEndCut(head, dur.data(), head.size(), &ec))  // (not expected: checked above)
    return streaming_ ? RunStreaming(head, style, speed, onChunk, trimLead, live, headStart) : RunWhole(head, style, speed, onChunk, trimLead);
  size_t n = std::min(pcm.size(), (size_t)ec.keep * 600);  // 600 samples per duration frame (pcm has lost its own end cut, so not pcm/sum)
  if (getenv("ST2_DEBUG_CONTEXT")) fprintf(stderr, "context: kept %.2fs of %.2fs (head %zu tokens)\n", n / (double)kSampleRate, pcm.size() / (double)kSampleRate, head.size());
  size_t s0 = trimLead ? SpeechStart(pcm.data(), n) : 0;
  if (s0 == std::string::npos) s0 = 0;
  std::vector<float> y(pcm.begin() + s0, pcm.begin() + n);
  FadeIn(y.data(), y.size()); FadeOut(y.data(), y.size());
  return y.empty() || onChunk(y.data(), y.size(), 0.0);
}

std::string Engine::EndProfiling() {
  if (!getenv("ST2_PROFILE") || !impl_) return {};
  Ort::Session* s = impl_->whole ? impl_->whole.get() : impl_->front.get();
  if (!s) return {};
  Ort::AllocatorWithDefaultOptions a;
  return s->EndProfilingAllocated(a).get();
}

bool Engine::Synthesize(const std::string& sentence, const std::vector<float>& style, float speed,
                        std::vector<float>* pcm, std::string* err, const std::string& voice, bool shortStyle) {
  pcm->clear();
  return Synthesize(sentence, style, speed, [pcm](const float* p, size_t n, double) { pcm->insert(pcm->end(), p, p + n); return true; },
                    err, voice, false, shortStyle, false, 0);
}

// ---- Model cache (2026-11-28: idle models are unloaded) ----
// `loaded` holds a strong reference to each cached model, with its last use. `alive` lists every engine that has not
// finished being destroyed: a line being spoken or a prefetch job holds its own shared_ptr, so an evicted model that is
// still held is put back rather than loaded a second time, and one whose destructor is still running (its weak_ptr has
// expired, the entry is still there) is waited for, so two copies of a model are never in memory at once. Each engine's
// deleter erases its own `alive` entry once it has freed everything, on whichever thread dropped the last reference.
// Loads run outside the mutex (a ~1.2 s load must not stall Speak calls on models already loaded); `loading` makes a
// second request for the same path wait for the first load instead of loading it again. MaxModels is a hard cap on
// cached + loading models: room is made (and the memory released) before a new load starts, and loads past the cap
// wait. A model evicted while a line still holds it stays in memory until that line ends; eviction prefers models
// nobody holds, so this only happens when every candidate is in use.
namespace {
using Clock = std::chrono::steady_clock;
struct CacheEntry { std::shared_ptr<Engine> eng; Clock::time_point lastUse; };
struct AliveEntry { std::weak_ptr<Engine> eng; uint64_t id; };
struct ModelCache {
  std::mutex m;
  std::condition_variable cv;
  std::map<std::string, CacheEntry> loaded;
  std::map<std::string, AliveEntry> alive;
  std::set<std::string> loading;
  std::vector<std::string> evictions;  // for the log, taken by TakeEvictions
  uint64_t nextId = 1;
  int maxLoaded = 0;     // 0 = unlimited
  double idleSec = 0;    // 0 = never unload for idleness
};
// Never destroyed: an engine's deleter uses the cache, and at process exit it would otherwise run after the cache (and
// after the ONNX Runtime environment) had been torn down. The OS reclaims everything at exit anyway.
ModelCache& Cache() { static ModelCache* c = new ModelCache; return *c; }

std::string BaseName(const std::string& p) { return p.substr(p.find_last_of("\\/") + 1); }
double Since(Clock::time_point a, Clock::time_point now) { return std::chrono::duration<double>(now - a).count(); }

// The engine's deleter: frees the model, gives the memory back, then tells waiting loads that this copy is gone. Runs on
// the thread that dropped the last shared_ptr (never with c.m held: the cache only drops references after unlocking).
// On Windows the freed pages return to the OS by themselves (measured: 4 models 2934 -> 40 MB working set); glibc keeps
// freed heap in its arenas (2334 -> 1747 MB), so trim it there.
void DestroyEngine(const std::string& path, uint64_t id, Engine* p) {
  delete p;
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
  ModelCache& c = Cache();
  std::lock_guard<std::mutex> lk(c.m);
  auto it = c.alive.find(path);
  if (it != c.alive.end() && it->second.id == id) c.alive.erase(it);
  c.cv.notify_all();
}

// Caller holds c.m. Moves the evicted engine into *drop, to be released after the mutex is unlocked.
void Evict(ModelCache& c, std::map<std::string, CacheEntry>::iterator it, const char* reason, Clock::time_point now,
           std::vector<std::shared_ptr<Engine>>* drop) {
  char b[96]; snprintf(b, sizeof b, " (%s, unused for %.0fs)", reason, Since(it->second.lastUse, now));
  c.evictions.push_back(BaseName(it->first) + b);
  drop->push_back(std::move(it->second.eng));
  c.loaded.erase(it);
}
// Only the cache holds it (exact under c.m: other references are only ever copied from `loaded` under c.m), so evicting
// it really frees its memory.
bool Unheld(const CacheEntry& e) { return e.eng.use_count() == 1; }
// Evicts while cached + loading models exceed maxLoaded, never `keep` (the model just requested). The least recently
// used model nobody else holds goes first; a model in use (its memory stays until its line ends) only when all are.
void EvictOverCap(ModelCache& c, const std::string& keep, Clock::time_point now, std::vector<std::shared_ptr<Engine>>* drop) {
  while (c.maxLoaded > 0 && (int)(c.loaded.size() + c.loading.size()) > c.maxLoaded) {
    auto lru = c.loaded.end(), lruFree = c.loaded.end();
    for (auto it = c.loaded.begin(); it != c.loaded.end(); ++it) {
      if (it->first == keep) continue;
      if (lru == c.loaded.end() || it->second.lastUse < lru->second.lastUse) lru = it;
      if (Unheld(it->second) && (lruFree == c.loaded.end() || it->second.lastUse < lruFree->second.lastUse)) lruFree = it;
    }
    if (lruFree != c.loaded.end()) Evict(c, lruFree, "LRU", now, drop);
    else if (lru != c.loaded.end()) Evict(c, lru, "LRU, in use: freed when its line ends", now, drop);
    else break;
  }
}
// An evicted engine whose destructor is still running (its memory is not back yet).
bool AnyDying(const ModelCache& c) {
  for (const auto& kv : c.alive) if (kv.second.eng.expired()) return true;
  return false;
}
// Drops the evicted engines' cache references (the caller has unlocked the mutex). The last reference runs
// DestroyEngine: here, unless a running line still holds one.
void Release(std::vector<std::shared_ptr<Engine>>* drop) { drop->clear(); }
}  // namespace

std::shared_ptr<Engine> GetSharedEngine(const std::string& modelPath, int threads, std::string* err, std::string* note,
                                        bool allowStreaming, bool* loaded) {
  if (loaded) *loaded = false;
  ModelCache& c = Cache();
  std::vector<std::shared_ptr<Engine>> drop;  // evicted engines: released after the mutex, below
  std::shared_ptr<Engine> e;
  uint64_t id = 0;
  {
    std::unique_lock<std::mutex> lk(c.m);
    for (;;) {
      Clock::time_point now = Clock::now();
      auto it = c.loaded.find(modelPath);
      if (it != c.loaded.end()) { it->second.lastUse = now; return it->second.eng; }
      auto al = c.alive.find(modelPath);
      if (al != c.alive.end()) {
        if ((e = al->second.eng.lock())) {  // evicted but still in use: put the same engine back
          c.loaded[modelPath] = {e, now};
          EvictOverCap(c, modelPath, now, &drop);
          break;
        }
        c.cv.wait(lk);  // the old copy is still being destroyed: wait until its memory is back
        continue;
      }
      if (c.loading.count(modelPath) || (c.maxLoaded > 0 && ((int)c.loading.size() >= c.maxLoaded || AnyDying(c)))) {
        c.cv.wait(lk);  // another thread is loading this model, the cap is taken up by loads, or an unloaded model is
        continue;       // still being freed (tens of ms): wait for them, so the new load never adds to their memory
      }
      c.loading.insert(modelPath);
      id = c.nextId++;
      EvictOverCap(c, modelPath, now, &drop);  // make room before loading, so RAM never holds MaxModels+1 models
      break;
    }
  }
  Release(&drop);  // unloads happen here, outside the mutex (and, for a new load, before it starts)
  if (!e) {
    bool ok = false;
    try {
      e = std::shared_ptr<Engine>(new Engine, [modelPath, id](Engine* p) { DestroyEngine(modelPath, id, p); });
      ok = e->Load(modelPath, threads, err, note, allowStreaming);
      // 2026-12-13: no warm-up sentence after the load any more. It paid a model's slow first run (~1 s once) at load; that
      // cost is gone now (not pinned down why; the .ort loading era): without it a voice is ready ~0.4 s sooner on the Deck
      // (0.1 s on a PC) and its first line starts ~0.04 s later on average (st2host through Proton, 3 models x 2 rounds).
    } catch (const std::exception& ex) {
      *err = std::string("model load: ") + ex.what();
      ok = false;
    }
    if (!ok) e.reset();  // a failed load is freed before the lock (its deleter takes c.m)
    std::lock_guard<std::mutex> lk(c.m);
    c.loading.erase(modelPath);
    c.cv.notify_all();
    if (e) {
      Clock::time_point now = Clock::now();
      c.loaded[modelPath] = {e, now};
      c.alive[modelPath] = {e, id};
      EvictOverCap(c, modelPath, now, &drop);  // only if a held model was put back while this one loaded
      if (loaded) *loaded = true;
    }
  }
  Release(&drop);
  return e;
}

void SetModelCachePolicy(int maxLoaded, double idleSec) {
  ModelCache& c = Cache();
  std::lock_guard<std::mutex> lk(c.m);
  c.maxLoaded = std::max(0, maxLoaded);
  c.idleSec = std::max(0.0, idleSec);
  c.cv.notify_all();  // a raised cap can let a waiting load start
}

void TrimModelCache() {
  ModelCache& c = Cache();
  std::vector<std::shared_ptr<Engine>> drop;
  {
    std::lock_guard<std::mutex> lk(c.m);
    Clock::time_point now = Clock::now();
    if (c.idleSec > 0)
      for (auto it = c.loaded.begin(); it != c.loaded.end();) {
        auto next = std::next(it);
        // A model still held (a prefetch job queued on it) is left for a later pass, when unloading it frees memory.
        if (Since(it->second.lastUse, now) > c.idleSec && Unheld(it->second)) Evict(c, it, "idle", now, &drop);
        it = next;
      }
    EvictOverCap(c, std::string(), now, &drop);  // a lowered cap
  }
  Release(&drop);
}

std::vector<std::string> TakeEvictions() {
  ModelCache& c = Cache();
  std::lock_guard<std::mutex> lk(c.m);
  std::vector<std::string> r;
  r.swap(c.evictions);
  return r;
}

int LoadedModelCount() {
  ModelCache& c = Cache();
  std::lock_guard<std::mutex> lk(c.m);
  return (int)c.loaded.size();
}

int AliveModelCount() {
  ModelCache& c = Cache();
  std::lock_guard<std::mutex> lk(c.m);
  return (int)c.alive.size();  // includes one still being destroyed
}

double ProcessWorkingSetMB() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX pmc{}; pmc.cb = sizeof(pmc);
  return K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)) ? pmc.WorkingSetSize / 1048576.0 : -1;
#else
  long size = 0, resident = 0;
  FILE* f = fopen("/proc/self/statm", "r");
  if (!f) return -1;
  int n = fscanf(f, "%ld %ld", &size, &resident);
  fclose(f);
  return n == 2 ? resident * (double)sysconf(_SC_PAGESIZE) / 1048576.0 : -1;
#endif
}

double ProcessPrivateMB() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX pmc{}; pmc.cb = sizeof(pmc);
  return K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)) ? pmc.PrivateUsage / 1048576.0 : -1;
#else
  // Resident anonymous memory (statm resident - shared): the heap and other private pages actually in RAM.
  long size = 0, resident = 0, shared = 0;
  FILE* f = fopen("/proc/self/statm", "r");
  if (!f) return -1;
  int n = fscanf(f, "%ld %ld %ld", &size, &resident, &shared);
  fclose(f);
  return n == 3 ? (resident - shared) * (double)sysconf(_SC_PAGESIZE) / 1048576.0 : -1;
#endif
}

}  // namespace st2
