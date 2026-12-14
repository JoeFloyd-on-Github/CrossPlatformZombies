#!/usr/bin/env python3
"""Pastes shaders/photo_common.glsl and photo_light.glsl into every shader that has their markers.

qsb (Qt's shader baker) has no #include, so the photo-realistic shaders carry copies of the shared blocks between
    // ---- photo common ----  ...  // ---- end photo common ----
    // ---- photo light ----   ...  // ---- end photo light ----
Edit the master files, then run this from the repository root (or anywhere: paths are relative to this script).
"""
import pathlib
import re

root = pathlib.Path(__file__).resolve().parent.parent / "shaders"
blocks = {
    "photo common": (root / "photo_common.glsl").read_text(encoding="utf-8").strip("\n"),
    "photo light": (root / "photo_light.glsl").read_text(encoding="utf-8").strip("\n"),
}
changed = 0
for path in sorted(root.glob("*.*")):
    if path.suffix not in (".vert", ".frag"):
        continue
    text = path.read_text(encoding="utf-8")
    new = text
    for name, body in blocks.items():
        pattern = re.compile(r"(// ---- %s ----\n).*?(// ---- end %s ----)" % (name, name), re.S)
        new = pattern.sub(lambda m: m.group(1) + body + "\n" + m.group(2), new)
    if new != text:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(new)
        changed += 1
        print("updated", path.name)
print(changed, "file(s) updated")
