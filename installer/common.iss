; What the setup (QuestToSpeechVoices.iss) shares with its build. tools\Build-Installer.ps1 passes Version, Engine (the
; signed release package: pkg\QuestToSpeechEngine or an unzipped QuestToSpeechEngine.zip), Build (installer\build, with
; voices.iss, voices-code.iss and the voices' small files) and RepoRoot.

#define AppName "Quest To Speech StyleTTS2 Voices"
#define Publisher "Quest To Speech"
; Never change it: Windows knows the installed setup by it, and a newer setup finds it by it. (Not the old Spoken
; Players voicepack's: the two install side by side.)
#define AppGuid "D437CA1B-0875-4AA4-B32C-EB24E62D3A51"
#define AppId "{{" + AppGuid + "}"
#define SetupName "QuestToSpeechVoices-Setup"
; Where install.ps1 installs (its -App default): the setup installs there too, so either finds the other's install.
#define AppDirName "StyleTTS2 Voices"
; The engine's COM class, as install.ps1 registers it (its $Clsid): the uninstaller's fallback removes it. Used in [Code]
; strings only (elsewhere its brace would have to be doubled).
#define Clsid "{6B0E7E21-5C3F-4D8A-9F0B-2A4C1E9D7B31}"
#define Tokens "SOFTWARE\Microsoft\Speech\Voices\Tokens"
; install.ps1's voices: QuestToSpeech_st2_<voice> (the Spoken Players voices, QuestToSpeech_<model>, are never touched).
#define TokenPrefix "QuestToSpeech_st2_"

#ifndef Version
  #error Build with tools\Build-Installer.ps1 (it passes Version, Engine, Build and RepoRoot)
#endif
