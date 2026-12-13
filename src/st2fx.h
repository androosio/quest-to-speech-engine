// st2fx.h (2026-12-03): per-voice post-effects, ports of the owner-picked Python prototypes in voice-training/voicepack-v2:
//   cyborg  [amount] [f0]   mechagnome robot voice (robot_fx.py robot3 'cyborg', amount 0.75): zero-phase (robotised) frames placed one
//                           pitch period apart, so the buzz follows the voice's own intonation; mixed over the dry voice + a 5 ms comb.
//                           f0 = fallback pitch when no voicing is found (110 male / 150 female).
//   suboct                  earthen 'earthy low rumble' (earthen_fx.py 'sub octave'): low shelf +7 dB @160 Hz, soft saturation, plus the
//                           voice an octave down (phase vocoder), lowpassed at 600 Hz, under it.
//   ghost                   ethereal (ethereal_fx.py rre(x, sr, 0.5, 'none')): reverse reverb (tail swells in before each word) + hall
//                           reverb + 0.28 s echo at 50 % wet; the swell before the sentence's first word is cut so speech starts on time.
//   ghostlight [wet]        2026-12-03 leaders round 5 (owner's picks, voicepack-v2/leaders_fx.py): Sylvanas = ghost (wet 0.15) + light hall
//   ghostdemon [wet]        Lich King = ghost (wet 0.5) then the demon chain (dark + sub octave + dark hall)
//   bighall                 Deathwing, Kil'jaeden = sub octave + bright great hall (rt60 1.6 s, tail low passed at 6 kHz, wet 0.13)
//   dragon [rev]            Alexstrasza's dragon form = reverse reverb alone (rev 0.25) -> high pass 180 Hz + peak +7 dB @1.1 kHz ->
//                           150 ms echo (feedback 0.3, mixed 0.3, repeats darker) -> faint bright room (0.6 s, 6 kHz, wet 0.025)
//   revdemon [rev] [wet]    N'Zoth (owner's pick 'reverse 1.0 + much wetter hall'): reverse reverb alone (rev 1.0) then the demon chain
//                           with a wetter hall (wet 0.20; the demon's is 0.10)
//   revbighall [rev]        elementals (2026-12-08, owner's pick 'reverse + big hall + sub octave' on the Dracthyr dragon form's voice):
//                           reverse reverb alone (rev 1.0) then bighall
// Trims (gains.txt is measured on the dry voice): loudness of each effect vs dry measured on the Python prototypes (pyloudnorm), relative
// to the demon effect's engine-measured 3.4 LU (trim 0.676): ghostdemon = demon, bighall 0.24 LU less, ghostlight none, dragon +0.6 LU.
// Checked with st2say on the voices that use them (3 lines each, vs dry): ghostlight -0.3, bighall -0.4 / -0.1, dragon +0.3, demon on
// Kel'Thuzad -0.5; ghostdemon was -0.9, so its trim is 0.750 (not the demon's 0.676).
// revdemon on N'Zoth (deep model): +0.5 LU with the demon's 0.676.
// Each works on one whole sentence (float, 24 kHz) and returns a buffer that may be longer (reverb / echo tails): the caller plays the
// first in.size() samples and mixes the rest into what follows (FxTail). Output peak = input peak (clamped to 0.95).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace st2fx {
using cpx = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;

// CPU (2026-12-03, same output to rounding error): the FFT's rotation factors come from a table kept per size, a convolution is two
// transforms (both real inputs in one), and the reverb impulse responses are made once. The tables are shared by every thread (the
// engine starts one per line) and are never freed or changed once made: about 16 bytes per sample of the longest sentence so far.
inline const std::vector<cpx>& Twiddles(size_t n) {  // e^(-2 pi i k / n), k < n/2
  static std::mutex m; static std::array<std::vector<cpx>, 48> tab;
  int lg = 0; while (((size_t)1 << lg) < n) lg++;
  std::lock_guard<std::mutex> lk(m);
  auto& t = tab[lg];
  if (t.size() != n / 2) { t.resize(n / 2); for (size_t k = 0; k < n / 2; k++) t[k] = cpx(std::cos(2 * kPi * k / n), -std::sin(2 * kPi * k / n)); }
  return t;
}
inline void Fft(std::vector<cpx>& a, bool inv) {  // in place, size a power of two
  const size_t n = a.size();
  if (n < 2) return;
  for (size_t i = 1, j = 0; i < n; i++) {
    size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  const std::vector<cpx>& tw = Twiddles(n);
  double* d = reinterpret_cast<double*>(a.data()); const double* t = reinterpret_cast<const double*>(tw.data());  // re, im pairs
  const double sg = inv ? -1.0 : 1.0;
  for (size_t len = 2; len <= n; len <<= 1) {
    const size_t half = len / 2, step = n / len;
    for (size_t i = 0; i < n; i += len) {
      double* p = d + 2 * i; double* q = p + 2 * half;
      for (size_t j = 0; j < half; j++) {
        const double wr = t[2 * j * step], wi = sg * t[2 * j * step + 1];
        const double vr = q[2 * j] * wr - q[2 * j + 1] * wi, vi = q[2 * j] * wi + q[2 * j + 1] * wr;
        const double ur = p[2 * j], ui = p[2 * j + 1];
        p[2 * j] = ur + vr; p[2 * j + 1] = ui + vi; q[2 * j] = ur - vr; q[2 * j + 1] = ui - vi;
      }
    }
  }
  if (inv) { const double sc = 1.0 / (double)n; for (size_t i = 0; i < 2 * n; i++) d[i] *= sc; }
}
inline size_t Pow2(size_t n) { size_t p = 1; while (p < n) p <<= 1; return p; }
inline std::vector<double> Convolve(const std::vector<double>& x, const std::vector<double>& h) {  // full linear convolution
  if (x.empty() || h.empty()) return {};
  size_t n = x.size() + h.size() - 1, N = Pow2(n);
  std::vector<cpx> Z(N), P(N);                                    // z = x + i h: X = (Z[k] + conj Z[-k]) / 2, H = (Z[k] - conj Z[-k]) / 2i
  for (size_t i = 0; i < x.size(); i++) Z[i] = x[i];
  for (size_t i = 0; i < h.size(); i++) Z[i] += cpx(0, h[i]);
  Fft(Z, false);
  for (size_t k = 0; k < N; k++) {
    const cpx a = Z[k], c = std::conj(Z[(N - k) & (N - 1)]);
    const cpx X = 0.5 * (a + c), H = cpx(0, -0.5) * (a - c);
    P[k] = cpx(X.real() * H.real() - X.imag() * H.imag(), X.real() * H.imag() + X.imag() * H.real());
  }
  Fft(P, true);
  std::vector<double> y(n);
  for (size_t i = 0; i < n; i++) y[i] = P[i].real();
  return y;
}

// ---- small DSP helpers
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  double Step(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
  void Run(std::vector<double>& v) { for (auto& x : v) x = Step(x); }
};
inline Biquad LowPass(double sr, double f0, double q) {  // RBJ cookbook
  double w = 2 * kPi * f0 / sr, al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al;
  Biquad b; b.b0 = (1 - c) / 2 / a0; b.b1 = (1 - c) / a0; b.b2 = (1 - c) / 2 / a0; b.a1 = -2 * c / a0; b.a2 = (1 - al) / a0; return b;
}
inline void Butter4LowPass(std::vector<double>& v, double sr, double hz) {  // 4th order Butterworth = 2 biquads (Q 0.5412, 1.3066)
  Biquad a = LowPass(sr, hz, 0.54119610), b = LowPass(sr, hz, 1.30656296); a.Run(v); b.Run(v);
}
inline Biquad LowShelf(double sr, double f0, double gainDb, double q) {  // as earthen_fx.low_shelf
  double A = std::pow(10, gainDb / 40), w = 2 * kPi * f0 / sr, al = std::sin(w) / (2 * q), c = std::cos(w), s = 2 * std::sqrt(A) * al;
  double b0 = A * ((A + 1) - (A - 1) * c + s), b1 = 2 * A * ((A - 1) - (A + 1) * c), b2 = A * ((A + 1) - (A - 1) * c - s);
  double a0 = (A + 1) + (A - 1) * c + s, a1 = -2 * ((A - 1) + (A + 1) * c), a2 = (A + 1) + (A - 1) * c - s;
  Biquad b; b.b0 = b0 / a0; b.b1 = b1 / a0; b.b2 = b2 / a0; b.a1 = a1 / a0; b.a2 = a2 / a0; return b;
}
inline Biquad HighPass(double sr, double f0, double q) {  // RBJ cookbook (q 0.7071 = scipy butter(2, f0, 'highpass'))
  double w = 2 * kPi * f0 / sr, al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al;
  Biquad b; b.b0 = (1 + c) / 2 / a0; b.b1 = -(1 + c) / a0; b.b2 = (1 + c) / 2 / a0; b.a1 = -2 * c / a0; b.a2 = (1 - al) / a0; return b;
}
inline Biquad PeakEq(double sr, double f0, double gainDb, double q) {  // RBJ peaking (leaders_fx._peak)
  double A = std::pow(10, gainDb / 40), w = 2 * kPi * f0 / sr, al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al / A;
  Biquad b; b.b0 = (1 + al * A) / a0; b.b1 = -2 * c / a0; b.b2 = (1 - al * A) / a0; b.a1 = -2 * c / a0; b.a2 = (1 - al / A) / a0; return b;
}
inline double Peak(const std::vector<double>& v) { double p = 0; for (double x : v) p = std::max(p, std::fabs(x)); return p; }
inline double Rms(const std::vector<double>& v) { double s = 0; for (double x : v) s += x * x; return v.empty() ? 0 : std::sqrt(s / v.size()); }
inline void ScaleToRms(std::vector<double>& w, double target) { double r = Rms(w); if (r > 1e-12) for (auto& x : w) x *= target / r; }
inline void AddInto(std::vector<double>& y, const std::vector<double>& s, double g, size_t at = 0) {
  if (y.size() < at + s.size()) y.resize(at + s.size(), 0.0);
  for (size_t i = 0; i < s.size(); i++) y[at + i] += g * s[i];
}
inline std::vector<float> Finish(std::vector<double> y, double inPeak, bool trimTail) {
  if (trimTail) {  // drop the silent end of the tails
    double p = Peak(y); size_t e = y.size();
    while (e > 0 && std::fabs(y[e - 1]) <= 1e-4 * p) e--;
    y.resize(e);
  }
  double p = Peak(y), g = p > 0 ? std::min(inPeak, 0.95) / p : 0;
  std::vector<float> out(y.size());
  for (size_t i = 0; i < y.size(); i++) out[i] = (float)(y[i] * g);
  return out;
}
// deterministic white noise (normal) for the synthetic impulse responses
struct Rng { uint64_t s; explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
  double U() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return ((s >> 11) + 0.5) / 9007199254740992.0; }
  double N() { return std::sqrt(-2 * std::log(U())) * std::cos(2 * kPi * U()); } };

// ---- pitch track (YIN-style, 2048-sample frames, 240 hop, 70-600 Hz) -> f0 per hop, unvoiced filled by linear interpolation
inline std::vector<double> TrackF0(const std::vector<double>& x, double sr, double fallback, int hop = 240) {
  const int W = sr < 12000 ? 341 : 1024, minLag = (int)(sr / 600), maxLag = std::min(W - 1, (int)(sr / 70));
  size_t nf = x.size() / hop + 1; std::vector<double> f0(nf, 0.0); std::vector<char> voiced(nf, 0);
  double gpk = Peak(x); std::vector<double> d(maxLag + 2);
  for (size_t f = 0; f < nf; f++) {
    long c = (long)(f * hop) - W;  // frame centred on the hop
    auto at = [&](long i) { return (i >= 0 && i < (long)x.size()) ? x[i] : 0.0; };
    double e = 0; for (int i = 0; i < 2 * W; i++) e += at(c + i) * at(c + i);
    if (std::sqrt(e / (2 * W)) < 0.02 * gpk) continue;          // silence
    double run = 0; d[0] = 1;
    for (int tau = 1; tau <= maxLag + 1; tau++) {
      double s = 0; for (int i = 0; i < W; i++) { double df = at(c + i) - at(c + i + tau); s += df * df; }
      run += s; d[tau] = run > 0 ? s * tau / run : 1;           // cumulative mean normalised difference
    }
    int best = -1;
    for (int tau = minLag; tau <= maxLag; tau++) if (d[tau] < 0.15) { while (tau + 1 <= maxLag && d[tau + 1] < d[tau]) tau++; best = tau; break; }
    if (best < 0) continue;
    double a = d[best - 1], b = d[best], cc = d[best + 1], den = a - 2 * b + cc;
    double t = best + (std::fabs(den) > 1e-12 ? 0.5 * (a - cc) / den : 0);
    f0[f] = sr / t; voiced[f] = 1;
  }
  std::vector<size_t> v; for (size_t f = 0; f < nf; f++) if (voiced[f]) v.push_back(f);
  if (v.size() < 3) return std::vector<double>(nf, fallback);
  for (size_t f = 0, k = 0; f < nf; f++) {                       // np.interp: hold the ends, linear between voiced frames
    if (voiced[f]) continue;
    while (k + 1 < v.size() && v[k + 1] < f) k++;
    if (f < v.front()) f0[f] = f0[v.front()];
    else if (f > v.back()) f0[f] = f0[v.back()];
    else { size_t a = v[k], b = v[k + 1]; f0[f] = f0[a] + (f0[b] - f0[a]) * (double)(f - a) / (double)(b - a); }
  }
  return f0;
}

// The tracker at 8 kHz (2026-12-03, owner worried about CPU): lowpass 3.5 kHz, every 3rd sample, hop 80; same frames per second.
// Voice pitch (70-600 Hz) is far below 4 kHz, so the track is the same; the tracker costs ~1/9 of running at 24 kHz.
inline std::vector<double> TrackF0Fast(const std::vector<double>& x, double sr, double fallback, int hop = 240) {
  if (sr < 23000) return TrackF0(x, sr, fallback, hop);
  std::vector<double> l = x; Butter4LowPass(l, sr, 3500);
  std::vector<double> d; d.reserve(l.size() / 3 + 1); for (size_t i = 0; i < l.size(); i += 3) d.push_back(l[i]);
  auto f = TrackF0(d, sr / 3, fallback, hop / 3);
  f.resize(x.size() / hop + 1, f.empty() ? fallback : f.back());
  return f;
}
inline std::vector<double> CombFb(const std::vector<double>& x, double sr, double delay, double fb) {  // y[n] = x[n] + fb y[n-d], * (1-fb)
  size_t d = std::max<size_t>(1, (size_t)std::lround(delay * sr)); std::vector<double> y(x.size());
  for (size_t i = 0; i < x.size(); i++) y[i] = x[i] + (i >= d ? fb * y[i - d] : 0);
  for (auto& v : y) v *= (1 - fb);
  return y;
}

// ---- cyborg (robot_fx.robot3 'cyborg')
inline std::vector<float> Cyborg(const std::vector<float>& in, double sr, double amount = 0.75, double fallbackF0 = 110) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  const int n = 1024, hop = 240; auto f0 = TrackF0Fast(x, sr, fallbackF0, hop);
  std::vector<double> w(n); for (int i = 0; i < n; i++) w[i] = 0.5 - 0.5 * std::cos(2 * kPi * i / (n - 1));
  std::vector<double> wet(x.size() + n, 0.0); std::vector<cpx> F(n);
  for (double s = 0; s < (double)x.size();) {
    size_t i = (size_t)s;
    for (int k = 0; k < n; k++) F[k] = (i + k < x.size() ? x[i + k] : 0.0) * w[k];
    Fft(F, false);
    for (auto& c : F) c = std::abs(c);                            // zero phase
    Fft(F, true);
    for (int k = 0; k < n; k++) wet[i + k] += F[(k + n / 2) % n].real() * w[k];  // np.roll(irfft, n/2) * w
    double hz = f0[std::min(f0.size() - 1, i / hop)];
    s += sr / std::max(40.0, hz);
  }
  wet.resize(x.size());
  double px = Peak(x), pw = Peak(wet) + 1e-9;
  std::vector<double> y(x.size());
  for (size_t i = 0; i < x.size(); i++) y[i] = (1 - amount) * x[i] + amount * wet[i] / pw * px;
  auto c = CombFb(y, sr, 0.005, 0.5);
  for (size_t i = 0; i < y.size(); i++) y[i] = 0.7 * y[i] + 0.3 * c[i];
  return Finish(y, px, false);
}

// ---- sub octave (earthen_fx.earthen 'sub octave')
// PitchDownPv (2026-12-04, generalised from OctaveDown for the abomination): librosa.effects.pitch_shift down by 12 log2(rate)
// semitones: phase-vocoder time stretch at `rate` (n_fft 2048, hop 512), then resample back to the input length (linear
// interpolation). lpHz > 0: a 4th-order low pass after (the octave sub's 600 Hz removes the resampling images).
inline std::vector<double> PitchDownPv(const std::vector<double>& x, double sr, double rate, double lpHz) {
  const int N = 2048, H = 512;
  std::vector<double> w(N); for (int i = 0; i < N; i++) w[i] = 0.5 - 0.5 * std::cos(2 * kPi * i / N);
  std::vector<double> xp(N / 2, 0.0); xp.insert(xp.end(), x.begin(), x.end()); xp.resize(xp.size() + N, 0.0);
  size_t nfr = (xp.size() - N) / H + 1; std::vector<std::vector<cpx>> S(nfr, std::vector<cpx>(N / 2 + 1));
  std::vector<cpx> F(N);
  for (size_t f = 0; f < nfr; f++) {
    for (int k = 0; k < N; k++) F[k] = xp[f * H + k] * w[k];
    Fft(F, false); for (int k = 0; k <= N / 2; k++) S[f][k] = F[k];
  }
  std::vector<double> phase(N / 2 + 1), adv(N / 2 + 1);
  for (int k = 0; k <= N / 2; k++) { phase[k] = std::arg(S[0][k]); adv[k] = 2 * kPi * H * k / N; }
  size_t nout = (size_t)std::ceil(nfr / rate);
  std::vector<double> y((nout - 1) * H + N, 0.0), wsum(y.size(), 0.0);
  for (size_t o = 0; o < nout; o++) {
    double t = o * rate; size_t a = std::min(nfr - 1, (size_t)t), b = std::min(nfr - 1, a + 1); double al = t - std::floor(t);
    for (int k = 0; k <= N / 2; k++) {
      double mag = (1 - al) * std::abs(S[a][k]) + al * std::abs(S[b][k]);
      F[k] = std::polar(mag, phase[k]); if (k > 0 && k < N / 2) F[N - k] = std::conj(F[k]);
      double dp = std::arg(S[b][k]) - std::arg(S[a][k]) - adv[k]; dp -= 2 * kPi * std::round(dp / (2 * kPi));
      phase[k] += adv[k] + dp;
    }
    Fft(F, true);
    for (int k = 0; k < N; k++) { y[o * H + k] += F[k].real() * w[k]; wsum[o * H + k] += w[k] * w[k]; }
  }
  for (size_t i = 0; i < y.size(); i++) if (wsum[i] > 1e-8) y[i] /= wsum[i];
  std::vector<double> st(y.begin() + std::min(y.size(), (size_t)N / 2), y.end());  // undo the centre padding
  std::vector<double> out(x.size());
  for (size_t i = 0; i < out.size(); i++) {                       // x2 resample to the input length
    double p = i / rate; size_t a = (size_t)p; double al = p - a;
    double va = a < st.size() ? st[a] : 0, vb = a + 1 < st.size() ? st[a + 1] : 0;
    out[i] = (1 - al) * va + al * vb;
  }
  if (lpHz > 0) Butter4LowPass(out, sr, lpHz);
  return out;
}
inline std::vector<double> OctaveDown(const std::vector<double>& x, double sr) { return PitchDownPv(x, sr, 2.0, 600); }
inline std::vector<float> SubOctave(const std::vector<float>& in, double sr) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  std::vector<double> y = x; LowShelf(sr, 160, 7, 0.7).Run(y);
  double p = Peak(y) + 1e-9, drive = 1.6;
  for (auto& v : y) v = std::tanh(drive * v / p) / std::tanh(drive) * p;
  auto sub = OctaveDown(x, sr); ScaleToRms(sub, Rms(x));
  AddInto(y, sub, 0.45);
  return Finish(y, Peak(x), false);
}

// ---- ghost (ethereal_fx.rre wet 0.5, lead 'none')
inline std::vector<double> IrMake(double sr, double rt60, double pre, double damp, uint64_t seed) {
  size_t n = (size_t)(rt60 * sr), p = (size_t)(pre * sr); std::vector<double> h(p + n, 0.0); Rng r(seed);
  double z = 0, e = 0;
  for (size_t i = 0; i < n; i++) { double v = r.N() * std::exp(-6.9 * (i / sr) / rt60); z = (1 - damp) * v + damp * z; h[p + i] = z; e += z * z; }
  for (auto& v : h) v /= std::sqrt(e);
  return h;
}
inline const std::vector<double>& Ir(double sr, double rt60, double pre, double damp, uint64_t seed) {  // made once, kept
  static std::mutex m; static std::map<std::array<double, 5>, std::vector<double>> c;
  const std::array<double, 5> k{sr, rt60, pre, damp, (double)seed}; std::lock_guard<std::mutex> lk(m);
  auto it = c.find(k); if (it == c.end()) it = c.emplace(k, IrMake(sr, rt60, pre, damp, seed)).first;
  return it->second;
}
inline std::vector<float> Ghost(const std::vector<float>& in, double sr, double wet = 0.5) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  const double rx = Rms(x);
  std::vector<double> xr(x.rbegin(), x.rend());
  const auto& h = Ir(sr, 0.9, 0.0, 0.35, 1); auto rv = Convolve(xr, h); std::reverse(rv.begin(), rv.end());
  const size_t L = h.size() - 1;                                   // rv[L + i] lines up with x[i]
  auto hall = Convolve(x, Ir(sr, 2.2, 0.02, 0.35, 2));
  size_t k = (size_t)(0.28 * sr); std::vector<double> ec(x.size() + (size_t)(1.5 * sr), 0.0);
  for (size_t i = 0; i < ec.size(); i++) ec[i] = (i >= k && i - k < x.size() ? x[i - k] : 0) + (i >= k ? 0.42 * ec[i - k] : 0);
  for (size_t i = ec.size(); i-- > 1;) ec[i] = 0.6 * ec[i] + 0.4 * ec[i - 1];  // repeats slightly darker
  ec[0] *= 0.6;
  ScaleToRms(rv, rx); ScaleToRms(hall, rx); ScaleToRms(ec, rx);
  std::vector<double> y;                                           // aligned to x, the pre-swell before index 0 cut (lead 'none')
  AddInto(y, std::vector<double>(rv.begin() + L, rv.end()), 0.5 * wet);
  AddInto(y, x, 1.0); AddInto(y, hall, 0.2 * wet); AddInto(y, ec, 0.8 * 0.35 * wet);
  size_t f = (size_t)(0.03 * sr); for (size_t i = 0; i < f && i < y.size(); i++) y[i] *= (double)i / f;
  return Finish(y, Peak(x), true);
}

// reverse reverb alone (leaders_fx.ghost reverse_only): the swell into each word, no hall or echo; same length as x
inline std::vector<double> GhostRev(const std::vector<double>& x, double sr, double wet) {
  std::vector<double> xr(x.rbegin(), x.rend());
  const auto& h = Ir(sr, 0.9, 0.0, 0.35, 1); auto rv = Convolve(xr, h); std::reverse(rv.begin(), rv.end());
  const size_t L = h.size() - 1; ScaleToRms(rv, Rms(x));
  std::vector<double> y = x;
  for (size_t i = 0; i < x.size() && L + i < rv.size(); i++) y[i] += 0.5 * wet * rv[L + i];
  size_t f = (size_t)(0.03 * sr); for (size_t i = 0; i < f && i < y.size(); i++) y[i] *= (double)i / f;
  return y;
}

// ---- halls (2026-12-03, demon_vrykul_fx.py): optional 'dark' (low shelf 160 Hz +3 dB, 2nd-order low pass 4.5 kHz), optional sub octave
// (SubOctave on the darkened voice), then a noise-tail hall: rt60 s, tail low passed at lpHz, 15 ms pre-delay, mixed at 2 * wet of the
// voice's RMS (earthen_fx._room / demon_vrykul_fx._hall). Levels calibrated on the game's word-offset decay.
inline std::vector<double> RoomIrMake(double sr, double rt60, double lpHz, uint64_t seed) {
  size_t n = (size_t)(rt60 * sr), p = (size_t)(0.015 * sr); std::vector<double> t(n); Rng r(seed);
  for (size_t i = 0; i < n; i++) t[i] = r.N() * std::exp(-6.9 * (i / sr) / rt60);
  Butter4LowPass(t, sr, lpHz);
  double e = 0; for (double v : t) e += v * v;
  std::vector<double> h(p + n, 0.0); for (size_t i = 0; i < n; i++) h[p + i] = t[i] / std::sqrt(e);
  return h;
}
inline const std::vector<double>& RoomIr(double sr, double rt60, double lpHz, uint64_t seed) {  // made once, kept
  static std::mutex m; static std::map<std::array<double, 4>, std::vector<double>> c;
  const std::array<double, 4> k{sr, rt60, lpHz, (double)seed}; std::lock_guard<std::mutex> lk(m);
  auto it = c.find(k); if (it == c.end()) it = c.emplace(k, RoomIrMake(sr, rt60, lpHz, seed)).first;
  return it->second;
}
inline std::vector<float> Hall(const std::vector<float>& in, double sr, bool dark, bool sub, double rt60, double lpHz, double wet) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  std::vector<double> y = x;
  if (dark) { LowShelf(sr, 160, 3, 0.7).Run(y); LowPass(sr, 4500, 0.70710678).Run(y); }
  if (sub) { std::vector<float> f(y.begin(), y.end()); f = SubOctave(f, sr); y.assign(f.begin(), f.end()); }
  auto w = Convolve(y, RoomIr(sr, rt60, lpHz, 7)); ScaleToRms(w, Rms(y));
  AddInto(y, w, 2.0 * wet);
  return Finish(y, Peak(x), true);
}

// ---- Alexstrasza's dragon form (leaders_fx.dragon2 after ghost reverse_only; owner's pick 'H + reverse 0.25')
// colour (2026-12-03, owner: 'alex dragon effect is too much. it sounds like a megaphone'): how much of the high pass + 1.1 kHz
// peak: 1 = high pass 180 Hz + 7 dB (the first pick), 0 = none; in between both scale (high pass 60 + 120 c Hz, peak 7 c dB).
inline std::vector<float> Dragon(const std::vector<float>& in, double sr, double rev, double colour = 1.0) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  std::vector<double> y = rev > 0 ? GhostRev(x, sr, rev) : x;
  if (colour > 0.02) { HighPass(sr, 60 + 120 * colour, 0.70710678).Run(y); PeakEq(sr, 1100, 7.0 * colour, 0.6).Run(y); }
  const size_t k = (size_t)std::lround(0.15 * sr); std::vector<double> e(y.size() + (size_t)(0.6 * sr), 0.0);
  for (size_t i = 0; i < e.size(); i++) e[i] = (i >= k && i - k < y.size() ? y[i - k] : 0) + (i >= k ? 0.30 * e[i - k] : 0);
  for (size_t i = e.size(); i-- > 1;) e[i] = 0.6 * e[i] + 0.4 * e[i - 1];  // repeats slightly darker
  e[0] *= 0.6;
  AddInto(y, e, 0.30);
  auto w = Convolve(y, RoomIr(sr, 0.6, 6000, 7)); ScaleToRms(w, Rms(y));
  AddInto(y, w, 2.0 * 0.025);
  return Finish(y, Peak(x), true);
}

// loudness trim for the dragon effect: st2say on alexstrasza_dragon, 3 lines vs dry, colour 1 / 0.6 / 0.35 / 0.15 / 0: +0.3 / +0.2 / +0.6 / -0.4 / +0.3 LU
inline float DragonTrim(double) { return 1.07f; }

// ---- Alexstrasza's dragon form, round 5 (2026-12-03, owner: 'we need to replace the effect completely', from a description of
// her in-game treatment: a warm, spacious hall/chamber that gives regal weight without a wash; no rhythmic echo; short early
// reflections and light octave doubling on the grander lines; calm lines closer, shouts opening up wider).
// aspect [wet] [rev]: optional reverse reverb swell (GhostRev, rev) -> early reflections (6 taps 9-43 ms, alternating sign, low passed
// 6 kHz) -> warm hall (rt60 2.0 s, tail low passed 4.2 kHz, 15 ms pre-delay) at 2 * wet. A shout (sentence ending in '!') gets a
// hall of 2.8 s at 1.6x the wet, stronger early reflections, and a light octave-down double (0.14 of the voice's RMS);
// "aspectflat" = the same without the octave double.
// slapMs (2026-12-03, owner on B and E: 'could you add a slapback delay too?'): one repeat that many ms later, no feedback, low passed
// 4.5 kHz, at 0.28 of the voice, before the early reflections and the hall (so the room carries it too). 0 = none.
// Config: aspect [wet] [rev] [slapMs].
inline std::vector<float> Aspect(const std::vector<float>& in, double sr, double wet, double rev, bool shout, bool octave, double slapMs = 0) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  std::vector<double> y = rev > 0 ? GhostRev(x, sr, rev) : x;
  const double rx = Rms(x);
  if (shout && octave) { auto o = OctaveDown(x, sr); ScaleToRms(o, rx); AddInto(y, o, 0.14); }
  if (slapMs > 0) {
    std::vector<double> sl = y; LowPass(sr, 4500, 0.70710678).Run(sl);
    AddInto(y, sl, 0.28, (size_t)std::lround(slapMs / 1000 * sr));
  }
  static const double tapMs[6] = {9, 14, 19, 26, 34, 43}, tapG[6] = {0.42, -0.34, 0.28, -0.22, 0.17, -0.12};
  std::vector<double> er(y.size() + (size_t)(0.05 * sr), 0.0);
  for (int t = 0; t < 6; t++) { const size_t d = (size_t)std::lround(tapMs[t] / 1000 * sr); for (size_t i = 0; i < y.size(); i++) er[i + d] += tapG[t] * y[i]; }
  LowPass(sr, 6000, 0.70710678).Run(er);
  auto hall = Convolve(y, RoomIr(sr, shout ? 2.8 : 2.0, 4200, 11)); ScaleToRms(hall, rx);
  AddInto(y, er, shout ? 0.45 : 0.32);
  AddInto(y, hall, 2.0 * wet * (shout ? 1.6 : 1.0));
  return Finish(y, Peak(x), true);
}

// ---- abomination (2026-12-04, owner: 'abomination might need an effect. it should have a suboctave and sound even deeper than it does')
// abom [semis] [sub]: the whole voice pitched down `semis` semitones (phase vocoder; formants drop too, so it sounds bigger), then the
// sub octave treatment (low shelf 160 Hz +7 dB, soft saturation, octave-down layer at `sub` of the voice's RMS; suboct uses 0.45).
// orig (owner on F: 'some of the original voice should be present for clarity'): the unlowered voice mixed back in at that share of
// the lowered one's RMS. Config: abom [semis] [sub] [orig].
inline std::vector<float> Abom(const std::vector<float>& in, double sr, double semis, double sub, double orig = 0) {
  std::vector<double> x(in.begin(), in.end()); if (x.empty()) return in;
  std::vector<double> v = semis > 0.05 ? PitchDownPv(x, sr, std::pow(2.0, semis / 12), 0) : x;
  ScaleToRms(v, Rms(x));
  std::vector<double> y = v; LowShelf(sr, 160, 7, 0.7).Run(y);
  double p = Peak(y) + 1e-9, drive = 1.6;
  for (auto& q : y) q = std::tanh(drive * q / p) / std::tanh(drive) * p;
  if (sub > 0) { auto o = OctaveDown(v, sr); ScaleToRms(o, Rms(v)); AddInto(y, o, sub); }
  if (orig > 0) { std::vector<double> c = x; ScaleToRms(c, Rms(y)); AddInto(y, c, orig); }
  return Finish(y, Peak(x), false);
}

// ---- per-voice config and dispatch
struct Fx { std::string kind; double a = 0, b = 0, c = 0; bool shout = false; bool Any() const { return !kind.empty(); } };  // shout: this piece ends in '!'
inline bool EndsInBang(const std::string& t) {  // the sentence's last mark, past closing quotes, asterisks, brackets and spaces
  for (size_t i = t.size(); i-- > 0;) { char c = t[i]; if (c == '"' || c == '\'' || c == '*' || c == ')' || c == ' ') continue; return c == '!'; }
  return false;
}
inline Fx Parse(const std::string& kind, double a, double b, double c = 0) { Fx f; f.kind = kind; f.a = a; f.b = b; f.c = c; return f; }
inline float AspectTrim(const Fx&) { return 1.0f; }  // measured below
constexpr float kCyborgTrim = 1.479f;  // +3.4 dB: the peaks it lifts past the dry voice's go to the engine's soft limiter
constexpr float kGhostTrim = 1.413f;   // +3 dB (owner, 2026-12-13, from +0 / +2 / +3 / +4 dB clips through the real engine)
constexpr float kRevBigHallTrim = 0.600f;  // st2say, dragon form voice, 4 lines x 2 takes: +1.3 LU vs dry at bighall's 0.695
inline std::vector<float> Apply(const Fx& fx, const std::vector<float>& x, double sr) {
  if (fx.kind == "cyborg") {  // 2026-12-13 (owner: mechagnomes 'noticeably quieter'): -3.4 LU vs dry (st2say, mechagnome m9, 3 lines x 3 takes)
    auto y = Cyborg(x, sr, fx.a > 0 ? fx.a : 0.75, fx.b > 0 ? fx.b : 110); for (auto& v : y) v *= kCyborgTrim; return y; }
  if (fx.kind == "suboct") {  // the low boost makes it ~2.2 LUFS louder than the dry voice (gains.txt is measured dry): trim 2 dB
    auto y = SubOctave(x, sr); for (auto& v : y) v *= 0.794f; return y; }
  if (fx.kind == "ghost") {  // 2026-12-13: level by meter ~0 LU vs dry, but the wash makes it sound quieter: owner picked +3 dB by ear
    auto y = Ghost(x, sr, fx.a > 0 ? fx.a : 0.5); for (auto& v : y) v *= kGhostTrim; return y; }
  if (fx.kind == "demon") {  // owner's pick for dreadlord + fel brute: dark + sub octave + dark hall; ~3.4 LU louder than dry (gains are dry): trim
    auto y = Hall(x, sr, true, true, 1.0, 3000, 0.10); for (auto& v : y) v *= 0.676f; return y; }
  if (fx.kind == "ghostlight") return Hall(Ghost(x, sr, fx.a > 0 ? fx.a : 0.15), sr, false, false, 0.6, 4000, 0.04);
  if (fx.kind == "ghostdemon") {
    auto y = Hall(Ghost(x, sr, fx.a > 0 ? fx.a : 0.5), sr, true, true, 1.0, 3000, 0.10); for (auto& v : y) v *= 0.750f; return y; }
  if (fx.kind == "revdemon") {
    std::vector<double> xd(x.begin(), x.end()); if (xd.empty()) return x;
    auto r = GhostRev(xd, sr, fx.a > 0 ? fx.a : 1.0); std::vector<float> rf(r.size()); for (size_t i = 0; i < r.size(); i++) rf[i] = (float)r[i];
    auto y = Hall(rf, sr, true, true, 1.0, 3000, fx.b > 0 ? fx.b : 0.20); for (auto& v : y) v *= 0.676f; return y; }
  if (fx.kind == "revbighall") {
    std::vector<double> xd(x.begin(), x.end()); if (xd.empty()) return x;
    auto r = GhostRev(xd, sr, fx.a > 0 ? fx.a : 1.0); std::vector<float> rf(r.size()); for (size_t i = 0; i < r.size(); i++) rf[i] = (float)r[i];
    auto y = Hall(rf, sr, false, true, 1.6, 6000, 0.13); for (auto& v : y) v *= kRevBigHallTrim; return y; }
  if (fx.kind == "bighall") { auto y = Hall(x, sr, false, true, 1.6, 6000, 0.13); for (auto& v : y) v *= 0.695f; return y; }
  // abom trim 1.0: the abomination's pick 'abom 4 0.7 0.6' measured -2.1 LU vs dry at 0.794 (st2say, 3 lines), so ~0 LU at 1.0
  if (fx.kind == "abom") { auto y = Abom(x, sr, fx.a, fx.b > 0 ? fx.b : 0.45, fx.c); return y; }
  if (fx.kind == "aspect" || fx.kind == "aspectflat") {
    auto y = Aspect(x, sr, fx.a > 0 ? fx.a : 0.08, fx.b, fx.shout, fx.kind == "aspect", fx.c); const float t = AspectTrim(fx); for (auto& v : y) v *= t; return y; }
  if (fx.kind == "dragon") {  // dragon [rev] [colour]: colour 0 = 1 (the first pick); "none" is any value up to 0.02
    const double c = fx.b > 0 ? std::min(1.0, fx.b) : 1.0;
    auto y = Dragon(x, sr, fx.a > 0 ? fx.a : 0.25, c); const float t = DragonTrim(c); for (auto& v : y) v *= t; return y; }
  return x;
}
// An end tail cut to maxLen samples, its last 60 % faded out (raised cosine). For the normal SAPI path, where the tail can't play under
// the next line: the addon speaks one sentence per call, so a whole ghost tail (~2 s) held the next sentence back (2026-12-03).
inline void CapTail(std::vector<float>& c, size_t maxLen) {
  if (!maxLen || c.size() <= maxLen) return;
  c.resize(maxLen); const size_t f = maxLen * 6 / 10, s0 = maxLen - f;
  for (size_t i = 0; i < f; i++) c[s0 + i] *= (float)(0.5 + 0.5 * std::cos(kPi * (double)(i + 1) / (double)f));
}
// Tail carry across a line's pieces: Process() returns exactly in.size() samples (the previous tails mixed in) and keeps the rest.
struct FxTail {
  std::vector<float> carry;
  std::vector<float> Process(const Fx& fx, const std::vector<float>& in, double sr) {
    std::vector<float> y = fx.Any() ? Apply(fx, in, sr) : in;
    for (size_t i = 0; i < carry.size(); i++) { if (i < y.size()) y[i] += carry[i]; else y.push_back(carry[i]); }
    const size_t keep = std::min(in.size(), y.size());
    carry.assign(y.begin() + keep, y.end()); y.resize(keep);
    return y;
  }
  std::vector<float> Flush() { std::vector<float> c; c.swap(carry); return c; }
};
}  // namespace st2fx
