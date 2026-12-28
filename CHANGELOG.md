# Changelog

The voice engine and the voices it installs. The addon has its own changelog.

## Unreleased

- Books and letters: the next page now starts without a short wait. The addon prepares the next page while the one before is read, and its first sentence was made a second time when the page began.
- When reading is stopped, the engine no longer goes on preparing the rest of the stopped line or page in the background.

## 1.4.0 (2026-12-17)

- The setup and the voice engine are now signed with a certificate Windows recognises. The setup no longer adds a certificate of its own to your PC, and updating removes the one an earlier version added.
- The setup no longer freezes for a few seconds after the first Next when voices are already installed, and it says when it is waiting for Hugging Face.
- The first line from each voice starts much sooner, most noticeably on slow PCs and the Steam Deck. The setup now prepares the voice models as it installs them, instead of leaving it to the first time you hear each one. The voices take about 2 GB on disk, and the copies that earlier versions made for each voice you heard, up to another 2 GB, are removed.
- A new narrator voice, the Wizard. This needs an addon version that lists it.
- The Irish narrators and all the human and undead voices are retrained, and some ordinary humans have a new voice. Updating downloads these two voice models again.
- The dracthyr voices, which read slowly, and Toddy's now read faster, without a change in pitch.
- The addon can give a single line an effect, such as a ghost's echo for an ancestral spirit, without a separate voice for it. This needs an addon version that uses it.
- Windows: the engine no longer lets onnxruntime, the Microsoft library that runs the voices, log usage events to Windows' diagnostic data service, which may send them to Microsoft depending on your Windows privacy settings.
- For voice makers: `speed.txt` in a voice's style folder sets each speaker's own reading speed, and the `{fx:...}` code sets a line's effect. Both are described in the README.

## 1.3.1 (2026-12-09)

- Short lines without a full stop, such as "Hi" or "I see", no longer come out as noise on some voices, and longer ones no longer end early with a click.
- Interjections said alone, such as "Hey", "Eh?", "Psst!" and "Ahem", are now spoken instead of skipped.
- "Shh" is now said as "shush" instead of a garbled sound.

## 1.3.0 (2026-12-08)

- More voices for ordinary citizens.
- New voices for elementals, with an effect of their own: a deep voice in a large hall.

## 1.2.2 (2026-12-07)

- Linux: the download no longer contains a Windows program of its own, which some virus scanners flagged by mistake. `install.sh` now sets the voices up itself, and checks the setup it downloads before running it.
- Linux: uninstalling waits until the voices are really gone, and Bottles bottles use their own runner.

## 1.2.1 (2026-12-07)

- The voices can be installed without the setup, with a script you can read first: see [Installing without the setup](README.md#installing-without-the-setup).
- Each download can be checked to have been built from this repository, with `gh attestation verify`.
- Linux: installing on a Steam Deck works. The voice downloads failed there before.

## 1.2.0 (2026-12-06)

- Every voice is now about three times faster to make on slow CPUs, such as a Steam Deck's. Updating downloads all the voice models again.

## 1.1.0 (2026-12-06)

- Livelier voices: nearly all of them read with more expression than before.
- Shouts are graded: a short cry, a word in capitals or "!!" is shouted harder than an ordinary sentence ending in "!".
- Very short sentences, such as "Sit, sit.", are much clearer. On a slow CPU, a line that opens with one can take longer to start.

## 1.0.2 (2026-12-05)

- Slow CPUs: speech starts sooner, with much shorter silences between sentences. On a Steam Deck under load, the first words came after 1.4 seconds instead of 3.2.

## 1.0.1 (2026-12-05)

- The setup lets you choose the install folder. The default is now `C:\Program Files\Quest To Speech`. To move voices you already have, uninstall them first.
- The setup's progress bar now fills while the voices download.

## 1.0.0 (2026-12-04)

First public release.

- A voice engine for the Quest To Speech addon that runs on your own CPU: no graphics card needed, and no internet connection once the voices are installed.
- Voices in a range of accents, with effects for characters such as ghosts, demons and dragons.
- A setup for Windows that downloads the voices, and on a later run only the ones that changed.
- Linux support, through Wine or Proton.
