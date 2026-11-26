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

// Text front end (espeak-ng is process-global and not thread-safe; calls are serialised internally).
bool InitEspeak(const std::string& dataDir, std::string* err);
std::string Phonemize(const std::string& utf8Text, const std::string& voice = "en-us");  // phonemizer-equivalent, tokenized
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
  bool Synthesize(const std::string& sentence, const std::vector<float>& style, float speed, const ChunkFn& onChunk,
                  std::string* err, const std::string& voice = "en-us", bool trimLead = false);
  // Whole sentence into *pcm (warm-up, tests).
  bool Synthesize(const std::string& sentence, const std::vector<float>& style, float speed,
                  std::vector<float>* pcm, std::string* err, const std::string& voice = "en-us");
  bool Streaming() const { return streaming_; }
  double LastFrontSec() const { return lastFrontSec_; }  // front-graph time of the last streamed sentence (diagnostics)
  // Share of the text-predicted (diffusion) style: alpha = timbre, beta = prosody. 0.3 / 0.7 = the renders the user liked.
  void SetMix(float alpha, float beta) { mixAlpha_ = alpha; mixBeta_ = beta; }

  // Streaming chunk plan, in generator frames (1 frame = 300 samples = 12.5 ms): the first chunk is small for a fast
  // start, then chunks grow so the overlap costs less. kContext frames each side give the convolutions their receptive
  // field and the InstanceNorm layers a wider span (32: the user heard 8 as slightly worse on "sheep"); chunk joins are
  // crossfaded over kCrossfade frames.
  static constexpr int kFirstChunkTrim = 32;  // first chunk when trimming: covers the leading silence (~17-21 frames)
  static constexpr int kFirstChunk = 16, kChunk = 48, kMaxChunk = 192, kContext = 32, kCrossfade = 4, kHop = 300;

 private:
  bool RunWhole(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead);
  bool RunStreaming(const std::vector<int64_t>& ids, const std::vector<float>& style, float speed, const ChunkFn& onChunk, bool trimLead);
  struct Impl;
  std::unique_ptr<Impl> impl_;
  bool hasNoise_ = false, hasMix_ = false, streaming_ = false;
  double lastFrontSec_ = 0;
  float mixAlpha_ = 0.3f, mixBeta_ = 0.7f;
  std::mutex runMutex_;
  std::mt19937 rng_{std::random_device{}()};
};

}  // namespace st2
namespace Ort { struct SessionOptions; }
namespace st2 {
// st2ops.cpp: the fused-activation custom ops the "_rt" generator graphs use.
void AddCustomOps(Ort::SessionOptions& so);

// One shared engine per model path (the model is ~430 MB; SAPI creates an engine object per voice/instance).
std::shared_ptr<Engine> GetSharedEngine(const std::string& modelPath, int threads, std::string* err, std::string* note = nullptr,
                                        bool allowStreaming = true);

}  // namespace st2
