# StyleTTS2 voice engine: licences and obligations

Checked 2026-11-26 against the licence files of each component. This lists what a public release must do.
It isn't legal advice.

## Components

| Component | Licence | Shipped as | Obligation |
|---|---|---|---|
| This engine (`st2sapi.dll`, `st2say.exe`; `src/`) | ours: **GPL-3.0** (see below) | DLL + source | Publish the source under GPL-3.0 |
| espeak-ng (`libespeak-ng.dll`, `espeak-ng-data/`) | GPL-3.0-or-later | DLL + data, loaded at run time | Ship its licence; the engine must be GPL-compatible |
| onnxruntime (`st2_onnxruntime.dll`) | MIT (Microsoft) | DLL | Ship its `LICENSE` and `ThirdPartyNotices.txt` (both in `deps/ort.nupkg`) |
| StyleTTS2 code (architecture, export) | MIT (Aaron Li, 2023) | in the ONNX graphs | Keep the copyright notice |
| StyleTTS2 LibriTTS pre-trained weights | MIT code + **model terms** (README) | every model starts from them | **Tell listeners the voices are synthesised** (below) |
| Fine-tuning data (Breeze TTS renders) | Breeze licence: research only, free, no commercial use | the fine-tuned weights | `LICENSE-BREEZE`, `NOTICE`, model card "Derived from Breeze TTS 2..." (voicepack-v2/PLAN.md §4) |

## Why GPL-3.0 for the engine

The engine loads `libespeak-ng.dll` (GPL-3.0-or-later) into its process and calls it for every sentence. Distributing
the two together as one program makes the engine a covered work, so the engine is released under GPL-3.0. That
matches the Spoken Players engine, which builds espeak-ng in and is GPL-3.0 too. MIT components (onnxruntime,
StyleTTS2 code, the custom ops) are GPL-compatible.

## The StyleTTS2 model terms

From the StyleTTS2 README: "Before using these pre-trained models, you agree to inform the listeners that the speech
samples are synthesized by the pre-trained models, unless you have the permission to use the voice you synthesize."
Our voices are synthetic (designed with Breeze, not cloned from people who granted permission), so a release must
say so publicly:
- the installer's first page and the addon's description: "All voices are synthesised by AI (StyleTTS2, Breeze TTS)."
- the model card shipped with the voices.

## Before a release

1. `LICENSE` (GPL-3.0) and the source for `src/`: public at https://github.com/androosio/quest-to-speech-engine
   (private until the release; make it public before or with the first binary release).
2. `licenses/`: espeak-ng GPL-3.0, onnxruntime MIT + ThirdPartyNotices, StyleTTS2 MIT, LICENSE-BREEZE, NOTICE.
3. The synthetic-voice notice in the installer, the addon description and the model card.
4. Code signing: WoW only loads signed voice engines. A release is signed by the release workflow with a certificate
   made for that build only (its key deleted in the build), and the setup trusts its `engine.cer`; `install.ps1` uses
   a throwaway self-signed certificate per install for dev builds (README, Signing). There is no kept signing key.
