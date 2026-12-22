"""Shared add-title, generation and build entry; packaging is package_title_release.py."""
from __future__ import annotations
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from title_project import load_title
from package_title_release import render_template

ENGINE = Path(__file__).resolve().parents[1]
DEFAULT_SOURCE = "https://github.com/RetroPortingToolKit"

# Written by `add`. .cache/ and disc/ hold bytes from the original disc, so
# they must be ignored before the first commit, not after.
GITIGNORE = """# Generated code, builds and release packages
build/
build-package/
dist/
# Original-disc data: never commit
disc/
.cache/
overlay_captures.json
*.bin
*.cue
*.chd
*.iso
*.img
# Players' files
saves/
*.mcr
*.mcd
__pycache__/
"""

def git_output(*argv):
    # A repository that does not exist must read as missing, not open a login prompt.
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0", GCM_INTERACTIVE="never")
    result = subprocess.run(["git", *map(str, argv)], capture_output=True, text=True, env=env)
    return result.stdout.strip() if result.returncode == 0 else ""

def engine_source(origin):
    """Owner part of a psxrecomp remote URL, without any login; "" if unrecognised."""
    match = re.fullmatch(r"(https://)(?:[^/@]+@)?(.+)/psxrecomp(?:\.git)?/?", origin)
    if match:
        return match[1] + match[2]
    match = re.fullmatch(r"((?:ssh://)?git@.+)/psxrecomp(?:\.git)?/?", origin)
    return match[1] if match else ""

def dependency_source(name, source=None, branch=None):
    """(url, branch) a new title attaches for `name`.

    A title gets the same framework the developer runs `add` from: this clone's
    own origin and branch. An explicit --source or --branch must exist. An
    inferred one that `name` lacks (a fork of psxrecomp alone, a feature branch)
    falls back to the default, and `add` prints what it attached.
    """
    if source:
        url = source.rstrip("/") + "/" + name + ".git"
        if not git_output("ls-remote", url, "HEAD"):
            raise SystemExit("add: cannot read " + url)
    else:
        owner = engine_source(git_output("-C", ENGINE, "remote", "get-url", "origin"))
        url = (owner or DEFAULT_SOURCE) + "/" + name + ".git"
        if owner and owner != DEFAULT_SOURCE and not git_output("ls-remote", url, "HEAD"):
            print("add: " + url + " cannot be read; using " + DEFAULT_SOURCE, flush=True)
            url = DEFAULT_SOURCE + "/" + name + ".git"
    wanted = branch or git_output("-C", ENGINE, "symbolic-ref", "--short", "-q", "HEAD")
    if wanted and not git_output("ls-remote", "--heads", url, "refs/heads/" + wanted):
        if branch:
            raise SystemExit("add: " + url + " has no branch " + branch)
        print("add: " + url + " has no branch " + wanted + "; using its default branch", flush=True)
        wanted = ""
    return url, wanted

def attach_dependencies(root, source=None, branch=None):
    missing = [name for name in ("psxrecomp", "recomp-ui") if not (root / name).exists()]
    # Resolve both before attaching either, so a bad --branch changes nothing.
    for name, (url, wanted) in [(n, dependency_source(n, source, branch)) for n in missing]:
        print("add: " + name + " from " + url + (" (" + wanted + ")" if wanted else ""), flush=True)
        run(["git", "submodule", "add", *(["-b", wanted] if wanted else []), url, name], root)

def run(argv, root):
    print("+ " + subprocess.list2cmdline(list(map(str, argv))), flush=True)
    subprocess.run(list(map(str, argv)), cwd=root, check=True)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("add", "generate", "build"))
    parser.add_argument("--project-root", type=Path, required=True)
    parser.add_argument("--disc", default="")
    parser.add_argument("--manifest", default="title.toml", help="Title data, including a regional declaration")
    parser.add_argument("--bios", type=Path,
                        help="Developer input: original SCPH-1001 v2.2 image used to compile its backend")
    parser.add_argument("--mode", choices=("quick", "release", "debug", "REFERENCE", "qa"), default="quick")
    parser.add_argument("--cmake", default=shutil.which("cmake") or "cmake")
    parser.add_argument("--jobs", type=int, default=min(8, max(1, (os.cpu_count() or 2) // 2)))
    parser.add_argument("--cmake-arg", action="append", default=[])
    parser.add_argument("--source", help="add: account URL holding psxrecomp and recomp-ui, "
                        "e.g. https://github.com/NAME (default: where this engine clone came from)")
    parser.add_argument("--branch", help="add: branch of both to track (default: this engine clone's branch)")
    args = parser.parse_args()
    if args.command != "add" and (args.source or args.branch):
        parser.error("--source and --branch only apply to add")
    root = args.project_root.resolve()
    if args.command == "add":
        if not args.disc:
            parser.error("add needs --disc pointing to the original disc")
        root.mkdir(parents=True, exist_ok=True)
        if any((root / p).exists() for p in ("game.toml", "title.toml", "CMakeLists.txt")):
            parser.error("add will not overwrite an existing title")
        if not (root / '.git').exists():
            run(['git', 'init', root], root)
        attach_dependencies(root, args.source, args.branch)
        run(['git', 'submodule', 'update', '--init', '--recursive'], root)
        run([sys.executable, ENGINE / "tools/new_project_layout/probe_disc.py", args.disc,
             "--write-game-toml", root / "game.toml", "--write-seeds", root / "seeds/ghidra_funcs.txt"], root)
        config = (root / "game.toml").read_text(encoding="utf-8")
        config = config.replace('out_dir = "generated"', 'out_dir = "build/generated/game"')
        (root / "game.toml").write_text(config, encoding="utf-8", newline="\n")
        (root / "title.toml").write_text('[title]\n[build]\n', encoding="utf-8")
        (root / "CMakeLists.txt").write_text('cmake_minimum_required(VERSION 3.20)\nproject(PSXTitle C CXX)\n'
            'set(PSXRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp" CACHE PATH "Shared engine")\n'
            'include("${PSXRECOMP_ROOT}/cmake/PsxTitle.cmake")\npsxrecomp_add_title()\n', encoding="utf-8")
        (root / ".gitignore").write_text(GITIGNORE, encoding="utf-8")
    data = load_title(root, args.manifest)
    if args.command == "add":
        title = data["title"]
        product = title["executable"]
        tokens = dict(GAME_NAME=title["name"], ZIP_PREFIX=product,
                      EXE_BASENAME=product, ENV_PREFIX="PSX_" + product.upper().replace("-", "_"),
                      VERSION="0.1.0", GAME_ID=title["id"], DIAGNOSTIC_ID=title["diagnostics_id"])
        templates = ENGINE / "tools/new_project_layout/templates"
        release = render_template(templates / "release.toml.in",
                                  dict(tokens, GAME_NAME=json.dumps(title["name"], ensure_ascii=False)[1:-1]))
        release += '\n[diagnostics]\ngame_id = ' + json.dumps(title["id"]) + '\npackage_id = ' + json.dumps(title["diagnostics_id"]) + '\n'
        release = release.replace('icon = "assets/psxrecomp.png"',
                                  'icon = "psxrecomp/assets/psxrecomp.png"')
        files = {
            "VERSION": "0.1.0\n",
            "README.md": "# " + title["name"] + "\n\nSelect the original disc in the launcher.\n\n"
                         "Build: `python psxrecomp/tools/title.py build --project-root . --mode release --disc <original-disc> --bios <original-SCPH1001-image>`\n\n"
                         "Release: `python psxrecomp/tools/package_title_release.py --root . --channel public --bios <original-SCPH1001-image>`\n",
            "packaging/release.toml": release,
            "packaging/release/START_HERE.txt": render_template(templates / "START_HERE.txt.in",
                                                              dict(tokens, VERSION="@VERSION@"),
                                                              deferred_tokens=("VERSION",)),
            "packaging/linux/" + product + ".desktop": render_template(templates / "app.desktop.in", tokens),
            "mods/preloaded/packages/" + title["diagnostics_id"] + "/1.0.0/manifest.toml":
                render_template(templates / "diagnostics.toml.in", tokens),
        }
        for relative, text in files.items():
            path = root / relative
            if path.exists():
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8", newline="\n")
    # generate already source-checks and incrementally builds the shared
    # emitters. A second emitter tree here duplicates that compilation.
    os.environ["CMAKE_BUILD_PARALLEL_LEVEL"] = str(args.jobs)
    os.environ["PSXRECOMP_AOT_WORKERS"] = str(args.jobs)
    generation = [sys.executable, ENGINE / "psxrecomp_cli.py", "generate", "--project-root", root,
                  "--config", data["title"]["game_config"]]
    if args.disc:
        generation += ["--disc", args.disc]
    run(generation, root)
    if args.command == "build":
        build = root / "build" / args.mode
        options = ["-DPSXRECOMP_ROOT=" + ENGINE.as_posix(), "-DPSX_BUILD_MODE=" + args.mode,
                   "-DPSX_TITLE_MANIFEST=" + args.manifest,
                   "-DCMAKE_BUILD_TYPE=" + ("Release" if args.mode == "release" else "Debug"),
                   "-DPython3_EXECUTABLE=" + Path(sys.executable).as_posix(), *args.cmake_arg]
        if args.bios:
            options.append("-DPSXRECOMP_BIOS_SCPH1001_IMAGE=" + args.bios.resolve().as_posix())
        rebuild = [sys.executable, ENGINE / "psxrecomp_cli.py", "rebuild", "--project-root", root,
                   "--config", data["title"]["game_config"], "--build-dir", build, "--no-pgo"]
        if args.disc:
            rebuild += ["--disc", args.disc]
        rebuild += ["--cmake-extra=" + option for option in options]
        run(rebuild, root)

if __name__ == "__main__":
    main()
