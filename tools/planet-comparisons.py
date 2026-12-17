"""Fixed-coordinate PlanetPreview comparisons. Run from the repository root."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import time

# seed, latitude, longitude, height above ground (km), pitch, solar elevation
SITES = {
    "orbit": (77, -31.64, -166.64, 4500, 72, 36),
    "pole": (77, 80, 30, 1800, 74, 36),
    "ice-edge": (77, 57, -70, 850, 80, 19),
    "south": (77, -77, 80, 1600, 76, 23),
    "desert": (77, -16.171875, 172.265625, 530, 77, 36),
    "shelf": (77, -31.64, -166.64, 420, 72, 15),
    "canopy": (77, -16.171875, -153.984375, 0.042, 24, 36),
    "walk": (77, -16.171875, -153.984375, 0.002, -8, 36),
    "equator": (77, 0, -44, 600, 65, 45),
    "fjord": (77, -51.33, 63.98, 110, 53, 25),
    "second": (15, 34, 12, 3200, 70, 36),
    "dry": (15, 34, 12, 3200, 70, 36),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--exe", type=Path, default=Path("build/bin/Release/PlanetPreview.exe"))
    parser.add_argument("--sites", nargs="+", choices=SITES, default=list(SITES))
    parser.add_argument("--width", type=int, default=768)
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--raster", choices=["auto", "cpu", "vulkan"], default="auto")
    parser.add_argument("--cache", type=Path)
    parser.add_argument("--season", type=int, choices=range(12), default=0)
    args = parser.parse_args()
    args.folder.mkdir(parents=True, exist_ok=False)
    digest = hashlib.sha256(args.exe.read_bytes()).hexdigest()
    for site in args.sites:
        seed, lat, lon, altitude, pitch, sun = SITES[site]
        for run in range(args.repeat):
            image = args.folder / f"{site}-{run}.png"
            cmd = list(map(str, [args.exe.resolve(), "--view", "flight", "--raster", args.raster, "--width", args.width,
                                 "--seed", seed, "--latitude", lat, "--longitude", lon,
                                 "--altitude", altitude, "--pitch", pitch, "--sun-height", sun,
                                 "--season", args.season, "--water", int(site != "dry"), "-o", image]))
            if args.cache:
                cmd.extend(["--cache", str(args.cache)])
            start = time.perf_counter()
            result = subprocess.run(cmd, capture_output=True, text=True)
            elapsed = time.perf_counter() - start
            if result.returncode:
                raise SystemExit(result.stdout + result.stderr)
            record = dict(site=site, run=run, seconds=elapsed, command=cmd,
                          exe_sha256=digest, log=result.stdout.splitlines())
            with (args.folder / "runs.jsonl").open("a", encoding="utf-8") as file:
                print(json.dumps(record), file=file)
            print(site, run, round(elapsed, 3), result.stdout.strip(), flush=True)


if __name__ == "__main__":
    main()
