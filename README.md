# Quest To Speech engine (StyleTTS2)

A Windows SAPI 5 text-to-speech engine that runs fine-tuned StyleTTS2 voices on the CPU, for the Quest To Speech
World of Warcraft addon. WoW's `C_VoiceChat.SpeakText` reaches it through SAPI: one voice token per voice model, the
speaker picked by a `{sp:N}` code at the start of the text.

- `src/st2core.*`: text (espeak-ng IPA, loaded at run time) to tokens to onnxruntime (C++ API, CPU) to 24 kHz PCM.
  Whole-sentence synthesis by default; optional chunked streaming (`<model>.front.onnx` + `<model>.gen.onnx`).
- `src/st2ops.cpp`: fused activation custom ops (Snake, AdaIN+Snake): exact, 25-35% faster than the plain graph.
- `src/st2sapi.cpp`: the COM/SAPI engine (`ISpTTSEngine`), prefetch cache, timing log.
- `src/st2say.cpp`: test CLI (no SAPI).
- `install.ps1`: test installer: copies the build, signs the DLLs (WoW only loads signed engines), registers the voices.
- `LICENSING.md`: licences and what a release must include (the engine is GPL-3.0 because of espeak-ng).

## How WoW plays it

WoW renders a whole `SpeakText` request before it plays any of it, so the wait before a line is the time to
synthesise its whole first piece. The addon therefore sends a line's first sentence on its own, and the engine
understands these codes at the start of the text:

| Code | Meaning |
|---|---|
| `{sp:N}` | speaker N (style files `styles/<model>/<N>_calm.bin`, `<N>_shout.bin`) |
| `{trim}` | drop the model's ~0.2 s of leading silence from the first sentence |
| `{pre}` | prefetch: synthesise the text's sentences into a cache in the background, return no audio |

A text with nothing speakable (`{sp:0}.`) renders no audio: the addon uses it to load a voice's model early.

## Voice token values (written by install.ps1)

`ModelPath`, `StyleDir`, `DataDir`, `EspeakVoice` (en-us; en-029 for trolls), `Threads` (0 = physical cores - 2,
clamped to 2-8), `ShoutBlend` (0-100, shout style mixed into sentences ending in "!"), `Streaming` (0/1).
Engine log: `%LOCALAPPDATA%\StyleTTS2 Voices\st2sapi.log` (load time, memory, time to first speech per line).

## Building

`build.sh` (from WSL) builds the Linux test CLI with g++ and the Windows DLL + CLI with MSVC through `cmd.exe`, into
`C:\Users\<you>\st2sapi_build\out`. It needs `deps/` (not in git): the onnxruntime NuGet package unpacked in
`deps/ort` (1.32, CPU) and the espeak-ng Windows install.

## Models

Models are made on the training side (`voice-training/styletts2`): fine-tune (`train_st2.py` + a config), export
(`export_onnx.py`, 5 diffusion steps in the graph), `dedup_onnx.py`, `make_rt_model.sh` (fused ops),
`make_styles.py` (style files from the fine-tune's encoders); `make_stream_model.sh` for the streaming pair.
Benchmark harness: `speed/bench.py`.
Models exported since 2026-11-28 also output `dur` (per-token durations; the front graph passes it through): the engine then
cuts the end-of-sentence pop in the final punctuation token, as `render_ckpt.py` does. Older models still load (50-sample trim).
