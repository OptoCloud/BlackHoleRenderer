#!/usr/bin/env python3
"""Image-level Kerr shadow check.

Renders the capture mask with the shipped renderer (headless --render-still) and
compares the shadow's size with closed-form results at a FINITE observer distance:

  A  Schwarzschild, hovering observer:  sin(alpha) = sqrt(27) M/r0 sqrt(1 - 2M/r0)
  B  Schwarzschild, the default (Kerr-Schild slice-normal) observer: A aberrated by v = 2M/r0 inward
  C  Kerr, hovering observer on the spin axis: the shadow is a circle,
       sin(alpha) = sqrt((eta + a^2) Delta0) / (r0^2 + a^2), eta of the L_z = 0 spherical orbit
  D  Kerr, hovering (ZAMO) observer in the equatorial plane: angular width of the shadow
       along the equator = psi(prograde) + psi(retrograde), from the two circular photon orbits

This exercises everything between the camera and the mask: ray generation, the observer
tetrad, the fp64 integrator and the tile renderer. Needs python OpenEXR + numpy and a GPU.

Usage: python shadow_check.py [path/to/BlackHoleRenderer.exe]     exit code 0 = all pass
"""
import json, math, os, subprocess, sys, tempfile

import numpy as np
import OpenEXR

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build", "bin", "Release", "BlackHoleRenderer.exe")
SIZE = 512
FOVY = 0.6
ABSORBED = 1          # hit.id of an absorbed centre ray (docs/Image-Export.md, Shaders/BlackHole/Codes.hlsli)
OFF = {"diskEnabled": False, "starEnabled": False, "objEnabled": False, "sunEnabled": False,
       "mass": 1.0, "cameraVelocityBlend": 0.0, "ssaaSamples": 1, "maxSteps": 4000}


def render(tmp, name, pos, yaw, pitch, params):
    tl = os.path.join(tmp, name + ".json")
    out = os.path.join(tmp, name + ".exr")
    p = dict(OFF); p.update(params)
    with open(tl, "w") as f:
        json.dump({"version": 1, "fps": 30, "smooth": True, "animateParams": True,
                   "keys": [{"t": 0, "pos": pos, "yaw": yaw, "pitch": pitch, "roll": 0.0, "fovY": FOVY, "params": p}]}, f)
    r = subprocess.run([os.path.abspath(EXE), "--render-still", out, "--timeline", tl, "--time", "0",
                        "--size", "%dx%d" % (SIZE, SIZE), "--draft"],
                       cwd=os.path.dirname(os.path.abspath(EXE)), capture_output=True, text=True, timeout=900)
    if r.returncode != 0 or not os.path.exists(out):
        raise RuntimeError("render failed (%d): %s" % (r.returncode, (r.stdout + r.stderr)[-600:]))
    return hit_ids(out) == ABSORBED


def hit_ids(path):
    """The centre-ray class per pixel: hit.id of the data part (multi-part or --single-part
    file), or the low byte of hitMask.Y in files written before that layout."""
    f = OpenEXR.File(path, separate_channels=True)
    for part in f.parts:
        ch = part.channels
        for name in ("hit.id", "data.hit.id"):
            if name in ch:
                return np.rint(ch[name].pixels).astype(np.uint32)
        if "hitMask.Y" in ch:
            return ch["hitMask.Y"].pixels.astype(np.uint32) & 0xFF
    raise RuntimeError("%s has no hit.id (or hitMask.Y) channel" % path)


FOCAL = (SIZE / 2) / math.tan(FOVY / 2)          # pixels


def circle_radius_angle(mask):
    """Angular radius of a (near-centred) circular shadow, from its area."""
    area = float(mask.sum())
    ys, xs = np.nonzero(mask)
    cx, cy = xs.mean() + 0.5 - SIZE / 2, ys.mean() + 0.5 - SIZE / 2
    rpx = math.sqrt(area / math.pi)
    off = math.hypot(cx, cy)
    # A cone of half-angle alpha whose axis is `off` pixels from the centre: to first order
    # the image is an ellipse of area pi f^2 tan^2(alpha) / cos^3(tilt).
    tilt = math.atan(off / FOCAL)
    alpha = math.atan(rpx * math.cos(tilt) ** 1.5 / FOCAL)
    # circularity: spread of the boundary radius about the centroid
    d = np.hypot(xs + 0.5 - SIZE / 2 - cx, ys + 0.5 - SIZE / 2 - cy)
    return alpha, off, float(d.max()) / rpx


def row_width_angle(mask):
    """Angle between the two shadow edges along the image's middle rows."""
    rows = mask[SIZE // 2 - 1:SIZE // 2 + 1]
    out = []
    for row in rows:
        xs = np.nonzero(row)[0]
        xl, xr = xs.min() - SIZE / 2, xs.max() + 1 - SIZE / 2
        out.append(math.atan(xr / FOCAL) - math.atan(xl / FOCAL))
    return sum(out) / len(out)


def photon_orbit_equatorial(a, prograde):
    return 2.0 * (1.0 + math.cos(2.0 / 3.0 * math.acos(-a if prograde else a)))


def xi_of(r, a):
    return (r * r * (3.0 - r) - a * a * (r + 1.0)) / (a * (r - 1.0))


def eta_of(r, a):
    return r ** 3 * (4.0 * a * a - r * (r - 3.0) ** 2) / (a * a * (r - 1.0) ** 2)


def main():
    results = []
    with tempfile.TemporaryDirectory() as tmp:
        # ---- A, B: Schwarzschild at r0 = 30 M ----
        r0 = 30.0
        alpha = math.asin(math.sqrt(27.0) / r0 * math.sqrt(1.0 - 2.0 / r0))
        got, off, circ = circle_radius_angle(render(tmp, "A", [r0, 0, 0], math.pi, 0.0, {"spin": 0.0, "cameraHover": 1.0}))
        results.append(("A  Schwarzschild, hovering, r0=30", got, alpha, 0.004, "circularity %.4f" % circ))

        # cameraHover = 0 is the normal observer of the Kerr-Schild time slices, which moves
        # inward at v = 2M/r0 relative to the hovering one (gamma = 1/sqrt(1 - (2M/r0)^2)).
        v = 2.0 / r0
        alpha_ff = math.acos((math.cos(alpha) + v) / (1.0 + v * math.cos(alpha)))
        got, off, circ = circle_radius_angle(render(tmp, "B", [r0, 0, 0], math.pi, 0.0, {"spin": 0.0, "cameraHover": 0.0}))
        results.append(("B  Schwarzschild, slice-normal, r0=30", got, alpha_ff, 0.004, "circularity %.4f" % circ))

        # ---- C: Kerr a = 0.9, on the axis at r0 = 25 M (KS: z = r on the axis) ----
        a, r0 = 0.9, 25.0
        lo, hi = 1.0 + 1e-9, 4.0                     # root of xi(r) = 0 outside the horizon's r = M
        f = lambda r: r ** 3 - 3.0 * r * r + a * a * r + a * a
        lo = 1.0 + math.sqrt(1.0 - a * a)
        for _ in range(200):
            mid = 0.5 * (lo + hi)
            if f(lo) * f(mid) <= 0.0: hi = mid
            else: lo = mid
        eta = eta_of(0.5 * (lo + hi), a)
        delta0 = r0 * r0 - 2.0 * r0 + a * a
        alpha = math.asin(math.sqrt((eta + a * a) * delta0) / (r0 * r0 + a * a))
        got, off, circ = circle_radius_angle(render(tmp, "C", [0, 0, r0], 0.0, -math.radians(89.0), {"spin": a, "cameraHover": 1.0}))
        results.append(("C  Kerr a=0.9, on axis, r0=25", got, alpha, 0.004, "circularity %.4f, centre %.1f px off" % (circ, off)))

        # ---- D: Kerr a = 0.9, equatorial ZAMO at r0 = 25 M (KS: x^2 + y^2 = r^2 + a^2) ----
        A = (r0 * r0 + a * a) ** 2 - a * a * delta0
        omega = 2.0 * a * r0 / A
        lapse = math.sqrt(delta0 * r0 * r0 / A)
        def psi(xi):
            return math.asin(abs(xi * lapse / (math.sqrt(A) / r0 * (1.0 - omega * xi))))
        width = psi(xi_of(photon_orbit_equatorial(a, True), a)) + psi(xi_of(photon_orbit_equatorial(a, False), a))
        mask = render(tmp, "D", [math.sqrt(r0 * r0 + a * a), 0, 0], math.pi, 0.0, {"spin": a, "cameraHover": 1.0})
        got = row_width_angle(mask)
        results.append(("D  Kerr a=0.9, equatorial width, r0=25", got, width, 0.004, ""))

    ok = True
    for name, got, want, tol, extra in results:
        rel = got / want - 1.0
        good = abs(rel) <= tol
        ok &= good
        print("%-42s %s  measured %.6f rad, exact %.6f rad, %+.3f %% (limit %.1f %%)  %s"
              % (name, "PASS" if good else "FAIL", got, want, rel * 100.0, tol * 100.0, extra))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
