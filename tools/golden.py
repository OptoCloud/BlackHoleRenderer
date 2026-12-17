#!/usr/bin/env python3
"""Golden-image regression driver (docs/Testing.md, "Golden images").

  golden.py bless [--runs 5] [--margin 4] [--allow-nonfinite] [SCENE...]
                                                       render each scene RUNS times, store run 0 as the
                                                       baseline and the measured tolerances beside it
                                                       (refuses NaN or infinite colour in run 0)
  golden.py check [SCENE...]                           render each scene once and compare with its baseline;
                                                       a scene blessed on another GPU is skipped
  golden.py noise [--runs 5] [SCENE...]                render RUNS times and print the noise (writes nothing)

Scenes are listed in Tests/Golden/scenes.json (timeline + size). Baselines are Tests/Golden/<scene>.exr
(Git LFS; the renderer's multi-part EXR, every channel of the beauty and data parts is compared) and
<scene>.tol.json. It uses the shipped BlackHoleRenderer and GoldenTool, so it needs the GPU:
never run it while a long render or the VR session uses it. Exit code 0 = all pass.

Environment: BHR_BIN_DIR overrides build/bin/Release.
"""
import argparse, json, os, shutil, subprocess, sys, tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
GOLD = os.path.join(ROOT, "Tests", "Golden")
EXT = ".exe" if os.name == "nt" else ""


def bin_dir():
    d = os.environ.get("BHR_BIN_DIR")
    if d:
        return d
    for c in (os.path.join(ROOT, "build", "bin", "Release"), os.path.join(ROOT, "build", "bin")):
        if os.path.exists(os.path.join(c, "BlackHoleRenderer" + EXT)):
            return c
    sys.exit("BlackHoleRenderer not found; build Release or set BHR_BIN_DIR")


def render(scene, size, out):
    exe = os.path.join(bin_dir(), "BlackHoleRenderer" + EXT)
    tl = os.path.join(GOLD, scene + ".timeline.json")
    if os.path.exists(out):
        os.remove(out)
    r = subprocess.run([exe, "--render-still", out, "--timeline", tl, "--time", "0", "--size", size],
                       cwd=bin_dir(), capture_output=True, text=True, timeout=600)
    if r.returncode != 0 or not os.path.exists(out):
        sys.exit("render of %s failed (%d): %s" % (scene, r.returncode, (r.stdout + r.stderr)[-600:]))


def tool(*args):
    exe = os.path.join(bin_dir(), "GoldenTool" + EXT)
    return subprocess.run([exe, *args], cwd=bin_dir())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["bless", "check", "noise"])
    ap.add_argument("scenes", nargs="*")
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--margin", type=float, default=4.0)
    ap.add_argument("--allow-nonfinite", action="store_true", help="keep a baseline with NaN or infinite colour")
    a = ap.parse_args()
    cfg = json.load(open(os.path.join(GOLD, "scenes.json")))
    scenes = a.scenes or cfg["scenes"]
    for s in scenes:
        if s not in cfg["scenes"]:
            sys.exit("unknown scene " + s)
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for s in scenes:
            print("== " + s)
            if a.cmd == "check":
                out = os.path.join(tmp, s + ".exr")
                render(s, cfg["size"], out)
                r = tool("compare", os.path.join(GOLD, s + ".exr"), out, "--tol", os.path.join(GOLD, s + ".tol.json"))
                bad += r.returncode not in (0, 3)  # 3: blessed on another GPU, skipped
                continue
            if a.runs < 2:
                sys.exit("need --runs >= 2")
            runs = []
            for i in range(a.runs):
                out = os.path.join(tmp, "%s_%d.exr" % (s, i))
                render(s, cfg["size"], out)
                runs.append(out)
            tol = os.path.join(GOLD, s + ".tol.json") if a.cmd == "bless" else os.path.join(tmp, s + ".tol.json")
            extra = ["--allow-nonfinite"] if a.allow_nonfinite else []
            r = tool("tolerances", tol, *runs, "--margin", str(a.margin), *extra)
            bad += r.returncode != 0
            if a.cmd == "bless" and r.returncode == 0:
                shutil.copyfile(runs[0], os.path.join(GOLD, s + ".exr"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
