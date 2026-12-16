// Test host for the REAL engine DLL (2026-12-03, owner: "could the test page use the real dll so I can type any text and have it
// read back?"). Loads st2sapi.dll from a voices folder (the staged install layout: st2sapi.dll, models\, styles\, espeak) WITHOUT
// installing or registering anything: DllGetClassObject -> the engine object, a voice token kept under
// HKCU\SOFTWARE\QuestToSpeechTest\Tokens\<folder> (not a SAPI voice: never listed anywhere), then the engine's own
// ISpTTSEngine::Speak with "{sp:N}text", exactly as SAPI calls it for WoW. Token values as install.ps1 writes them (ModelPath from
// model.txt, EspeakVoice from espeak.txt, StyleDir, DataDir, ShoutBlend 20, Streaming default), except DirectPlayback = 0 so the
// audio comes back to this host (24 kHz 16 bit mono, what direct playback plays in game) instead of the speakers.
//   st2host.exe <voices dir>      then one request per stdin line (UTF-8, tab separated):
//     <style folder>\t<speaker>\t<rate -10..10>\t<out.wav>\t<text>      ->  "OK <seconds to synthesise> <audio seconds>" | "ERR <why>"
//   While it speaks, <out.wav>.pcm grows chunk by chunk (raw 16 bit mono at the voice's rate), for a caller that streams it (2026-12-03).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sapi.h>
#include <sapiddk.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

static const CLSID CLSID_St2Engine = {0x6b0e7e21, 0x5c3f, 0x4d8a, {0x9f, 0x0b, 0x2a, 0x4c, 0x1e, 0x9d, 0x7b, 0x31}};

static std::wstring W(const std::string& s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n); return w;
}
static std::string FirstLine(const std::string& path, const std::string& def) {
  std::ifstream f(path); std::string l; if (!f || !std::getline(f, l)) return def;
  while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back(); return l.empty() ? def : l;
}
static bool Exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The engine site: collects what the engine writes. No actions (never aborts), rate from the request, volume 100.
struct Site : ISpTTSEngineSite {
  std::vector<char> pcm; long rate = 0; FILE* live = nullptr;  // live: <out>.pcm, each chunk as the engine writes it (the page streams it)
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (riid == IID_IUnknown || riid == __uuidof(ISpTTSEngineSite) || riid == __uuidof(ISpEventSink)) { *ppv = this; return S_OK; }
    *ppv = nullptr; return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP AddEvents(const SPEVENT*, ULONG) override { return S_OK; }
  STDMETHODIMP GetEventInterest(ULONGLONG* p) override { *p = 0; return S_OK; }
  STDMETHODIMP_(DWORD) GetActions() override { return 0; }
  STDMETHODIMP Write(const void* b, ULONG n, ULONG* w) override {
    pcm.insert(pcm.end(), (const char*)b, (const char*)b + n); if (w) *w = n;
    if (live) { fwrite(b, 1, n, live); fflush(live); }
    return S_OK;
  }
  STDMETHODIMP GetRate(long* r) override { *r = rate; return S_OK; }
  STDMETHODIMP GetVolume(USHORT* v) override { *v = 100; return S_OK; }
  STDMETHODIMP GetSkipInfo(SPVSKIPTYPE* t, long* n) override { *t = SPVST_SENTENCE; *n = 0; return S_OK; }
  STDMETHODIMP CompleteSkip(long) override { return S_OK; }
};

struct Voice { ISpTTSEngine* eng = nullptr; WAVEFORMATEX* fmt = nullptr; GUID fmtId{}; };

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: st2host <voices dir>\n"); return 2; }
  std::string dir = argv[1];
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  HMODULE dll = LoadLibraryA((dir + "\\st2sapi.dll").c_str());
  if (!dll) { printf("ERR cannot load %s\\st2sapi.dll (%lu)\n", dir.c_str(), GetLastError()); return 1; }
  auto getClass = (HRESULT(WINAPI*)(REFCLSID, REFIID, void**))GetProcAddress(dll, "DllGetClassObject");
  IClassFactory* factory = nullptr;
  if (!getClass || FAILED(getClass(CLSID_St2Engine, IID_IClassFactory, (void**)&factory))) { printf("ERR no engine class\n"); return 1; }
  printf("READY\n"); fflush(stdout);
  std::map<std::string, Voice> voices;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::vector<std::string> f; size_t a = 0;
    for (int i = 0; i < 4; i++) { size_t b = line.find('\t', a); if (b == std::string::npos) break; f.push_back(line.substr(a, b - a)); a = b + 1; }
    if (f.size() < 4) { printf("ERR bad request\n"); fflush(stdout); continue; }
    std::string folder = f[0], out = f[3], text = line.substr(a);
    int speaker = atoi(f[1].c_str()); long rate = atol(f[2].c_str());
    auto t0 = std::chrono::steady_clock::now();
    Voice& v = voices[folder];
    if (!v.eng) {
      std::string sd = dir + "\\styles\\" + folder;
      if (!Exists(sd)) { printf("ERR no style folder %s\n", folder.c_str()); fflush(stdout); voices.erase(folder); continue; }
      std::string m = FirstLine(sd + "\\model.txt", folder), model = dir + "\\models\\" + m + ".onnx";
      if (!Exists(model) && !Exists(dir + "\\models\\" + m + ".front.onnx") && !Exists(dir + "\\models\\" + m + ".front.ort")) model = dir + "\\model.onnx";
      ISpObjectToken* tok = nullptr;
      HRESULT hr = CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_ALL, IID_ISpObjectToken, (void**)&tok);
      if (SUCCEEDED(hr)) hr = tok->SetId(nullptr, (L"HKEY_CURRENT_USER\\SOFTWARE\\QuestToSpeechTest\\Tokens\\" + W(folder)).c_str(), TRUE);
      if (FAILED(hr)) { printf("ERR token 0x%08lx\n", (unsigned long)hr); fflush(stdout); voices.erase(folder); continue; }
      tok->SetStringValue(L"ModelPath", W(model).c_str());
      tok->SetStringValue(L"EspeakVoice", W(FirstLine(sd + "\\espeak.txt", "en-us")).c_str());
      tok->SetStringValue(L"StyleDir", W(sd).c_str());
      tok->SetStringValue(L"DataDir", W(dir).c_str());
      tok->SetDWORD(L"Threads", 0); tok->SetDWORD(L"ShoutBlend", 20); tok->SetDWORD(L"IdleMinutes", 15); tok->SetDWORD(L"DirectPlayback", 0);
      ISpObjectWithToken* wt = nullptr;
      hr = factory->CreateInstance(nullptr, __uuidof(ISpTTSEngine), (void**)&v.eng);
      if (SUCCEEDED(hr)) hr = v.eng->QueryInterface(__uuidof(ISpObjectWithToken), (void**)&wt);
      if (SUCCEEDED(hr)) { hr = wt->SetObjectToken(tok); wt->Release(); }
      tok->Release();
      WAVEFORMATEX want{}; want.wFormatTag = WAVE_FORMAT_PCM; want.nChannels = 1; want.nSamplesPerSec = 24000; want.wBitsPerSample = 16;
      want.nBlockAlign = 2; want.nAvgBytesPerSec = 48000;
      if (SUCCEEDED(hr)) hr = v.eng->GetOutputFormat(&SPDFID_WaveFormatEx, &want, &v.fmtId, &v.fmt);
      if (FAILED(hr)) { printf("ERR engine 0x%08lx (see %%LOCALAPPDATA%%\\StyleTTS2 Voices\\st2sapi.log)\n", (unsigned long)hr); fflush(stdout); if (v.eng) v.eng->Release(); voices.erase(folder); continue; }
    }
    std::wstring wt = W("{sp:" + std::to_string(speaker) + "}" + text);
    SPVTEXTFRAG frag{}; frag.State.eAction = SPVA_Speak; frag.State.Volume = 100; frag.State.LangID = 0x409;
    frag.pTextStart = wt.c_str(); frag.ulTextLen = (ULONG)wt.size();
    Site site; site.rate = rate; site.live = fopen((out + ".pcm").c_str(), "wb");
    HRESULT hr = v.eng->Speak(0, v.fmtId, v.fmt, &frag, &site);
    if (site.live) fclose(site.live);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (FAILED(hr)) { printf("ERR speak 0x%08lx\n", (unsigned long)hr); fflush(stdout); continue; }
    const WAVEFORMATEX& w = *v.fmt;
    std::ofstream o(out, std::ios::binary);
    uint32_t data = (uint32_t)site.pcm.size(), riff = 36 + data, fl = 16;
    o.write("RIFF", 4); o.write((char*)&riff, 4); o.write("WAVEfmt ", 8); o.write((char*)&fl, 4); o.write((const char*)&w, 16);
    o.write("data", 4); o.write((char*)&data, 4); o.write(site.pcm.data(), data);
    printf("OK %.2f %.2f\n", secs, data / (double)w.nAvgBytesPerSec); fflush(stdout);
  }
  return 0;
}
