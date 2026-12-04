# Quest To Speech voices on Linux

World of Warcraft on Linux runs through Wine or Proton, and so do the voices: they go into the same
Wine prefix as WoW. `QuestToSpeechVoices-Wine.exe` sets that up, with SapiFix, which WoW's text to
speech needs there, and tells WoW to speak with these voices: under Wine it speaks with two voices
of its own instead ("en_US male" and "en_US female").

This is a port of the Spoken Players voicepack's Linux support
([f-rolf/spoken-players-voicepack](https://github.com/f-rolf/spoken-players-voicepack), `wine/`,
by Dielerorn and f-rolf, GPL-3.0). SapiFix is the same one: if you have both voicepacks, they share it.

## Set it up

1. Install the [Quest To Speech addon](https://www.curseforge.com/wow/addons/quest-to-speech-qts),
   as on Windows.
2. Close World of Warcraft (and Battle.net).
3. Download [`QuestToSpeechVoices-Linux.zip`](https://github.com/androosio/quest-to-speech-engine/releases/latest/download/QuestToSpeechVoices-Linux.zip),
   unzip it, open a terminal in its folder, and run:

   ```
   bash install.sh
   ```

   It finds the Wine prefix WoW is installed in (Steam, also as a Flatpak or Snap, Lutris, Heroic,
   Faugus, umu-launcher, plain Wine) and runs the voices' Windows setup in it, with the Proton or
   Wine that prefix already uses. Nothing else needs installing.
4. The setup installs the voice engine and downloads every voice from Hugging Face (about 1.2 GB).
5. It checks that the voices speak, silently, and says Done. Start WoW (restart it if it was open)
   and type `/qts` for the addon's settings.

When there are new voices (the addon says so), download the new zip and run its `bash install.sh`: only the voices that
changed are downloaded.

| | |
|---|---|
| `bash install.sh --wizard` | the voices' setup window instead of a silent install |
| `bash install.sh --prefix DIR` | WoW's prefix, when it is not found or there are several (the folder with `drive_c` in it) |
| `bash install.sh --test` | checks again that the voices speak (silently) |
| `bash install.sh --uninstall` | takes it out: the voices, their engine, and SapiFix and WoW's setting unless Spoken Players uses them too |
| `bash install.sh --dry-run` | says what it would run, and runs nothing |

### Without the terminal

Run `QuestToSpeechVoices-Wine.exe` inside WoW's prefix the way your launcher runs other programs
there, with Battle.net closed:

| Launcher | How |
|---|---|
| Lutris | select Battle.net, then "Run EXE inside Wine prefix" in its Wine menu |
| Bottles | the bottle's "Run Executable..." |
| Heroic | the game's settings: "Run EXE on Prefix" |
| Steam (Battle.net as a non-Steam game) | `protontricks-launch --appid <its id> QuestToSpeechVoices-Wine.exe` |

## Needs

Proton 10 or newer, or Wine 10 or newer. The voice engine runs on the CPU.

## When it says nothing

- Restart WoW after setting it up: WoW looks for voices when it starts.
- WoW lists only "en_US male" and "en_US female" (Options, Accessibility, Text to Speech): it is
  not told to speak with Windows' voices. Run `bash install.sh` again with WoW closed, or type
  `/console winePlatformTTS 1` in WoW and restart it.
- `bash install.sh --test`: says the voices speak, or what went wrong.
- What the last run printed: `~/.cache/quest-to-speech/install.log` (Wine's output).
- The logs, in the prefix under `drive_c/users/<you or steamuser>/AppData/Local/`:
  `SapiFix/setup.log` (this setup), `SapiFix/voicepack-setup.log` (the voices' setup),
  `SapiFix/sapifix.log` (what WoW asks of it; the text of each line too while an empty file named
  `verbose` is beside it) and `StyleTTS2 Voices/st2sapi.log` (the voice engine).

## What it does

WoW's text to speech uses Windows' speech API (SAPI), except under Wine: there it speaks with two
voices of its own (Vivox's), unless its setting `winePlatformTTS` is on ("Use Windows TTS on Wine.
Disabled by default as it can cause crashes"). Wine has a SAPI, but not all that WoW uses:

| WoW does | Wine's SAPI |
|---|---|
| says each line as SAPI XML, `<bookmark mark='Start'/>...<bookmark mark='End'/>` around the text | reads SSML only: the line is refused |
| writes the line to a WAV file (`ISpStream::BindToFile`) | not there |
| follows the speech by its events (`SetInterest`, `GetEvents`, notifications) | not there |
| (a WAV in another format than the voice's) | converts with a resampler Proton lacks: nothing is written |

`QuestToSpeechVoices-Wine.exe`, in the prefix:

1. runs the voices' setup (beside it, else its own release's, downloaded from the engine's GitHub
   releases and run only if its SHA-256 is the one this file was built with). The setup
   registers the voices in its own code, with no PowerShell, which Wine lacks;
2. trusts the engine's certificate (`engine.cer`): the setup does it with crypt32, and this writes
   it into the trust stores' registry keys too, in case Wine did not keep it;
3. trusts SapiFix's certificate (it is signed as the engine is: WoW loads no SAPI engine whose
   signature it does not trust) and installs SapiFix (`sapifix.dll`, in `C:\Program Files\SapiFix`),
   the *TreatAs* class of SAPI's SpVoice and SpStream, so WoW gets it where it asks for them. Its
   voice passes the speaking on to Wine's, the SAPI XML turned into SSML that Wine reads into the
   same rate, pitch and volume, split at the bookmarks, and raises the events itself; its stream
   writes the WAV, converting the voice's format to the file's. Wine registers its SAPI again on
   every Proton update; that keeps a TreatAs, so SapiFix stays;
4. sets WoW up, in each of its game folders (`Wow.exe`, `WowT.exe`, `WowB.exe`: retail, its test
   realms and betas, WoW Forever; `WowClassic*.exe`: Classic): `winePlatformTTS` on in
   `WTF\Config.wtf`, and Wine's DXCore off for the game. The engine's ONNX Runtime looks for GPUs
   through DXCore as it loads a voice; Wine's DXCore opens an OpenGL context to do it, which fails
   in WoW's process, and Wine stops the game. The engine speaks on the CPU anyway;
5. says a line the way WoW does, into a file, to check it works (silently: never played).

The voices themselves, the engine and the models, are the Windows ones, unchanged.

## Building

On Windows, with Visual Studio's C++ build tools (the "Desktop development with C++" workload, as
the engine's build needs):

```
powershell -ExecutionPolicy Bypass -File wine\Build-Wine.ps1
```

builds `QuestToSpeechVoices-Linux.zip` (`QuestToSpeechVoices-Wine.exe`, with `sapifix.dll` in it,
`install.sh` and this file) into `out-wine\`, its parts in `out-wine\build\`. It signs
`sapifix.dll` with a certificate made for the build, its private key deleted straight after; no
administrator, and this PC never trusts it.

| File | What it is |
|---|---|
| `sapifix.c`, `sapifix.def` | SapiFix: the voice, the stream, their registration, the log (Spoken Players', unchanged) |
| `setup.c`, `setup.rc` | `QuestToSpeechVoices-Wine.exe` (`/quiet`, `/test`, `/uninstall`, `/novoicepack`) |
| `install.sh` | finds WoW's prefix and its Proton or Wine, and runs the .exe in it |
| `Build-Wine.ps1` | the build |
