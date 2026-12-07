# Quest To Speech engine (StyleTTS2)

A Windows SAPI 5 text-to-speech engine that runs fine-tuned StyleTTS2 voices on the CPU, for the Quest To Speech
World of Warcraft addon. WoW's `C_VoiceChat.SpeakText` reaches it through SAPI: one voice token per voice model, the
speaker picked by a `{sp:N}` code at the start of the text.

On Linux, WoW runs through Wine or Proton and the same engine and voices go into its prefix: `wine/` (its
[README](wine/README.md)) builds `QuestToSpeechVoices-Linux.zip`, which runs the setup there and adds SapiFix, what
Wine's SAPI lacks for WoW. Tested with WoW on CachyOS (Steam, Proton).

- `src/st2core.*`: text (espeak-ng IPA, loaded at run time) to tokens to onnxruntime (C++ API, CPU) to 24 kHz PCM.
  Whole-sentence synthesis by default; optional chunked streaming (`<model>.front.onnx` + `<model>.gen.onnx`).
- `src/st2ops.cpp`: fused activation custom ops (Snake, AdaIN+Snake): exact, 25-35% faster than the plain graph.
- `src/st2sapi.cpp`: the COM/SAPI engine (`ISpTTSEngine`), prefetch cache, timing log.
- `src/st2say.cpp`: test CLI (no SAPI).
- `install.ps1`: installer: copies the build, signs the DLLs (WoW only loads signed engines) or, for a release, trusts
  its certificate (`engine.cer`; see Signing), and registers the voices. `-Register` / `-Unregister`: the same without
  copying, for the setup.
- `installer/`: the Inno Setup setup (`QuestToSpeechVoices-Setup.exe`): engine + voices, models from Hugging Face.
- `build.cmd`: the MSVC build (`build.sh` runs it from WSL); `tools/`: release signing, setup build, `voices-info.py`.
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
| `{u:N}` | ignored; makes every request unique, because WoW replays an identical request (voice, text, rate) from its own cache, which direct playback leaves silent |
| `{stop}` | stop the line the engine is playing itself (direct playback) with a short fade; the addon sends it silently |

A short sentence (under 8 letters) on a v2 model is said with a carrier sentence after it and cut at its own end with the model's
per-token durations (2026-12-05: alone, "Sit, sit." came out "Z said"; 27 voices x 22 short sentences, Whisper: 88% -> 96% right).

A text with nothing speakable (`{sp:0}.`) renders no audio: the addon uses it to load a voice's model early.

## Voice token values (written by install.ps1)

`ModelPath`, `StyleDir`, `DataDir`, `EspeakVoice` (en-us; en-029 for trolls), `Threads` (0 = physical cores - 2,
clamped to 2-8; with 4 cores or fewer, one per core when the cores run two threads each, else all but one), `ShoutBlend` (0-100, shout style mixed into sentences ending in "!"), `ShoutStrong` (0-100, default 80: the share for a clear shout, 4 words or fewer and not a greeting/thanks/praise/reply, an ALL-CAPS word or "!!"), `LivelyBlend` (0-100, default 50: the speaker's `<N>_lively.bin` mixed into its calm style; `lively.txt` in the style folder, "<speaker> <0-100>" per line, overrides it per voice), `Streaming` (0/1, default 1:
used when the `.front.onnx` + `.gen.onnx` pair is installed), `DirectPlayback` (0/1, default 1: in WoW the engine
plays its own 24 kHz audio through WASAPI and hands WoW silence of the same length, because WoW asks SAPI for 16 kHz;
WoW's master volume, mute and sound device then don't apply; WASAPI failure falls back to the normal path).
When the caller asks for another rate the engine resamples itself (`src/st2resample.h`, Kaiser sinc): SAPI's own
converter has no anti-alias filter.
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

## Releases

`.github/workflows/release.yml` builds the engine on GitHub's Windows runner (onnxruntime and espeak-ng downloads pinned
by SHA-256), runs an espeak smoke test with `st2say.exe` (not shipped), signs the DLLs with a certificate made for that
build (`tools/Sign-Release.ps1`, timestamped; see Signing) and publishes `QuestToSpeechEngine.zip` (engine,
espeak-ng-data, `engine.cer`, `install.ps1`, licences; no voices):

- push a tag `v<major>.<minor>.<patch>`: a GitHub release;
- Actions tab, Run workflow: the pre-release "Test build" (tag `test-build`), replaced on each run.

It needs no secrets. The workflow then builds the setup from the packaged engine (The setup, below) and
`QuestToSpeechVoices-Linux.zip` (`wine/Build-Wine.ps1`), and publishes both beside the zip. Everything the build takes in is pinned: the GitHub actions by commit, onnxruntime, espeak-ng and Inno
Setup by SHA-256 (`tools/Get-Pinned.ps1`); to update one, change its version and its commit or hash together.

## Signing

WoW only loads a voice engine whose signature Windows trusts, and the same for the DLLs it loads. There is no kept
signing key (2026-12-03): a key every install trusted could, if it leaked, sign anything for every player's PC.

- **A release.** The workflow makes a self-signed code-signing certificate for that build only ("Quest To Speech
  StyleTTS2 Engine (build <version>)"), signs the DLLs with it and deletes its private key in the same step
  (`tools/Sign-Release.ps1`). Its public part ships as `engine.cer`; the setup has the PC trust it (Trusted Root and
  Trusted Publishers), with no PowerShell, on Windows and under Wine alike. An update untrusts the previous release's
  certificate; uninstalling removes it.
- **A dev build** (`install.ps1`, no `engine.cer`), or `install.ps1 -LocalCert`: a certificate made on the PC, its
  private key deleted straight after signing.
- The setup itself is unsigned, so Windows shows "Windows protected your PC" when it is run. Only a certificate from a
  public authority changes that (and only once Windows has seen enough downloads).

## Installing without the setup

For anyone who would rather not run an unsigned .exe, or trust a certificate made by someone else. Every step is a
PowerShell script you can read first, and nothing from this project goes into the PC's certificate stores.

1. Download `QuestToSpeechEngine.zip` from the
   [latest release](https://github.com/androosio/quest-to-speech-engine/releases/latest) and unzip it. It holds the engine (signed at build time;
   `-LocalCert` signs it again below), `install.ps1` and `voices-list\` (the voices list the setup is built from).
2. In a PowerShell window (no admin needed), in that folder:

       Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
       .\install.ps1 -Download

   This downloads the voices (about 2 GB) from Hugging Face at the commit in `voices-list\voices-info.txt`, and checks
   each file's SHA-256 against that list. If it stops, run it again: files already downloaded and matching are kept.
3. Close WoW. In an **administrator** PowerShell, in the same folder:

       Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
       .\install.ps1 -LocalCert

   This copies everything to `C:\Program Files\Quest To Speech` (`-App` for another folder) and registers the voices.
   WoW only loads a signed engine, so the script creates a certificate on your PC and trusts it. It then signs the
   engine's DLLs with it and deletes the private key, so the certificate can't sign anything else. The release's
   `engine.cer` is not used.

To remove it: `.\install.ps1 -Remove` (admin). It deletes the folder, the voices and the certificate.

To build the engine yourself as well, see Building. Then `install.ps1 -Download` puts the voices beside your build,
taking the list from `installer\`, and `install.ps1` signs the build on your PC, since a build has no `engine.cer`.

## The setup

`QuestToSpeechVoices-Setup.exe` installs to `C:\Program Files\Quest To Speech` by default (install.ps1's folder; `C:\Program Files\StyleTTS2 Voices`,
the default until v1.0.0, where the old Spoken Players voicepack has that folder or install.ps1 installed there); a first
install asks for the folder (silent: `/DIR="D:\folder"`), a later setup installs where the last one did without asking
(to move the voices: uninstall, then install), and install.ps1 uses that folder too. It installs the release
package, each voice's small files (style `.bin` files, `model.txt`, `espeak.txt`), and the accent-group models, which it
downloads from Hugging Face (each checked by SHA-256, from the commit the setup was built at; every URL is listed on the
Ready page) or takes from a `voices\` folder beside it. Then it does what `install.ps1 -Register` does, in its own code, with no
PowerShell (so it also runs under Wine): trust `engine.cer` (crypt32; see Signing), register the engine and one voice per
`styles\<voice>`; command line `/MAXMODELS=n /IDLEMINUTES=n`, default auto and 15.

Voices installed already (by a setup or install.ps1): it lists each group as new, changed or unchanged and offers
**Update** (download only the models that differ; optionally remove installed voices it does not have), **Full
reinstall** or **Uninstall** (starts the installed uninstaller, the one in Windows' Settings, Apps, and closes). `voices-installed.txt` (SHA-256 and size of each installed file, written as it installs) makes that check
instant; without it the models are hashed once. Models are downloaded into `downloads\` first, so a cancelled setup
changes nothing and the next run reuses them. Silent: `/SILENT /MODE=update|full /KEEPOLD=1`.

**Voices list.** `installer/voices-info.txt` (committed) lists every voice file as `<sha256> <size> <path>`, path in the
Hugging Face repository: `<group>/<model>.onnx` and `<group>/styles/<voice>/<file>`. Write it with
`tools/voices-info.py local <folder>` (install.ps1's `models\` + `styles\` layout, e.g. `st2sapi_build\out`, or the
Hugging Face one; `--stage DIR` also writes the upload folder, adding missing `model.txt`/`espeak.txt`) or
`tools/voices-info.py hf` (from the published repository).

**Hugging Face source: a placeholder for now.** `installer/voices-source.json` names the repository (`repo`, optional
pinned `revision`). It is `sahnetee/spoken-players` (the old Piper voices, none of these files) with `"placeholder":
true`, so the build only warns. When the StyleTTS2 models are published: upload the `--stage` folder, set `repo`, set
`placeholder` to `false`, run `tools/voices-info.py hf`, commit both files.

**Build** (Windows, Inno Setup 6: `winget install JRSoftware.InnoSetup`):

    .\tools\Build-Installer.ps1 -Engine <unzipped QuestToSpeechEngine>                  # out-setup\
    .\tools\Build-Installer.ps1 -Engine <...> -Local C:\Users\<you>\st2sapi_build\out   # out-setup\local\ + voices\

`-Local` takes the small files from that folder and copies the models Hugging Face lacks into `voices\` beside the
setup (with the placeholder: all of them; keep the folder with the setup). `-Unsigned` builds from a dev engine to test
the build only (the setup refuses to register it); `-NoCompile` stops before ISCC.
