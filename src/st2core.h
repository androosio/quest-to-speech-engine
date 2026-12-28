// StyleTTS2 runtime core: text -> espeak-ng IPA -> token ids -> ONNX (onnxruntime C++ API) -> 24 kHz float PCM.
// Platform-neutral; used by the Windows SAPI5 engine (st2sapi.cpp) and the Linux/Windows test CLI (st2say.cpp).
// Mirrors the Python pipeline in styletts2/phase0b.py + bench_onnx.py: phonemizer(en-us, preserve_punctuation,
// with_stress) -> nltk word_tokenize (punctuation split off as separate tokens) -> TextCleaner ids, 0 prepended.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace st2 {

constexpr int kSampleRate = 24000;
constexpr int kStyleDim = 256;

// Windows: load st2_onnxruntime.dll from `dir` (no-op elsewhere). Call before Engine::Load.
bool InitRuntime(const std::string& dir, std::string* err);

// Writes <onnx> in onnxruntime's own format (.ort, "basic" optimisation level) to <out>. A model with <model>.ort beside
// <model>.onnx loads from it without the per-machine cache. Call InitRuntime first.
bool SaveOrtModel(const std::string& onnx, const std::string& out, std::string* err);

// Text front end (espeak-ng is process-global and not thread-safe; calls are serialised internally).
bool InitEspeak(const std::string& dataDir, std::string* err);
// phonemizer-equivalent, tokenized. interj (2026-11-29): interjections espeak spells out (Hm, Mm, Hmph, Grr, Shh, Pfft...)
// get fixed IPA, as styletts2/interj.py; only for models trained with that table (short-line top-up, <model>.interj).
std::string Phonemize(const std::string& utf8Text, const std::string& voice = "en-us", bool interj = false);
// 2026-11-30: a line made only of bare interjections the model says well alone ("Hmm?", "Huh?", "Ugh."; SpokenBare in
// st2core.cpp). On an Interj model it gets the speaker's short style (<N>_short.bin) when there is one; every other line,
// however short, uses the calm style (owner blind tests 2026-11-30: the short style is duller on real words).
bool LoneShort(const std::string& sentence);
// 2026-12-28: the leading silence cut from audio made without trimLead (a prefetched sentence, or one chunk of it), as
// trimLead does: it then starts 25 ms before the first sound, faded in. Returns the samples dropped; npos, and *pcm as it
// was, when there is no sound in it.
size_t TrimLead(std::vector<float>* pcm);
// 2026-12-05 (players: 'shouted lines are too tame'; ShoutBlend went 50 -> 20 on 2026-11-30 because quest text full of "!" sounded
// like two people): the share of the shout style for a sentence. Not ending in '!': 0. A plain exclaimed sentence: base (ShoutBlend).
// A clear shout: strong, when the sentence is 4 words or fewer ("Run!", "Get down!", "To arms!"), has an ALL-CAPS word of 2+ letters
// ("RUN!", "ADVENTURER!"; not "I", "OK") or "!!"; a short one opening with a greeting, thanks, praise or reply word
// ("Welcome, welcome!", "Thank you!", "I'm OK!") stays at base.
float ShoutShare(const std::string& sentence, float base, float strong);
std::vector<int64_t> Tokenize(const std::string& phonemes);       // TextCleaner ids with leading 0
std::vector<std::string> SplitSentences(const std::string& text);  // streaming units (long ones split at commas)

bool LoadStyle(const std::string& path, std::vector<float>* style, std::string* err);  // raw float32[256]

// Receives synthesised audio as it is produced (24 kHz float). Return false to stop the sentence early.
// holdSec (first chunk of a streamed sentence only, else 0): start playing it no sooner than this long after it
// arrives, or later chunks would not be ready in time on this CPU (a gap mid-sentence is worse than a later start).
using ChunkFn = std::function<bool(const float* pcm, size_t n, double holdSec)>;

class Engine {
 public:
  ~Engine();
  // threads: onnxruntime intra-op threads. Streaming: when <model>.front.onnx and <model>.gen.onnx exist beside
  // <model>.onnx (split by styletts2/speed/stream/split.py), the engine streams: the front graph (text, durations, F0,
  // energy, the harmonic source) runs once over the whole sentence, so timing and intonation are unchanged, then the
  // HiFi-GAN generator (most of the cost) runs over chunks of frames and each chunk is handed out as soon as it is ready.
  // Otherwise the whole model runs in one pass. *note says which.
  bool Load(const std::string& modelPath, int threads, std::string* err, std::string* note = nullptr, bool allowStreaming = true);
  // One sentence -> 24 kHz float PCM, chunk by chunk through onChunk. speed > 1 is faster. Thread-safe (one run at a time).
  // trimLead: drop the model's leading silence (~0.2 s before every sentence; Piper has ~0.02 s), keeping 25 ms before
  // the first sound: for the first sentence of a line, where it is pure waiting.
  // shortStyle (2026-11-30): `style` is the speaker's SHORT style (<N>_short.bin, mean style of its short training clips;
  // the caller passes it for a LoneShort sentence on an Interj model). Only then is a lone bare interjection spoken, and
  // only one the model was trained on that sounds right (see SpokenBare in st2core.cpp); without it every lone bare one is silent.
  // live (2026-12-05): the chunks are heard as they come. False (the caller collects the sentence first, e.g. for an effect):
  // a streaming model makes it in one chunk, which is less work. headStart: seconds until playback could start at the
  // earliest (a prefetched sentence, while the one before it plays): the chunks are planned to be ready from then on.
  bool Synthesize(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                  std::string* err, const std::string& voice = "en-us", bool trimLead = false, bool shortStyle = false, bool live = true,
                  double headStart = 0);
  // Whole sentence into *pcm (tests): nobody hears it as it is made, so a streaming model makes it in one chunk.
  bool Synthesize(const std::string& sentence, const std::vector<float>& style, float speed,
                  std::vector<float>* pcm, std::string* err, const std::string& voice = "en-us", bool shortStyle = false);
  bool Streaming() const { return streaming_; }
  // 2026-11-29: the model was trained on short lines with the interjection table (<model>.interj beside <model>.onnx, or env
  // ST2_INTERJ=1): its phonemes use the table and a lone short sentence is synthesised as is (no SynthesizeShort stopgap).
  bool Interj() const { return interj_; }
  // Diagnostics (2026-11-28): with env ST2_PROFILE=<file prefix> set before Load, onnxruntime profiles every node; this
  // writes the profile JSON and returns its path (empty when not profiling).
  std::string EndProfiling();
  double LastFrontSec() const { return lastFrontSec_; }  // front-graph time of the last streamed sentence (diagnostics)
  // Share of the text-predicted (diffusion) style: alpha = timbre, beta = prosody. 0.3 / 0.7 = the renders the user liked.
  void SetMix(float alpha, float beta) { mixAlpha_ = alpha; mixBeta_ = beta; }
  // 2026-12-05 expressiveness test: scale of the diffusion's starting noise (1 = plain N(0,1)), and a fixed seed for it (the
  // graphs have random ops of their own, so a seeded take is still not repeatable).
  void SetNoiseScale(float s) { noiseScale_ = s; }
  void Seed(uint32_t s) { rng_.seed(s); }

  // Streaming chunk plan, in generator frames (1 frame = 300 samples = 12.5 ms): the first chunk is small for a fast
  // start, then chunks grow so the overlap costs less. kContext frames each side give the convolutions their receptive
  // field and the InstanceNorm layers a wider span (32: the user heard 8 as slightly worse on "sheep"); chunk joins are
  // crossfaded over kCrossfade frames.
  static constexpr int kFirstChunkTrim = 32;  // first chunk when trimming: covers the leading silence (~17-21 frames)
  static constexpr int kFirstChunk = 16, kChunk = 48, kMaxChunk = 192, kContext = 32, kCrossfade = 4, kHop = 300;

 private:
  bool SynthesizeShort(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                       std::string* err, const std::string& voice);
  bool RunWhole(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead,
                std::vector<int64_t>* durOut = nullptr);
  bool RunStreaming(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead, bool live, double headStart,
                    std::vector<int64_t>* durOut = nullptr);  // durOut: the per-token durations (SynthesizeInContext)
  // 2026-12-05: a short sentence on a v2 model, said with a carrier sentence after it and cut at its own end (see st2core.cpp).
  bool SynthesizeInContext(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                           const std::string& voice, bool trimLead, bool live, double headStart);
  struct Impl;
  std::unique_ptr<Impl> impl_;
  bool hasNoise_ = false, hasMix_ = false, streaming_ = false;
  bool interj_ = false;
  bool genRan_ = false;  // the streaming generator has run once (its first run is slow and not a measure of this PC's speed)
  bool hasDur_ = false;  // 2026-11-28: the graph also outputs per-token durations "dur" (models exported since then)
  double lastFrontSec_ = 0;
  float mixAlpha_ = 0.3f, mixBeta_ = 0.7f, noiseScale_ = 1.f;
  std::mutex runMutex_;
  std::mt19937 rng_{std::random_device{}()};
};

}  // namespace st2
namespace Ort { struct SessionOptions; }
namespace st2 {
// st2ops.cpp: the fused-activation custom ops the "_rt" generator graphs use.
void AddCustomOps(Ort::SessionOptions& so);

// One shared engine per model path (the model is ~410 MB on disk, ~650 MB loaded; SAPI creates an engine object per
// voice/instance). Call it on every use: a cache hit is a map lookup that also marks the model as recently used.
// *loaded (optional) is set to true when this call loaded the model (a first load or a reload after an eviction).
// Unloading (2026-11-28): the cache keeps at most `maxLoaded` models and drops ones idle longer than `idleSec` (see
// SetModelCachePolicy). The cap counts loads in progress, and room is made before a load starts, so a new model never
// sits beside MaxModels others; loads past the cap wait. An evicted model's memory goes back when the last shared_ptr
// to it drops (that thread runs the deleter, which also trims the glibc heap on Linux), so a caller that holds one (a
// line being spoken) is never cut off. Eviction prefers models nobody holds. A model still held is put back rather than
// loaded twice, and a request for a model whose destructor is still running waits for it, so a model is never in memory
// twice.
std::shared_ptr<Engine> GetSharedEngine(const std::string& modelPath, int threads, std::string* err, std::string* note = nullptr,
                                        bool allowStreaming = true, bool* loaded = nullptr);
// maxLoaded: models kept loaded, least recently used evicted first (0 = unlimited). idleSec: TrimModelCache unloads
// models unused for longer than this (0 = never). Default: unlimited, never (the old behaviour).
void SetModelCachePolicy(int maxLoaded, double idleSec);
// Unloads the models idle longer than idleSec and not held by a running line or queued job (and any over a lowered
// cap). Call it periodically.
void TrimModelCache();
// The models unloaded since the last call, for the log: "<model file> (<LRU|idle>, unused for <s>s)".
std::vector<std::string> TakeEvictions();
int LoadedModelCount();  // models in the cache
int AliveModelCount();   // models still in memory (cached, evicted but held by a running line, or being destroyed)
// This process's memory in MB: working set (RAM in use) and private bytes (Windows commit charge; Linux: resident
// anonymous memory). -1 when unavailable.
double ProcessWorkingSetMB();
double ProcessPrivateMB();

}  // namespace st2
