#!/usr/bin/env python3
"""Writes installer/voices-info.txt: every file of the voice models the setup installs, with its SHA-256 and size.

    tools/voices-info.py local VOICES [--stage DIR]   # from a voices folder on this PC
    tools/voices-info.py hf [--repo R] [--revision C] # from the Hugging Face repository, as published

voices-info.txt (committed; tools/Build-Installer.ps1 reads it) has one line per file, '<sha256> <size> <path>',
<path> being the file's place in the Hugging Face repository, one folder per accent group:

    <group>/<model>.onnx                   the group's model (c5 export, ~160-190 MB; also <model>.front.onnx and
                                           <model>.gen.onnx for a streaming pair): downloaded by the setup
    <group>/styles/<voice>/<N>_calm.bin    a voice's style files (1 KB per speaker and style), its model.txt (the
    <group>/styles/<voice>/model.txt       name of the model it speaks with) and espeak.txt (its espeak-ng voice):
    <group>/styles/<voice>/espeak.txt      small, so the setup holds them
    <group>/<model>.interj                 (2026-11-30) empty marker: the model was trained with the interjection table
                                           (short-word top-up); the engine looks for it beside the model. Small, held
                                           by the setup, installed as models\\<model>.interj

The setup installs them as install.ps1 expects: models\\<model>.onnx (+ .interj) and styles\\<voice>\\<file> in
C:\\Program Files\\StyleTTS2 Voices, one Windows voice per styles\\<voice> folder.

VOICES is either that layout or install.ps1's (models\\ and styles\\, as st2sapi_build\\out): there, a voice's group is
the model its model.txt names. --stage DIR also copies everything into DIR in the Hugging Face layout, ready to upload
(huggingface-cli upload <repo> DIR), writing any missing model.txt (the group's model) and espeak.txt (by group:
ESPEAK below); voices-info.txt then describes DIR. Without --stage a voice without them is an error.

'hf' reads installer/voices-source.json (repo, revision) unless given: the small files are downloaded to hash them
(LFS files carry their SHA-256). Standard library only.

installer/voices-version.txt (committed beside voices-info.txt) gets the version of this set of voices, yyyy.MM.dd.HHmm
(UTC): the commit's date for 'hf', the time of the run for 'local'; kept as it was when the list of files is unchanged.
The setup registers one more Windows voice, "Quest To Speech StyleTTS2 Voices <version> Engine <setup version>", as WoW
tells addons only the voices' names; the addon (qts-addon-st2 tools/gen_st2_voices.py --version) is built with the version it was made for
and tells players whose voices are older.
"""
import argparse
import datetime
import hashlib
import json
import os
import shutil
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INFO = ROOT / "installer" / "voices-info.txt"
VERSION = ROOT / "installer" / "voices-version.txt"
SOURCE = ROOT / "installer" / "voices-source.json"
# espeak-ng voice of an accent group without an espeak.txt (by the start of the group's name; else en-us).
ESPEAK = {"british": "en-gb-x-rp", "narrator": "en-gb-x-rp", "scottish": "en-gb-scotland", "caribbean": "en-029"}
MODEL_ENDINGS = (".front.onnx", ".gen.onnx", ".onnx")
HEADER = """\
# voices-info: every file of the voice models the setup installs, as published on Hugging Face.
# Written by tools/voices-info.py ({source}); read by tools/Build-Installer.ps1. Do not edit by hand.
# <sha256> <size> <path in the repository: <group>/<model>.onnx (+ .interj), <group>/styles/<voice>/<file>>
"""


def espeak_for(group):
    return next((v for k, v in ESPEAK.items() if group.startswith(k)), "en-us")


def model_name(file_name):
    """'tauren_shared.front.onnx' -> 'tauren_shared'."""
    for ending in MODEL_ENDINGS:
        if file_name.endswith(ending):
            return file_name[: -len(ending)]
    return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def first_line(path):
    return path.read_text(encoding="utf-8-sig").strip().splitlines()[0].strip() if path.stat().st_size else ""


def read_local(voices):
    """A voices folder's files by their Hugging Face path: {path: Path}. Either layout."""
    files = {}
    if (voices / "models").is_dir() or (voices / "styles").is_dir():  # install.ps1's layout
        models = {}
        for f in sorted((voices / "models").glob("*.onnx")):
            models.setdefault(model_name(f.name), []).append(f)
        used = set()
        for d in sorted(p for p in (voices / "styles").iterdir() if p.is_dir()):
            mt = d / "model.txt"
            model = first_line(mt) if mt.exists() else d.name  # install.ps1: no model.txt = models\<voice>.onnx
            if model not in models:
                print(f"leaving out {d.name}: no models\\{model}.onnx", file=sys.stderr)
                continue
            used.add(model)
            for f in sorted(d.iterdir()):
                if f.is_file():
                    files[f"{model}/styles/{d.name}/{f.name}"] = f
        for model, fs in models.items():
            if model not in used:
                print(f"leaving out models\\{model}.onnx: no voice speaks with it", file=sys.stderr)
                continue
            for f in fs:
                files[f"{model}/{f.name}"] = f
            interj = voices / "models" / f"{model}.interj"
            if interj.is_file():
                files[f"{model}/{interj.name}"] = interj
    else:  # the Hugging Face layout
        for g in sorted(p for p in voices.iterdir() if p.is_dir() and not p.name.startswith(".")):
            for f in sorted(g.glob("*.onnx")) + sorted(g.glob("*.interj")):
                files[f"{g.name}/{f.name}"] = f
            for f in sorted((g / "styles").glob("*/*")):
                if f.is_file():
                    files[f"{g.name}/styles/{f.parent.name}/{f.name}"] = f
    return files


def check(paths, small_text):
    """Each voice has model.txt naming a model in the list, and espeak.txt. small_text(path) -> its first line or None.
    Returns the problems."""
    models = {model_name(p.split("/")[-1]) for p in paths if p.count("/") == 1 and model_name(p)}
    voices = sorted({tuple(p.split("/")[:3]) for p in paths if p.count("/") == 3})
    problems = [f"{p}: no {p[:-len('.interj')]}.onnx beside it" for p in paths
                if p.count("/") == 1 and p.endswith(".interj") and model_name(p.split("/")[1][:-len(".interj")] + ".onnx") not in models]
    for group, _, voice in voices:
        base = f"{group}/styles/{voice}"
        if not any(p.endswith("_calm.bin") for p in paths if p.startswith(base + "/")):
            problems.append(f"{voice}: no style files (<N>_calm.bin)")
        model = small_text(f"{base}/model.txt")
        if model is None:
            problems.append(f"{voice}: no model.txt")
        elif model not in models:
            problems.append(f"{voice}: model.txt names {model!r}, which is not among the models ({', '.join(sorted(models))})")
        if small_text(f"{base}/espeak.txt") is None:
            problems.append(f"{voice}: no espeak.txt")
    if not voices:
        problems.append("no voices (<group>/styles/<voice>/)")
    return problems


def version_from(timestamp):
    """'2026-12-03T17:52:36.000Z' (or a datetime) -> '2026.12.03.1752'."""
    if isinstance(timestamp, datetime.datetime):
        timestamp = timestamp.strftime("%Y-%m-%dT%H:%M")
    return f"{timestamp[0:4]}.{timestamp[5:7]}.{timestamp[8:10]}.{timestamp[11:13]}{timestamp[14:16]}"


def listed(text):
    """voices-info.txt's file lines, without its header."""
    return [line for line in text.splitlines() if line.strip() and not line.startswith("#")]


def write_info(entries, source, version):
    """entries: {path: (sha256, size)}. version: this set's version, used only if the list of files changed."""
    lines = [f"{sha} {size} {path}" for path, (sha, size) in sorted(entries.items())]
    old = listed(INFO.read_text(encoding="utf-8")) if INFO.exists() else None
    kept = VERSION.read_text(encoding="utf-8").strip() if VERSION.exists() else ""
    if old != lines or not kept:
        VERSION.write_text(version + "\n", encoding="utf-8", newline="\n")
        print(f"{VERSION.relative_to(ROOT)}: {version}" + (f" (was {kept})" if kept else ""))
    else:
        print(f"{VERSION.relative_to(ROOT)}: {kept} (the same files)")
    INFO.write_text(HEADER.format(source=source) + "\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    groups = sorted({p.split("/")[0] for p in entries})
    voices = sorted({p.split("/")[2] for p in entries if p.count("/") == 3})
    download = sum(size for p, (_, size) in entries.items() if p.endswith(".onnx"))
    print(f"{INFO.relative_to(ROOT)}: {len(groups)} groups, {len(voices)} voices, {len(entries)} files, "
          f"{download / 1e9:.2f} GB of models")
    for g in groups:
        print(f"  {g}: {', '.join(v for v in voices if any(p.startswith(f'{g}/styles/{v}/') for p in entries))}")


def cmd_local(args):
    voices = Path(args.voices).resolve()
    files = read_local(voices)
    if args.stage:
        stage = Path(args.stage).resolve()
        if stage == voices:
            sys.exit("--stage must be another folder")
        stage.mkdir(parents=True, exist_ok=True)
        for path, src in files.items():
            to = stage / path
            to.parent.mkdir(parents=True, exist_ok=True)
            if to.exists():
                to.unlink()
            try:
                os.link(src, to)  # big models: a hard link where the file system allows
            except OSError:
                shutil.copy2(src, to)
        # What a voice lacks: model.txt (its group's model, when the group has one) and espeak.txt (by group).
        for d in sorted(p for p in stage.glob("*/styles/*") if p.is_dir()):
            group = d.parent.parent.name
            group_models = sorted({model_name(f.name) for f in d.parent.parent.glob("*.onnx")})
            if not (d / "model.txt").exists() and len(group_models) == 1:
                (d / "model.txt").write_text(group_models[0] + "\n")
                print(f"{d.name}: wrote model.txt ({group_models[0]})")
            if not (d / "espeak.txt").exists():
                (d / "espeak.txt").write_text(espeak_for(group) + "\n")
                print(f"{d.name}: wrote espeak.txt ({espeak_for(group)})")
        files = read_local(stage)
    for path, f in files.items():
        if path.endswith("/espeak.txt"):
            group, wanted = path.split("/")[0], espeak_for(path.split("/")[0])
            if first_line(f) != wanted:
                print(f"note: {path} says {first_line(f)}; the default for {group} would be {wanted}", file=sys.stderr)
    problems = check(files, lambda p: first_line(files[p]) if p in files else None)
    if problems:
        sys.exit("not usable:\n  " + "\n  ".join(problems) + ("" if args.stage else "\n(--stage DIR writes a copy with "
                 "the missing model.txt and espeak.txt)"))
    entries = {}
    for path, f in files.items():
        entries[path] = (sha256(f), f.stat().st_size)
    write_info(entries, f"local {Path(args.stage or args.voices).name}",
               version_from(datetime.datetime.now(datetime.timezone.utc)))


def get(url):
    req = urllib.request.Request(url, headers={"User-Agent": "voices-info"})
    with urllib.request.urlopen(req) as r:
        return r.read(), r.headers


def cmd_hf(args):
    source = json.loads(SOURCE.read_text())
    repo = args.repo or source["repo"]
    api = f"https://huggingface.co/api/models/{repo}"
    revision = args.revision or source.get("revision") or json.loads(get(api)[0])["sha"]
    # The whole tree, a page at a time (the API pages long listings: Link: <...>; rel="next").
    entries, url = [], f"{api}/tree/{revision}?recursive=true"
    while url:
        body, headers = get(url)
        entries += json.loads(body)
        url = None
        for part in (headers.get("Link") or "").split(","):
            if 'rel="next"' in part:
                url = part[part.index("<") + 1: part.index(">")]
    files = {e["path"]: e for e in entries if e["type"] == "file"}
    wanted = {p: e for p, e in files.items()
              if (p.count("/") == 1 and (model_name(p.split("/")[1]) or p.endswith(".interj")))
              or (p.count("/") == 3 and p.split("/")[1] == "styles")}
    if not wanted:
        sys.exit(f"no <group>/<model>.onnx or <group>/styles/<voice>/ files in {repo} at {revision}")
    info, texts = {}, {}
    for path, e in sorted(wanted.items()):
        if e.get("lfs"):
            info[path] = (e["lfs"]["oid"], e["lfs"]["size"])
        else:
            data, _ = get(f"https://huggingface.co/{repo}/resolve/{revision}/{urllib.parse.quote(path)}")
            info[path] = (hashlib.sha256(data).hexdigest(), len(data))
            if path.endswith(".txt"):
                texts[path] = data.decode("utf-8-sig").strip().splitlines()[0].strip() if data.strip() else ""
    problems = check(info, lambda p: texts.get(p))
    if problems:
        sys.exit(f"{repo} at {revision[:7]} is not usable:\n  " + "\n  ".join(problems))
    modified = json.loads(get(f"{api}/revision/{revision}")[0])["lastModified"]  # 2026-12-03T17:52:36.000Z
    write_info(info, f"hf {repo} at {revision}", version_from(modified))
    if source.get("placeholder") or source["repo"] != repo:
        print(f"now set installer/voices-source.json: repo {repo!r}, placeholder false", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("local", help="from a voices folder on this PC")
    p.add_argument("voices")
    p.add_argument("--stage", help="also copy it into this folder in the Hugging Face layout, to upload")
    p.set_defaults(func=cmd_local)
    p = sub.add_parser("hf", help="from the Hugging Face repository")
    p.add_argument("--repo", help="default: installer/voices-source.json's")
    p.add_argument("--revision", help="a commit (default: voices-source.json's, else the latest)")
    p.set_defaults(func=cmd_hf)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
