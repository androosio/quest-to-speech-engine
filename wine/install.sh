#!/usr/bin/env bash
# Sets the Quest To Speech voices up for World of Warcraft on Linux, in the Wine or Proton prefix WoW is installed in,
# with the Proton or Wine that prefix was made with (so the prefix is not upgraded to another one):
#  1. runs the voices' Windows setup in it (beside this script, else this release's, downloaded and checked by its
#     SHA-256): the voice engine and every voice, the voices downloaded from Hugging Face;
#  2. installs SapiFix (sapifix.dll, beside this script), which WoW's speech needs from Wine's SAPI, and trusts its
#     certificate and the engine's: WoW loads no SAPI engine whose signature it does not trust;
#  3. tells WoW to speak with Windows' voices (winePlatformTTS in Config.wtf) and turns Wine's DXCore off for it.
# Run it again to update: only the voices that changed are downloaded. Nothing outside the prefix changes but its
# logs, in ~/.cache/quest-to-speech.
# Ported from the Spoken Players voicepack's wine/ (github.com/f-rolf/spoken-players-voicepack, GPL-3.0).
#
#   bash install.sh                           installs the voice engine and every voice (about 2 GB)
#   bash install.sh --wizard                  the voices' setup window instead
#   bash install.sh --prefix DIR              that prefix (the folder with drive_c in it)
#   bash install.sh --uninstall [--yes]       takes it all out again: voices, engine, SapiFix
#   bash install.sh --dry-run ...             says what it would do, and changes nothing
set -euo pipefail

# This release's voices' setup and SapiFix, by SHA-256: wine/Build-Wine.ps1 fills these in for the zip. Left empty
# (the repository's copy), the latest release's setup is downloaded, unchecked.
setup_url=
setup_sha256=
sapifix_sha256=
sapifixcer_sha256=
latest_setup_url=https://github.com/androosio/quest-to-speech-engine/releases/latest/download/QuestToSpeechVoices-Setup.exe

here=$(cd "$(dirname "$0")" && pwd)
prefix=
mode=install
yes=
dry_run=

while (( $# )); do
  case $1 in
    --prefix) prefix=${2:?--prefix needs a folder}; shift ;;
    --wizard) mode=wizard ;;
    --uninstall) mode=uninstall ;;
    --yes|-y) yes=1 ;;
    --dry-run) dry_run=1 ;;
    -h|--help) awk 'NR == 1 { next } !/^#/ { exit } { sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
    *) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
  esac
  shift
done

# A question for the player, on the terminal even when stdin is not one.
ask() {
  local answer
  [[ -r /dev/tty ]] || return 1
  read -rp "$1" answer </dev/tty || return 1
  printf '%s' "$answer"
}

sha256() { sha256sum "$1" | cut -c1-64; }

# SapiFix, beside this script (the zip; wine\Build-Wine.ps1 builds and signs it on Windows).
dll=$here/sapifix.dll
cer=$here/sapifix.cer
if [[ $mode != uninstall ]]; then
  if [[ ! -f $dll || ! -f $cer ]]; then
    if [[ -f $here/Build-Wine.ps1 ]]; then
      echo "This is the repository's copy of install.sh: SapiFix, which it installs, is built on Windows by" >&2
      echo "wine\Build-Wine.ps1, into out-wine\QuestToSpeechVoices-Linux.zip: unzip that and run its install.sh." >&2
    else
      echo "sapifix.dll and sapifix.cer are not beside this script: unzip all of" >&2
      echo "QuestToSpeechVoices-Linux.zip and run the install.sh in it (from any folder)." >&2
    fi
    exit 1
  fi
  if [[ -n $sapifix_sha256 ]] && [[ $(sha256 "$dll") != "$sapifix_sha256" || $(sha256 "$cer") != "$sapifixcer_sha256" ]]; then
    echo "sapifix.dll or sapifix.cer is not the one this release was built with: download" >&2
    echo "QuestToSpeechVoices-Linux.zip again and unzip all of it." >&2
    exit 1
  fi
fi

# The prefixes WoW (or Battle.net) is installed in, where launchers keep them.
find_prefixes() {
  local roots=(
    "$HOME/Games" "$HOME/Faugus" "$HOME/.wine" "$HOME/Games/Heroic/Prefixes"
    "$HOME/.local/share/Steam/steamapps/compatdata" "$HOME/.steam/steam/steamapps/compatdata"
    "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/compatdata"
    "$HOME/.var/app/com.valvesoftware.Steam/data/Steam/steamapps/compatdata"
    "$HOME/snap/steam/common/.local/share/Steam/steamapps/compatdata"
    "$HOME/.local/share/lutris" "$HOME/.var/app/net.lutris.Lutris/data/lutris"
    "$HOME/.local/share/bottles/bottles" "$HOME/.var/app/com.usebottles.bottles/data/bottles/bottles"
  )
  local root drive_c
  for root in "${roots[@]}"; do
    [[ -d $root ]] || continue
    while IFS= read -r drive_c; do
      if [[ -d "$drive_c/Program Files (x86)/World of Warcraft" || -d "$drive_c/Program Files (x86)/Battle.net" ]]; then
        realpath "$(dirname "$drive_c")"
      fi
    done < <(find -H "$root" -maxdepth 4 -type d -name drive_c -prune 2>/dev/null)
  done | sort -u
}

if [[ -z $prefix ]]; then
  mapfile -t found < <(find_prefixes)
  if (( ${#found[@]} == 0 )); then
    cat >&2 <<EOF
Could not find World of Warcraft in a Wine or Proton prefix.
Say where it is:  bash install.sh --prefix /path/to/the/prefix   (the folder with drive_c in it)
EOF
    exit 1
  elif (( ${#found[@]} == 1 )); then
    prefix=${found[0]}
  else
    echo "World of Warcraft is in more than one prefix:"
    for i in "${!found[@]}"; do echo "  $((i + 1))) ${found[$i]}"; done
    choice=$(ask "Which one? ") || { echo "Say which with --prefix DIR." >&2; exit 2; }
    [[ $choice =~ ^[0-9]+$ ]] && (( choice >= 1 && choice <= ${#found[@]} )) || { echo "No such one." >&2; exit 2; }
    prefix=${found[$((choice - 1))]}
  fi
fi
prefix=$(realpath "$prefix")
[[ -d $prefix/drive_c ]] || { echo "$prefix is not a Wine prefix (it has no drive_c)." >&2; exit 1; }

# ---- Wine's registry, read from its file -------------------------------------------------------------------------

# system.reg is HKEY_LOCAL_MACHINE. Wine writes it out every 30 seconds and when the last program in the prefix ends.
# Keys and names match whatever their case; in the file, a \ or " in them is escaped with a \.
reg_esc() { local s=${1//\\/\\\\}; printf '%s' "${s//\"/\\\"}"; }

# reg_values KEY NAME [sub]: the string value NAME of KEY (with sub: of KEY and of each key under it), one a line.
reg_values() {
  [[ -f $prefix/system.reg ]] || return 0
  REG_KEY=$(reg_esc "$1") REG_NAME=$(reg_esc "$2") REG_SUB=${3:-} awk '
    function unescape(s,   out, i, c) {
      out = ""
      for (i = 1; i <= length(s); i++) {
        c = substr(s, i, 1)
        if (c == "\\" && i < length(s)) c = substr(s, ++i, 1)
        out = out c
      }
      return out
    }
    BEGIN { key = tolower(ENVIRON["REG_KEY"]); name = "\"" tolower(ENVIRON["REG_NAME"]) "\"=" }
    /^\[/ {
      k = tolower(substr($0, 2)); k = substr(k, 1, index(k, "]") - 1)
      in_key = k == key || (ENVIRON["REG_SUB"] != "" && substr(k, 1, length(key) + 2) == key "\\\\")
      next
    }
    in_key && tolower(substr($0, 1, length(name))) == name {
      v = substr($0, length(name) + 1); sub(/\r$/, "", v)
      if (v ~ /^".*"$/) print unescape(substr(v, 2, length(v) - 2))
    }' "$prefix/system.reg"
}

reg_has_key() {
  [[ -f $prefix/system.reg ]] || return 1
  REG_KEY=$(reg_esc "$1") awk '
    BEGIN { key = tolower(ENVIRON["REG_KEY"]) }
    /^\[/ { k = tolower(substr($0, 2)); if (substr(k, 1, index(k, "]") - 1) == key) { found = 1; exit } }
    END { exit !found }' "$prefix/system.reg"
}

# The voices' setup's uninstall key (Inno Setup's, by its AppId), and the Spoken Players voicepack's: when that is
# installed too, it shares SapiFix and WoW's setting, so uninstalling these voices leaves them.
uninstall_key='Software\Microsoft\Windows\CurrentVersion\Uninstall\{D437CA1B-0875-4AA4-B32C-EB24E62D3A51}_is1'
spoken_players_key='Software\Microsoft\Windows\CurrentVersion\Uninstall\{761B8789-B864-4C4E-98B1-5A0519A0DAA9}_is1'

# A path in the prefix (C:\...) as Linux sees it.
linux_path() {
  local path=$1 drive link
  [[ $path =~ ^([A-Za-z]):(.*)$ ]] || return 1
  drive=${BASH_REMATCH[1],,}
  path=${BASH_REMATCH[2]//\\//}
  link=$prefix/dosdevices/$drive:
  if [[ -e $link ]]; then link=$(realpath "$link")
  elif [[ $drive == c ]]; then link=$prefix/drive_c
  else return 1
  fi
  printf '%s%s\n' "$link" "${path%/}"
}

# ---- how to run a program in the prefix --------------------------------------------------------------------------

# Proton writes config_info beside the prefix it made (umu-launcher, Lutris, Heroic, Faugus: in the prefix; Steam: in
# compatdata/<id>, the prefix being its pfx), naming its own files; a plain Wine prefix is run with Lutris' or Bottles'
# Wine for it, else the system's. runner is the command a program's Windows path goes after (with protontricks, its
# Linux path: linux_paths).
runner=()
linux_paths=
compat=
if [[ -f $prefix/config_info ]]; then
  compat=$prefix
elif [[ $(basename "$prefix") == pfx && -f $prefix/../config_info ]]; then
  compat=$(dirname "$prefix")
fi

if [[ -n $compat ]]; then
  steam=$HOME/.local/share/Steam
  [[ $compat == */steamapps/compatdata/* ]] && steam=${compat%/steamapps/compatdata/*}
  made_with=$(sed -n 2p "$compat/config_info")
  made_with=${made_with%/}; made_with=${made_with%/share/fonts}; made_with=${made_with%/files}; made_with=${made_with%/dist}
  # As the Proton saw itself: Flatpak's Steam sees its home where this script sees ~/.var/app/...,
  # so a Proton of Steam's is looked for in the Steam folder the prefix is in too.
  proton=
  for candidate in "$made_with" \
                   "$steam/steamapps/common/${made_with#*/steamapps/common/}" \
                   "$steam/compatibilitytools.d/${made_with#*/compatibilitytools.d/}"; do
    if [[ -x $candidate/proton ]]; then proton=$candidate; break; fi
  done
  [[ -n $proton ]] || { echo "The Proton this prefix was made with is gone ($made_with). Start WoW once, then run this again." >&2; exit 1; }
  how="Proton ($(basename "$proton"))"
  if command -v umu-run >/dev/null; then
    runner=(env WINEPREFIX="$compat" PROTONPATH="$proton" GAMEID=umu-questtospeech PROTON_VERB=run umu-run)
    how+=" through umu-launcher"
  elif [[ $compat == */steamapps/compatdata/* ]] && command -v protontricks-launch >/dev/null; then
    runner=(protontricks-launch --appid "$(basename "$compat")")
    linux_paths=1
    how+=" through protontricks"
  else
    # As Steam runs it: inside the Steam Linux Runtime its toolmanifest.vdf asks for (require_tool_appid). A bare
    # 'proton run' outside it (SteamOS has neither umu-run nor protontricks) fails the setup's HTTPS downloads
    # ("Error sending data: (-2146893051)", seen on a Steam Deck 2026-12-05).
    runtime=
    tool=$(sed -n 's/.*"require_tool_appid"[[:space:]]*"\([0-9]*\)".*/\1/p' "$proton/toolmanifest.vdf" 2>/dev/null | head -1)
    if [[ -n $tool ]]; then
      libraries=("$steam/steamapps")
      while IFS= read -r library; do libraries+=("$library/steamapps"); done < <(
        sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' "$steam/steamapps/libraryfolders.vdf" 2>/dev/null)
      for library in "${libraries[@]}"; do
        manifest=$library/appmanifest_$tool.acf
        [[ -f $manifest ]] || continue
        installdir=$(sed -n 's/^[[:space:]]*"installdir"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' "$manifest" | head -1)
        if [[ -n $installdir && -x $library/common/$installdir/run ]]; then runtime=$library/common/$installdir; break; fi
      done
    fi
    if [[ -n $runtime ]]; then
      runner=(env STEAM_COMPAT_DATA_PATH="$compat" STEAM_COMPAT_CLIENT_INSTALL_PATH="$steam" "$runtime/run" -- "$proton/proton" run)
      how+=" in $(basename "$runtime")"
    else
      [[ -n $tool ]] && echo "Note: this Proton wants the Steam Linux Runtime (app $tool), which is not installed; downloads may fail without it." >&2
      runner=(env STEAM_COMPAT_DATA_PATH="$compat" STEAM_COMPAT_CLIENT_INSTALL_PATH="$steam" "$proton/proton" run)
    fi
  fi
else
  wine=
  for config in "$HOME"/.config/lutris/games/*.yml "$HOME"/.local/share/lutris/games/*.yml \
                "$HOME"/.var/app/net.lutris.Lutris/config/lutris/games/*.yml; do
    [[ -f $config ]] || continue
    configured=$(sed -n 's/^ *prefix: *//p' "$config" | head -1)
    [[ -n $configured && $(realpath -m "${configured/#\~/$HOME}") == "$prefix" ]] || continue
    version=$(awk '/^wine:/{w=1; next} /^[^ ]/{w=0} w && /version:/{print $2; exit}' "$config")
    for runners in "$HOME/.local/share/lutris/runners/wine" "$HOME/.var/app/net.lutris.Lutris/data/lutris/runners/wine"; do
      [[ -n $version && -x $runners/$version/bin/wine ]] && wine=$runners/$version/bin/wine
    done
  done
  # A Bottles bottle: the runner its bottle.yml names, in Bottles' runners folder.
  if [[ -z $wine && $prefix == */bottles/bottles/* && -f $prefix/bottle.yml ]]; then
    bottle_runner=$(sed -n 's/^Runner: *//p' "$prefix/bottle.yml" | head -1)
    bottles=${prefix%/bottles/*}/bottles
    [[ -n $bottle_runner && -x $bottles/runners/$bottle_runner/bin/wine ]] && wine=$bottles/runners/$bottle_runner/bin/wine
  fi
  [[ -n $wine ]] || wine=$(command -v wine || true)
  [[ -n $wine ]] || { echo "No Wine to run it with: install wine." >&2; exit 1; }
  how="Wine ($("$wine" --version 2>/dev/null || echo "$wine"))"
  runner=(env WINEPREFIX="$prefix" "$wine")
fi

# A Windows program (its path in the prefix) run in it, with the runner.
in_prefix() {
  local program=$1; shift
  [[ -z $linux_paths ]] || program=$(linux_path "$program")
  "${runner[@]}" "$program" "$@"
}

# ---- what is set up ----------------------------------------------------------------------------------------------

# Run from inside the prefix: Proton takes a program outside it for a game on a drive of its own,
# waits for that "game" long after it ends, and passes on none of its output.
inside=$prefix/drive_c/windows/temp/QuestToSpeech
win_inside='C:\windows\temp\QuestToSpeech'
sapifix_dir="$prefix/drive_c/Program Files/SapiFix"
win_sapifix='C:\Program Files\SapiFix\sapifix.dll'
cmd_exe='C:\windows\system32\cmd.exe'
logs=$HOME/.cache/quest-to-speech
log=$logs/install.log
pack_log=$inside/voicepack-setup.log

# What WoW needs, in each of its game folders whose game is Wow.exe, WowT.exe or WowB.exe (retail, its test realms
# and betas, WoW Forever) or WowClassic*.exe (Classic; the addon supports it):
#  - winePlatformTTS in WTF\Config.wtf: under Wine, WoW speaks with two voices of its own (Vivox's "en_US male" and
#    "en_US female") instead of Windows', unless it is set ("Use Windows TTS on Wine. Disabled by default as it can
#    cause crashes": Wine's SAPI lacks what WoW uses, which SapiFix adds).
#  - dxcore.dll off for the game (Wine's AppDefaults): the engine's ONNX Runtime looks for GPUs through DXCore as it
#    loads a model, and Wine's DXCore is built on wined3d, which opens an OpenGL context; in WoW's process that fails,
#    and Wine aborts the game. The engine speaks on the CPU: without DXCore it loads quicker.
wow_games=(Wow.exe WowT.exe WowB.exe WowClassic.exe WowClassicT.exe WowClassicB.exe)

# The game folders (_retail_, _classic_, ...), in the usual place and where Battle.net says it put them.
wow_folders() {
  local roots=("$prefix/drive_c/Program Files (x86)/World of Warcraft") path root folder
  while IFS= read -r path; do
    path=${path%\\}; path=${path%\\*}  # the game folder: its parent
    if root=$(linux_path "$path"); then roots+=("$root"); fi
  done < <(reg_values 'Software\Wow6432Node\Blizzard Entertainment\World of Warcraft' InstallPath sub)
  for root in "${roots[@]}"; do
    for folder in "$root"/_*_; do
      if [[ -d $folder ]]; then realpath "$folder"; fi
    done
  done | sort -u
}

# The WoW games in a game folder, by their names in wow_games.
games_in() {
  local game
  for game in "${wow_games[@]}"; do
    if [[ -n $(find "$1" -maxdepth 1 -type f -iname "$game" -print -quit) ]]; then echo "$game"; fi
  done
}

set_platform_tts() {  # FOLDER on|off: every line of Config.wtf but this setting's, then (on) it
  local wtf=$1/WTF/Config.wtf
  if [[ $2 == on ]]; then mkdir -p "$1/WTF"; elif [[ ! -f $wtf ]]; then return 0; fi
  {
    if [[ -f $wtf ]]; then awk 'tolower(substr($0, 1, 20)) != "set wineplatformtts "' "$wtf"; fi
    if [[ $2 == on ]]; then printf 'SET winePlatformTTS "1"\r\n'; fi
  } >"$wtf.new"
  mv -f "$wtf.new" "$wtf"
  if [[ $2 == on ]]; then echo "WoW speaks with Windows' voices: $wtf"
  else echo "WoW speaks with its own voices again: $wtf"; fi
}

# A certificate's SHA-1, in upper-case hex: the key the trust stores keep it under.
thumbprint() { sha1sum "$1" | cut -c1-40 | tr a-f A-F; }

# A certificate (DER) trusted, as certutil -addstore does it, in a .reg: in the machine's Root and TrustedPublisher
# stores, a "Blob" of two properties, its SHA-1 (3) and itself (32), each {id, 1, size} and its bytes.
reg_trust() {
  local der=$1 sha size blob store
  sha=$(sha1sum "$der" | cut -c1-40)
  size=$(stat -c %s "$der")
  blob=$({
    printf '\x03\x00\x00\x00\x01\x00\x00\x00\x14\x00\x00\x00'
    printf "$(sed 's/../\\x&/g' <<<"$sha")"
    printf '\x20\x00\x00\x00\x01\x00\x00\x00'
    printf "$(printf '\\x%02x' $((size & 255)) $((size >> 8 & 255)) $((size >> 16 & 255)) $((size >> 24 & 255)))"
    cat "$der"
  } | od -An -v -tx1 | tr -s ' \n' ',')
  blob=${blob#,}; blob=${blob%,}
  for store in Root TrustedPublisher; do
    printf '[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\SystemCertificates\\%s\\Certificates\\%s]\r\n"Blob"=hex:%s\r\n\r\n' \
      "$store" "${sha^^}" "$blob"
  done
}

reg_untrust() {  # THUMBPRINT
  local store
  for store in Root TrustedPublisher; do
    printf '[-HKEY_LOCAL_MACHINE\\Software\\Microsoft\\SystemCertificates\\%s\\Certificates\\%s]\r\n\r\n' "$store" "$1"
  done
}

# Waits until World of Warcraft is closed: what it has loaded (the engine, SapiFix) cannot be replaced while it runs.
wait_for_wow() {
  local running
  while running=$(pgrep -il '^wow[a-z]*\.exe$' | awk '{ print $2; exit }') && [[ -n $running ]]; do
    echo "World of Warcraft is running ($running): close it first."
    ask 'Press Enter when it is closed (Ctrl-C to stop). ' >/dev/null || { echo "No terminal to ask on: close it, then run this again." >&2; exit 2; }
  done
}

# Runs a program in the prefix (in_prefix), what Wine prints into the log; with the voices' setup, which voice model
# it is downloading shows from its own log as it goes (not every Proton passes a program's output on).
run_showing_downloads() {
  local run status
  rm -f "$pack_log"
  touch "$pack_log"
  set +e
  in_prefix "$@" >>"$log" 2>&1 &
  run=$!
  tail -q -c +1 -F --pid="$run" "$pack_log" 2>/dev/null | awk '
    /Downloading https:\/\// { n = split($0, part, "/"); sub(/\r$/, "", part[n]); print "  downloading " part[n] " ..."; fflush() }'
  wait "$run"
  status=$?
  set -e
  cp -f "$pack_log" "$logs/voicepack-setup.log" 2>/dev/null || true
  return "$status"
}

# A .bat run in the prefix (given Windows line ends), for what is done with Wine's own reg and regsvr32.
run_batch() {  # NAME, its lines on stdin
  sed 's/$/\r/' >"$inside/$1"
  in_prefix "$cmd_exe" /c "$win_inside\\$1" >>"$log" 2>&1
}

echo "World of Warcraft's prefix: $prefix"
echo "Run with $how."
echo

if [[ -n $dry_run ]]; then
  echo "Would run, in it:"
  case $mode in
    install|wizard)
      printf '  the setup:'; printf ' %q' "${runner[@]}" "$win_inside\\QuestToSpeechVoices-Setup.exe"; echo
      printf '  then reg import and regsvr32:'; printf ' %q' "${runner[@]}" "$cmd_exe" /c "$win_inside\\sapifix.bat"; echo ;;
    uninstall)
      printf '  the uninstaller, regsvr32 /u and reg import:'; printf ' %q' "${runner[@]}" "$cmd_exe" /c "$win_inside\\uninstall.bat"; echo ;;
  esac
  exit 0
fi

mkdir -p "$logs" "$inside"
: >"$log"
rm -f "$inside/QuestToSpeechVoices-Wine.exe"  # an earlier release's helper

# ---- uninstall ---------------------------------------------------------------------------------------------------

if [[ $mode == uninstall ]]; then
  shared=
  if reg_has_key "$spoken_players_key"; then shared=1; fi
  if [[ -z $yes ]]; then
    if [[ -n $shared ]]; then
      echo "This takes the Quest To Speech voices and their engine out of this prefix. SapiFix and WoW's setting stay:"
      echo "the Spoken Players voicepack uses them too. The addon stays."
    else
      echo "This takes the Quest To Speech voices out of this prefix: the voices and their engine, SapiFix, and WoW's"
      echo "setting for them (WoW speaks with its own two voices again). The addon stays."
    fi
    answer=$(ask 'Go on? [y/N] ') || { echo "No terminal to ask on: say --yes." >&2; exit 2; }
    [[ $answer == [yY]* ]] || { echo "Nothing changed."; exit 0; }
  fi
  wait_for_wow

  uninstaller=$(reg_values "$uninstall_key" UninstallString | head -1)
  uninstaller=${uninstaller//\"/}
  location=$(reg_values "$uninstall_key" InstallLocation | head -1)
  mapfile -t folders < <(wow_folders)
  {
    printf 'REGEDIT4\r\n\r\n'
    # The engine's certificate: the uninstaller untrusts it with crypt32; here too, in case Wine's did not.
    if [[ -n $location ]] && engine_cer=$(linux_path "$location")/engine.cer && [[ -f $engine_cer ]]; then
      reg_untrust "$(thumbprint "$engine_cer")"
    fi
    if [[ -z $shared ]]; then
      old=$(reg_values 'Software\SapiFix' Certificate | head -1)
      if [[ -n $old ]]; then reg_untrust "$old"; fi
      printf '[-HKEY_LOCAL_MACHINE\\Software\\SapiFix]\r\n\r\n'
      for folder in "${folders[@]}"; do
        while IFS= read -r game; do
          printf '[HKEY_CURRENT_USER\\Software\\Wine\\AppDefaults\\%s\\DllOverrides]\r\n"dxcore"=-\r\n\r\n' "$game"
        done < <(games_in "$folder")
      done
    fi
  } >"$inside/uninstall.reg"

  if [[ -n $uninstaller ]]; then echo "Uninstalling the voices and their engine ..."
  else echo "The Quest To Speech voices are not installed in this prefix."; fi
  set +e
  {
    echo '@echo off'
    if [[ -n $uninstaller ]]; then
      # unins000.exe goes on in a copy of itself in %TEMP%: done when it has taken its uninstall key out.
      echo "\"$uninstaller\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART"
      echo 'set n=0'
      echo ':wait'
      echo "reg query \"HKLM\\$uninstall_key\" >nul 2>&1"
      echo 'if errorlevel 1 goto done'
      echo 'set /a n+=1'
      echo 'if %n% lss 3000 goto wait'
      echo 'exit /b 13'
      echo ':done'
    fi
    if [[ -z $shared ]]; then echo "if exist \"$win_sapifix\" regsvr32 /u /s \"$win_sapifix\""; fi
    echo "reg import \"$win_inside\\uninstall.reg\""
    echo 'if errorlevel 1 exit /b 11'
  } | run_batch uninstall.bat
  status=$?
  set -e
  if (( status == 13 )); then
    echo "The voices' uninstaller did not finish. What Wine printed: $log" >&2
    exit 1
  elif (( status )); then
    echo "It did not finish (exit code $status). What Wine printed: $log" >&2
    exit 1
  fi
  if [[ -n $uninstaller ]]; then echo "The Quest To Speech voices are uninstalled."; fi
  if [[ -n $shared ]]; then
    echo "SapiFix and WoW's setting stay: the Spoken Players voicepack is installed too."
  else
    rm -rf "$sapifix_dir"
    echo "SapiFix is out."
    for folder in "${folders[@]}"; do
      if [[ -n $(games_in "$folder") ]]; then set_platform_tts "$folder" off; fi
    done
  fi
  exit 0
fi

# ---- install -----------------------------------------------------------------------------------------------------

wait_for_wow

# 1. The voices' setup: beside this script when it is there, else this release's, downloaded and checked.
setup=$inside/QuestToSpeechVoices-Setup.exe
rm -f "$setup"
download_failed="The download failed. Download QuestToSpeechVoices-Setup.exe yourself, put it beside this script, and run this again."
if [[ -f $here/QuestToSpeechVoices-Setup.exe ]]; then
  cp "$here/QuestToSpeechVoices-Setup.exe" "$setup"
  echo "The voices' setup: $here/QuestToSpeechVoices-Setup.exe (beside this script)"
else
  url=${setup_url:-$latest_setup_url}
  echo "Downloading the voices' setup from $url ..."
  if command -v curl >/dev/null; then
    curl -fL --retry 3 -sS -o "$setup" "$url" || { echo "$download_failed" >&2; exit 1; }
  else
    wget -q -O "$setup" "$url" || { echo "$download_failed" >&2; exit 1; }
  fi
  if [[ -n $setup_sha256 ]]; then
    if [[ $(sha256 "$setup") != "$setup_sha256" ]]; then
      rm -f "$setup"
      echo "The downloaded setup is not this release's file (its SHA-256 differs): not run, deleted." >&2
      exit 1
    fi
    echo "It is this release's file (SHA-256 $setup_sha256)."
  else
    echo "The repository's copy of install.sh: the downloaded setup is not checked."
  fi
fi
# A voices folder beside the setup (the models, for an install without downloading): linked, not copied.
rm -rf "$inside/voices"
if [[ -d $here/voices ]]; then ln -s "$(realpath "$here/voices")" "$inside/voices"; fi

setup_args=("/LOG=$win_inside\\voicepack-setup.log")
if [[ $mode == wizard ]]; then
  echo "The voices' setup opens next, in a window: follow it."
else
  setup_args+=(/VERYSILENT /SUPPRESSMSGBOXES /NORESTART)
  echo "Installing the voice engine and the voices. The first time downloads them (about 2 GB, some minutes); after"
  echo "that, only those that changed."
fi
had_voices=
if reg_has_key "$uninstall_key"; then had_voices=1; fi
if run_showing_downloads "$win_inside\\QuestToSpeechVoices-Setup.exe" "${setup_args[@]}"; then
  echo "The voices are installed."
else
  status=$?
  if [[ -z $had_voices ]]; then
    echo "The voices' setup did not finish (exit code $status), and no voices are installed." >&2
    echo "Its log: $logs/voicepack-setup.log  What Wine printed: $log" >&2
    exit 1
  fi
  echo "The voices' setup did not finish (exit code $status): going on with the voices installed before."
  echo "Its log: $logs/voicepack-setup.log"
fi

# 2. The certificates and SapiFix. The engine's certificate: the setup trusts it with crypt32; it is written into the
# stores' registry keys here too, in case Wine's crypt32 did not keep it. Where the setup put it, its log says.
location=$(tr -d '\r' <"$pack_log" | sed -n 's/.*Dest filename: \(.*\)\\engine\.cer$/\1/p' | tail -1)
[[ -n $location ]] || location=$(reg_values "$uninstall_key" InstallLocation | head -1)
engine_cer=
if [[ -n $location ]] && engine_cer=$(linux_path "$location")/engine.cer && [[ -f $engine_cer ]]; then
  :
else
  engine_cer=
  echo "Note: could not find the engine's certificate (engine.cer); the setup's own trust of it stands."
fi

new=$(thumbprint "$cer")
old=$(reg_values 'Software\SapiFix' Certificate | head -1)
mapfile -t folders < <(wow_folders)
{
  printf 'REGEDIT4\r\n\r\n'
  if [[ -n $engine_cer ]]; then reg_trust "$engine_cer"; fi
  # SapiFix is signed as the engine is, with a certificate made for each build: the one trusted is noted under
  # Software\SapiFix, so the next build's replaces it and uninstalling takes it out.
  reg_trust "$cer"
  if [[ -n $old && ${old^^} != "$new" ]]; then reg_untrust "$old"; fi
  printf '[HKEY_LOCAL_MACHINE\\Software\\SapiFix]\r\n"Certificate"="%s"\r\n\r\n' "$new"
  for folder in "${folders[@]}"; do
    while IFS= read -r game; do
      printf '[HKEY_CURRENT_USER\\Software\\Wine\\AppDefaults\\%s\\DllOverrides]\r\n"dxcore"=""\r\n\r\n' "$game"
    done < <(games_in "$folder")
  done
} >"$inside/quest-to-speech.reg"

mkdir -p "$sapifix_dir"
if cmp -s "$dll" "$sapifix_dir/sapifix.dll"; then
  echo "SapiFix is up to date."
else
  cp -f "$dll" "$sapifix_dir/sapifix.dll.new"
  mv -f "$sapifix_dir/sapifix.dll.new" "$sapifix_dir/sapifix.dll"
fi
set +e
run_batch sapifix.bat <<EOF
@echo off
reg import "$win_inside\\quest-to-speech.reg"
if errorlevel 1 exit /b 11
regsvr32 /s "$win_sapifix"
if errorlevel 1 exit /b 12
EOF
status=$?
set -e
case $status in
  0) if [[ -n $engine_cer ]]; then echo "The engine's certificate is trusted ($(thumbprint "$engine_cer"))."; fi
     echo "SapiFix is installed and registered (its certificate $new): WoW's speech goes through it." ;;
  11) echo "Could not write the certificates and WoW's setting into the prefix's registry. What Wine printed: $log" >&2; exit 1 ;;
  12) echo "Could not register SapiFix ($win_sapifix). What Wine printed: $log" >&2; exit 1 ;;
  *) echo "It did not finish (exit code $status). What Wine printed: $log" >&2; exit 1 ;;
esac

# 3. WoW's setting.
set_up=0
for folder in "${folders[@]}"; do
  if [[ -n $(games_in "$folder") ]]; then set_platform_tts "$folder" on; set_up=$((set_up + 1)); fi
done
if (( ! set_up )); then
  echo "Found no World of Warcraft folder to set up. In WoW, type /console winePlatformTTS 1 once, then restart it."
fi

echo
echo "Done. Start World of Warcraft (restart it if it was open) with the Quest To Speech addon: type /qts in game for"
echo "its settings. When there are new voices, run this again."
