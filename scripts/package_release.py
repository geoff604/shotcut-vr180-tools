#!/usr/bin/env python3
"""Builds the Windows release files: python scripts/package_release.py v1.0.0

Needs git and MinGW-w64 GCC on the PATH. Run it on a clean checkout of the release tag.
Writes one zip with all OpenFX plugins, one zip per plugin and SHA256SUMS.txt to dist/<version>.
The frei0r versions are not released.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OPENFX_URL = "https://github.com/AcademySoftwareFoundation/openfx.git"
OPENFX_COMMIT = "1127262e22a19f481ad7d7b86052277009214fbc"
COMMON = ["-O3", "-Wall", "-Wextra", "-shared", "-fvisibility=hidden"]
# folder, bundle name, zip name, compiler arguments, extra files for the bundle
PLUGINS = [
    ("vr180-face-blur", "VR180FaceBlur", "VR180-Face-Blur",
     ["-std=gnu11", "-static", "-Wa,-muse-unaligned-vector-move", "-I.", "-Isrc", "ofx/vr180_face_blur_ofx.c", "src/*.c", "src/models.S"],
     ["LICENSE", "THIRD_PARTY_NOTICES.md"]),
    ("vr180-stereo-placer", "VR180StereoPlacer", "VR180-Stereo-Placer",
     ["-std=c11", "-static-libgcc", "ofx/vr180_stereo_place_ofx.c"], ["LICENSE"]),
    ("vr180-anaglyph-preview", "VR180AnaglyphPreview", "VR180-Anaglyph-Preview",
     ["-std=c11", "-static-libgcc", "ofx/vr180_anaglyph_ofx.c"], ["LICENSE"]),
    ("vr180-lut3d", "VR180Lut3D", "VR180-LUT-3D",
     ["-std=gnu11", "-static-libgcc", "ofx/vr180_lut3d_ofx.c"], ["LICENSE"]),
]


def run(*args, **kw):
    return subprocess.run(args, check=True, text=True, capture_output=True, **kw).stdout.strip()


def expand(folder, args):
    for a in args:
        if a.endswith("*.c"):
            yield from sorted(f"{a[:-3]}{n}" for n in os.listdir(os.path.join(folder, a[:-3])) if n.endswith(".c"))
        else:
            yield a


def write_zip(path, files, date):
    """files: {name in zip: path on disk}. Fixed order and dates, so equal input gives an equal zip."""
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in sorted(files):
            info = zipfile.ZipInfo(name, date)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            with open(files[name], "rb") as f:
                z.writestr(info, f.read())


def main():
    if len(sys.argv) != 2 or not sys.argv[1].startswith("v"):
        sys.exit(__doc__)
    if run("git", "status", "--porcelain", cwd=ROOT):
        sys.exit("The checkout has uncommitted changes.")
    out = os.path.join(ROOT, "dist", sys.argv[1])
    if os.path.exists(out):
        sys.exit(f"{out} exists already; remove it first.")
    stage = os.path.join(out, "stage")
    os.makedirs(stage)

    openfx = os.path.join(stage, "openfx")
    run("git", "init", "-q", openfx)
    run("git", "fetch", "-q", "--depth", "1", OPENFX_URL, OPENFX_COMMIT, cwd=openfx)
    run("git", "checkout", "-q", "FETCH_HEAD", cwd=openfx)

    day = run("git", "log", "-1", "--format=%cd", "--date=format:%Y %m %d", cwd=ROOT).split()
    date = tuple(int(x) for x in day) + (0, 0, 0)
    shared = {"INSTALL.txt": os.path.join(ROOT, "INSTALL.md"), "LICENSE.txt": os.path.join(ROOT, "LICENSE"),
              "OpenFX-LICENSE.txt": os.path.join(openfx, "LICENSE.md")}
    everything, zips = dict(shared), []
    for folder, name, zip_name, args, extra in PLUGINS:
        src = os.path.join(ROOT, folder)
        binary = os.path.join(stage, name + ".ofx")
        subprocess.run(["gcc", *COMMON, "-I" + os.path.join(openfx, "include"), *expand(src, args), "-lm", "-o", binary], check=True, cwd=src)
        bundle = f"{name}.ofx.bundle/Contents/"
        files = {bundle + f"Win64/{name}.ofx": binary, bundle + "Info.plist": os.path.join(src, "ofx", "Info.plist")}
        files.update({bundle + "Resources/" + e: os.path.join(src, e) for e in extra})
        files[bundle + "Resources/OpenFX-LICENSE.txt"] = shared["OpenFX-LICENSE.txt"]
        panels = os.path.join(src, "shotcut-extension")     # settings panels for Shotcut, next to the bundles in the zip
        for path, _, names in os.walk(panels):
            files.update({os.path.relpath(os.path.join(path, n), panels).replace(os.sep, "/"): os.path.join(path, n) for n in names})
        everything.update(files)
        zips.append((zip_name, {**shared, **files}))
    zips.append(("VR180-Tools-All", everything))

    sums = []
    for name, files in zips:
        path = os.path.join(out, f"{name}-Windows-x64.zip")
        write_zip(path, files, date)
        with open(path, "rb") as f:
            sums.append(f"{hashlib.sha256(f.read()).hexdigest()}  {os.path.basename(path)}\n")
    with open(os.path.join(out, "SHA256SUMS.txt"), "w", newline="\n") as f:
        f.writelines(sorted(sums, key=lambda s: s.split()[1]))
    shutil.rmtree(stage, onerror=lambda fn, p, e: (os.chmod(p, 0o700), fn(p)))     # git marks its files read-only
    print("".join(sums) + f"Done: {out}")


if __name__ == "__main__":
    main()
