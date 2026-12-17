"""Render all orbits in each requested PlanetPreview system, in radial order."""
import argparse
import json
from pathlib import Path
import re
import subprocess

REPORT = re.compile(
    r"Seed (\d+) orbit (\d+)/(\d+) ([\w -]+) radius (\d+) km, "
    r"([\d.]+) AU, ([\d.]+) Earth flux, (\d+) moons"
)


def render(exe, folder, seed, number, width):
    image = folder / f"{seed}-{number}.png"
    command = [str(exe), "--view", "orbit", "--seed", str(seed), "--planet", str(number),
               "--width", str(width), "--phase", "35", "--cache", "", "-o", str(image)]
    run = subprocess.run(command, capture_output=True, text=True, check=True)
    report = REPORT.search(run.stdout)
    surface = re.search(r"^Surface ([a-zA-Z ,+-]+)$", run.stdout, re.MULTILINE)
    if not surface or not report or not image.is_file():
        raise RuntimeError(run.stdout + run.stderr)
    star, orbit, total, kind, radius, au, flux, moons = report.groups()
    if (int(star), int(orbit)) != (seed, number):
        raise RuntimeError("Preview returned a different planet")
    return dict(seed=seed, orbit=number, total=int(total), kind=kind, regime=surface[1], radius=int(radius),
                au=au, flux=flux, moons=int(moons), image=image.name)


def write_index(folder, records):
    rows = []
    for p in records:
        if p["orbit"] == 1:
            rows.append(f'<h2>Seed {p["seed"]}</h2>')
        rows.append(f'<a href="{p["image"]}"><img loading="lazy" alt="{p["kind"]}" src="{p["image"]}">'
                    f'<b>{p["orbit"]} / {p["total"]} &nbsp; {p["kind"]}</b><small>{p["regime"]}</small>'
                    f'<small>{p["au"]} AU &nbsp; R {p["radius"]:,} km &nbsp; Moons {p["moons"]}</small></a>')
    page = """<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>Planet atlas</title><style>
body{font:16px system-ui;background:#0c1016;color:#eaf0f6;margin:3vw}
main{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(260px,100%),1fr));gap:18px}
h2{grid-column:1/-1;border-top:1px solid #354052;padding-top:20px;margin-bottom:0}
a{color:inherit;text-decoration:none}a:hover{color:#78d7ff}
img{display:block;width:100%;aspect-ratio:16/9;margin-bottom:8px;border-radius:8px}
small{display:block;color:#acbdd0;margin-top:4px}</style>
<h1>Planet atlas</h1><p>Each system runs from the innermost orbit outward. Portraits are scaled to fit.</p>
<main>"""
    (folder / "index.html").write_text(page + "\n".join(rows) + "</main>", encoding="utf8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--seeds", type=int, nargs="+", required=True)
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--exe", type=Path, default=Path("build/bin/Release/PlanetPreview.exe"))
    args = parser.parse_args()
    args.folder.mkdir(parents=True, exist_ok=False)
    records = []
    for seed in dict.fromkeys(args.seeds):
        first = render(args.exe.resolve(), args.folder, seed, 1, args.width)
        records.append(first)
        for i in range(2, first["total"] + 1):
            records.append(render(args.exe.resolve(), args.folder, seed, i, args.width))
        (args.folder / "planets.json").write_text(json.dumps(records, indent=2), encoding="utf8")
        write_index(args.folder, records)
        print(f"Seed {seed} complete, {len(records)} planets so far", flush=True)


if __name__ == "__main__":
    main()
