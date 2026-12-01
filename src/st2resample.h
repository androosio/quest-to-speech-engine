// st2resample.h (2026-12-01): streaming band-limited resampler for the SAPI output.
// WoW asks SAPI for 16 kHz mono (engine log "output format asked for"); left to SAPI, the 24 kHz -> 16 kHz conversion has no
// anti-alias filter: the voice's 8-12 kHz folds back as harsh 4-8 kHz energy (measured +2..3 dB, 1 Dec). The engine now
// delivers the caller's rate itself through this windowed-sinc (Kaiser) filter, so SAPI converts nothing.
// Push() any number of chunks, Flush() at the end; the output keeps the input's timing (no delay, edges zero-padded).
#pragma once
#include <cmath>
#include <cstddef>
#include <algorithm>
#include <numeric>
#include <vector>

namespace st2 {

class Resampler {
 public:
  Resampler(int inRate, int outRate) : in_(inRate), out_(outRate) {
    int g = std::gcd(inRate, outRate);
    up_ = outRate / g; down_ = inRate / g;              // output n sits at input time n * down_ / up_
    double ratio = (double)outRate / inRate;
    double fc = 0.5 * std::min(1.0, ratio) * kCut;      // cutoff in cycles per input sample
    halfTaps_ = (int)std::ceil(kZeros / (2.0 * fc));    // the sinc's first kZeros zero crossings on each side
    // One filter per output phase (up_ phases; phase p = fractional input offset p / up_).
    table_.assign((size_t)up_ * (2 * halfTaps_), 0.f);
    for (int p = 0; p < up_; p++) {
      double frac = (double)p / up_, sum = 0;
      float* h = &table_[(size_t)p * 2 * halfTaps_];
      for (int k = 0; k < 2 * halfTaps_; k++) {
        double x = (k - halfTaps_ + 1) - frac;           // input sample offset from the output time
        double s = x == 0 ? 2 * fc : std::sin(2 * kPi * fc * x) / (kPi * x);
        double w = x / halfTaps_; w = std::fabs(w) >= 1 ? 0 : Bessel0(kBeta * std::sqrt(1 - w * w)) / Bessel0(kBeta);
        h[k] = (float)(s * w); sum += s * w;
      }
      for (int k = 0; k < 2 * halfTaps_; k++) h[k] = (float)(h[k] / sum);  // unity gain at DC
    }
    buf_.assign(halfTaps_, 0.f);                          // zero history before the first sample
    base_ = -halfTaps_;
  }
  bool Identity() const { return in_ == out_; }

  // Appends the resampled audio of `x` (n input samples) to `out`.
  void Push(const float* x, size_t n, std::vector<float>* out) {
    if (Identity()) { out->insert(out->end(), x, x + n); return; }
    buf_.insert(buf_.end(), x, x + n); realIn_ += (long long)n;
    Produce(out, false);
  }
  // The rest: pads zeros so the last input samples are fully produced.
  void Flush(std::vector<float>* out) {
    if (Identity()) return;
    buf_.insert(buf_.end(), (size_t)halfTaps_ + 1, 0.f);
    Produce(out, true);
  }

 private:
  static constexpr double kPi = 3.14159265358979323846;
  static constexpr double kCut = 0.94, kZeros = 24, kBeta = 9.0;  // -6 dB at 94% of the lower Nyquist; ~-90 dB stopband
  static double Bessel0(double x) {
    double s = 1, t = 1;
    for (int k = 1; k < 30; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
    return s;
  }
  void Produce(std::vector<float>* out, bool) {
    // buf_[i] is input sample base_ + i. Output n needs inputs floor(t) - halfTaps_ + 1 .. floor(t) + halfTaps_.
    long long end = base_ + (long long)buf_.size();
    for (;;) {
      long long num = next_ * down_;                     // t = num / up_
      long long it = num / up_; int phase = (int)(num % up_);
      if (it + halfTaps_ >= end) break;
      if (it >= realIn_) break;                          // past the real input (only reached when flushing)
      const float* h = &table_[(size_t)phase * 2 * halfTaps_];
      const float* s = &buf_[(size_t)(it - halfTaps_ + 1 - base_)];
      float acc = 0;
      for (int k = 0; k < 2 * halfTaps_; k++) acc += h[k] * s[k];
      out->push_back(acc);
      next_++;
    }
    // Drop input no longer needed (keep the window behind the next output).
    long long keepFrom = (next_ * down_) / up_ - halfTaps_ + 1;
    if (keepFrom > base_) {
      size_t drop = (size_t)std::min<long long>(keepFrom - base_, (long long)buf_.size());
      buf_.erase(buf_.begin(), buf_.begin() + drop); base_ += (long long)drop;
    }
  }

  int in_, out_, up_ = 1, down_ = 1, halfTaps_ = 1;
  std::vector<float> table_, buf_;
  long long base_ = 0, next_ = 0, realIn_ = 0;  // realIn_: real input samples pushed
};

}  // namespace st2
