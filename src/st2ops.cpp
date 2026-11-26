// Fused Snake1D activation for onnxruntime (CPU): Y = X + (1/a) * sin(a*X)^2, a per channel.
// Domain "st2", op "Snake", inputs X [N,C,L] float, A [1,C,1] float (alpha), output Y like X.
// Replaces ORT's Mul -> Sin -> Pow -> Mul -> Add chain (5 passes; ORT's Sin kernel is scalar-ish and single-threaded)
// with one vectorised pass split over the session's intra-op thread pool (KernelContext::ParallelFor).
// sin^2 has period pi, so the argument is reduced by multiples of pi (Cody-Waite, 3 parts) to [-pi/2, pi/2] and sin
// evaluated by a degree-9 odd minimax polynomial (SLEEF sinf_u35 coefficients): max abs error ~2e-7 vs double sin^2.
// Built into the engine (from styletts2/speed/runtime/snake_op/snake.cpp): the onnxruntime API is initialised by
// st2core.cpp (InitRuntime), so this file includes the header the same way and never calls Ort::InitApi itself.
#ifdef _WIN32
#define ORT_API_MANUAL_INIT
#endif
#include "onnxruntime_cxx_api.h"
#include "st2core.h"
#include <cmath>
#include <mutex>
#include <vector>
#include <cstring>
#include <cstdlib>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <emmintrin.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace {
constexpr float kInvPi = 0.318309886183790671538f;
constexpr float kPiA = 3.140625f, kPiB = 0.0009670257568359375f, kPiC = 6.2771141529083251953e-07f, kPiD = 1.2154201256553420762e-10f;
constexpr float kS1 = -0.166666597127914428710938f, kS2 = 0.00833307858556509017944336f,
                kS3 = -0.000198106907191686332225800f, kS4 = 2.6083159809786593541503e-06f;
constexpr float kMagic = 12582912.f;  // 1.5 * 2^23: add/subtract rounds to nearest integer for |v| < 2^22

inline float snake1(float x0, float a, float inv, float sc = 1.f, float sh = 0.f) {
  float x = x0 * sc + sh;
  float y = a * x;
  float k = (y * kInvPi + kMagic) - kMagic;
  float r = y - k * kPiA; r = r - k * kPiB; r = r - k * kPiC; r = r - k * kPiD;
  float r2 = r * r;
  float s = r + r * r2 * (kS1 + r2 * (kS2 + r2 * (kS3 + r2 * kS4)));
  return x + inv * (s * s);
}

void row_sse2(const float* x, float* out, size_t n, float a, float inv, float sc, float sh) {
  const __m128 vsc = _mm_set1_ps(sc), vsh = _mm_set1_ps(sh);
  size_t i = 0;
  const __m128 va = _mm_set1_ps(a), vinv = _mm_set1_ps(inv), vip = _mm_set1_ps(kInvPi), vm = _mm_set1_ps(kMagic);
  const __m128 pa = _mm_set1_ps(kPiA), pb = _mm_set1_ps(kPiB), pc = _mm_set1_ps(kPiC), pd = _mm_set1_ps(kPiD);
  const __m128 s1 = _mm_set1_ps(kS1), s2 = _mm_set1_ps(kS2), s3 = _mm_set1_ps(kS3), s4 = _mm_set1_ps(kS4);
  for (; i + 4 <= n; i += 4) {
    __m128 vx = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(x + i), vsc), vsh), y = _mm_mul_ps(va, vx);
    __m128 k = _mm_sub_ps(_mm_add_ps(_mm_mul_ps(y, vip), vm), vm);
    __m128 r = _mm_sub_ps(y, _mm_mul_ps(k, pa)); r = _mm_sub_ps(r, _mm_mul_ps(k, pb));
    r = _mm_sub_ps(r, _mm_mul_ps(k, pc)); r = _mm_sub_ps(r, _mm_mul_ps(k, pd));
    __m128 r2 = _mm_mul_ps(r, r);
    __m128 p = _mm_add_ps(s3, _mm_mul_ps(r2, s4)); p = _mm_add_ps(s2, _mm_mul_ps(r2, p)); p = _mm_add_ps(s1, _mm_mul_ps(r2, p));
    __m128 s = _mm_add_ps(r, _mm_mul_ps(_mm_mul_ps(r, r2), p));
    _mm_storeu_ps(out + i, _mm_add_ps(vx, _mm_mul_ps(vinv, _mm_mul_ps(s, s))));
  }
  for (; i < n; i++) out[i] = snake1(x[i], a, inv, sc, sh);
}

#if defined(__GNUC__)
__attribute__((target("avx2,fma")))
#endif
void row_avx2(const float* x, float* out, size_t n, float a, float inv, float sc, float sh) {
  const __m256 vsc = _mm256_set1_ps(sc), vsh = _mm256_set1_ps(sh);
  size_t i = 0;
  const __m256 va = _mm256_set1_ps(a), vinv = _mm256_set1_ps(inv), vip = _mm256_set1_ps(kInvPi);
  const __m256 pa = _mm256_set1_ps(kPiA), pb = _mm256_set1_ps(kPiB), pc = _mm256_set1_ps(kPiC), pd = _mm256_set1_ps(kPiD);
  const __m256 s1 = _mm256_set1_ps(kS1), s2 = _mm256_set1_ps(kS2), s3 = _mm256_set1_ps(kS3), s4 = _mm256_set1_ps(kS4);
  for (; i + 8 <= n; i += 8) {
    __m256 vx = _mm256_fmadd_ps(_mm256_loadu_ps(x + i), vsc, vsh), y = _mm256_mul_ps(va, vx);
    __m256 k = _mm256_round_ps(_mm256_mul_ps(y, vip), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    __m256 r = _mm256_fnmadd_ps(k, pa, y); r = _mm256_fnmadd_ps(k, pb, r); r = _mm256_fnmadd_ps(k, pc, r); r = _mm256_fnmadd_ps(k, pd, r);
    __m256 r2 = _mm256_mul_ps(r, r);
    __m256 p = _mm256_fmadd_ps(r2, s4, s3); p = _mm256_fmadd_ps(r2, p, s2); p = _mm256_fmadd_ps(r2, p, s1);
    __m256 s = _mm256_fmadd_ps(_mm256_mul_ps(r, r2), p, r);
    _mm256_storeu_ps(out + i, _mm256_fmadd_ps(vinv, _mm256_mul_ps(s, s), vx));
  }
  for (; i < n; i++) out[i] = snake1(x[i], a, inv, sc, sh);
}

using RowFn = void (*)(const float*, float*, size_t, float, float, float, float);
bool have_avx2_fma() {
#if defined(_MSC_VER)
  int r[4]; __cpuid(r, 0); if (r[0] < 7) return false;
  __cpuid(r, 1); bool fma = (r[2] >> 12) & 1, osx = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
  if (!(fma && osx && avx) || (_xgetbv(0) & 6) != 6) return false;
  __cpuidex(r, 7, 0); return (r[1] >> 5) & 1;
#elif defined(__GNUC__)
  return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#else
  return false;
#endif
}
RowFn pick_row() {
  if (!getenv("SNAKE_NO_AVX2") && have_avx2_fma()) return row_avx2;
  return row_sse2;
}
RowFn g_row = nullptr;

struct Job { const float* x; float* y; const float* a; size_t C, L, chunk, nchunks_per_row; };
void run_item(void* p, size_t idx) {
  const Job& j = *static_cast<const Job*>(p);
  size_t row = idx / j.nchunks_per_row, part = idx % j.nchunks_per_row, c = row % j.C;
  size_t b = part * j.chunk, e = b + j.chunk < j.L ? b + j.chunk : j.L;
  float a = j.a[c];
  g_row(j.x + row * j.L + b, j.y + row * j.L + b, e - b, a, 1.0f / a, 1.f, 0.f);
}

struct SnakeKernel {
  SnakeKernel(const OrtApi&, const OrtKernelInfo*) {}
  void Compute(OrtKernelContext* context) {
    Ort::KernelContext ctx(context);
    auto X = ctx.GetInput(0), A = ctx.GetInput(1);
    auto shape = X.GetTensorTypeAndShapeInfo().GetShape();
    size_t L = shape.back(), C = shape.size() >= 2 ? shape[shape.size() - 2] : 1, rows = 1;
    for (size_t i = 0; i + 1 < shape.size(); i++) rows *= shape[i];
    auto Y = ctx.GetOutput(0, shape);
    size_t chunk = 8192;
    Job j{X.GetTensorData<float>(), Y.GetTensorMutableData<float>(), A.GetTensorData<float>(), C, L, chunk, (L + chunk - 1) / chunk};
    size_t total = rows * j.nchunks_per_row;
    if (total * chunk < 32768 || total == 1) { for (size_t i = 0; i < total; i++) run_item(&j, i); }
    else ctx.ParallelFor(run_item, total, 0, &j);
  }
};

struct SnakeOp : Ort::CustomOpBase<SnakeOp, SnakeKernel> {
  void* CreateKernel(const OrtApi& api, const OrtKernelInfo* info) const { return new SnakeKernel(api, info); }
  const char* GetName() const { return "Snake"; }
  const char* GetExecutionProviderType() const { return "CPUExecutionProvider"; }
  size_t GetInputTypeCount() const { return 2; }
  ONNXTensorElementDataType GetInputType(size_t) const { return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT; }
  size_t GetOutputTypeCount() const { return 1; }
  ONNXTensorElementDataType GetOutputType(size_t) const { return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT; }
};
SnakeOp g_op;

// ---- AdaINSnake: Y = Snake(gamma1 * InstanceNorm(X) + beta, alpha), gamma1 = 1 + gamma (added inside), per channel.
// Inputs X [1,C,L], gamma [1,C,1], beta [1,C,1], alpha [1,C,1]; attribute epsilon. Two-pass mean/variance in double.
double row_sum(const float* x, size_t n) {
  double s = 0; size_t i = 0;
  for (; i + 256 <= n; i += 256) { float p[8] = {0}; for (size_t k = 0; k < 256; k += 8) for (int q = 0; q < 8; q++) p[q] += x[i + k + q];
    s += (double)p[0] + p[1] + p[2] + p[3] + p[4] + p[5] + p[6] + p[7]; }
  for (; i < n; i++) s += x[i];
  return s;
}
double row_sqdev(const float* x, size_t n, float m) {
  double s = 0; size_t i = 0;
  for (; i + 256 <= n; i += 256) { float p[8] = {0}; for (size_t k = 0; k < 256; k += 8) for (int q = 0; q < 8; q++) { float d = x[i + k + q] - m; p[q] += d * d; }
    s += (double)p[0] + p[1] + p[2] + p[3] + p[4] + p[5] + p[6] + p[7]; }
  for (; i < n; i++) { double d = x[i] - m; s += d * d; }
  return s;
}
bool g_onepass = getenv("ADAIN_ONEPASS") != nullptr;  // measured: no speed difference, two-pass is the safer default
struct AJob { const float *x, *g, *b, *a; float* y; size_t C, L; float eps; bool snake; };
void run_adain(void* p, size_t row) {
  const AJob& j = *static_cast<const AJob*>(p);
  size_t c = row % j.C; const float* x = j.x + row * j.L; float* y = j.y + row * j.L;
  float m, var;
  if (g_onepass) {  // one read pass: shifted sums (shift = first sample) accumulated in double per 256-sample block
    float x0 = x[0]; double s1 = 0, s2 = 0; size_t i = 0, n = j.L;
    for (; i + 256 <= n; i += 256) { float p[8] = {0}, q2[8] = {0};
      for (size_t k = 0; k < 256; k += 8) for (int q = 0; q < 8; q++) { float d = x[i + k + q] - x0; p[q] += d; q2[q] += d * d; }
      for (int q = 0; q < 8; q++) { s1 += p[q]; s2 += q2[q]; } }
    for (; i < n; i++) { double d = x[i] - x0; s1 += d; s2 += d * d; }
    double mu = s1 / n; m = (float)(x0 + mu); var = (float)(s2 / n - mu * mu); if (var < 0) var = 0;
  } else {
    m = (float)(row_sum(x, j.L) / j.L);
    var = (float)(row_sqdev(x, j.L, m) / j.L);
  }
  float sc = (1.f + j.g[c]) / std::sqrt(var + j.eps), sh = j.b[c] - m * sc;
  if (j.snake) { float a = j.a[c]; g_row(x, y, j.L, a, 1.0f / a, sc, sh); }
  else for (size_t i = 0; i < j.L; i++) y[i] = x[i] * sc + sh;
}
struct AdaINKernel {
  float eps = 1e-5f; bool snake;
  AdaINKernel(const OrtApi&, const OrtKernelInfo* info, bool sn) : snake(sn) {
    Ort::ConstKernelInfo ki(info); eps = ki.GetAttribute<float>("epsilon");
  }
  void Compute(OrtKernelContext* context) {
    Ort::KernelContext ctx(context);
    auto X = ctx.GetInput(0), G = ctx.GetInput(1), B = ctx.GetInput(2);
    auto shape = X.GetTensorTypeAndShapeInfo().GetShape();
    size_t L = shape.back(), C = shape[shape.size() - 2], rows = 1;
    for (size_t i = 0; i + 1 < shape.size(); i++) rows *= shape[i];
    auto Y = ctx.GetOutput(0, shape);
    AJob j{X.GetTensorData<float>(), G.GetTensorData<float>(), B.GetTensorData<float>(), snake ? ctx.GetInput(3).GetTensorData<float>() : nullptr,
           Y.GetTensorMutableData<float>(), C, L, eps, snake};
    if (rows * L < 16384) { for (size_t r = 0; r < rows; r++) run_adain(&j, r); }
    else ctx.ParallelFor(run_adain, rows, 0, &j);
  }
};
template <bool SN>
struct AdaINOp : Ort::CustomOpBase<AdaINOp<SN>, AdaINKernel> {
  void* CreateKernel(const OrtApi& api, const OrtKernelInfo* info) const { return new AdaINKernel(api, info, SN); }
  const char* GetName() const { return SN ? "AdaINSnake" : "AdaIN"; }
  const char* GetExecutionProviderType() const { return "CPUExecutionProvider"; }
  size_t GetInputTypeCount() const { return SN ? 4 : 3; }
  ONNXTensorElementDataType GetInputType(size_t) const { return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT; }
  size_t GetOutputTypeCount() const { return 1; }
  ONNXTensorElementDataType GetOutputType(size_t) const { return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT; }
};
AdaINOp<true> g_adain_snake; AdaINOp<false> g_adain;
}  // namespace

namespace st2 {
// Adds the "st2" custom-op domain (Snake, AdaINSnake, AdaIN: fused generator activations, see
// styletts2/speed/runtime/fuse_*.py) to a session; harmless for models that don't use it.
void AddCustomOps(Ort::SessionOptions& so) {
  static Ort::CustomOpDomain domain("st2");
  static std::once_flag once;
  std::call_once(once, [] { g_row = pick_row(); domain.Add(&g_op); domain.Add(&g_adain_snake); domain.Add(&g_adain); });
  so.Add(domain);
}
}  // namespace st2
