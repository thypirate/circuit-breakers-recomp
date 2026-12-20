# App icon source

The app icon (`psxrecomp.ico`, `psxrecomp.png`, `psxrecomp.svg`) is our own drawing. `tools/icon/draw_icon.py` draws it
from plain shapes (lines, circles and blurs). It reads no image, and no logo, cover art or other game artwork is used
in it.

- **Design:** a race circuit drawn like a wiring diagram, with an open breaker switch in its top straight, on a dark
  rounded square with an electric blue glow and a thin blue rim.
- **Sizes:** the `.ico` holds 16, 24, 32, 48, 64, 128 and 256 px. The 16 and 24 px images use a simpler circuit, so the
  open switch stays readable. `psxrecomp.png` (window icon and AppImage icon) is 512 px, because linuxdeploy rejects
  larger AppImage icons. `psxrecomp.svg` wraps a 256 px image, since the artwork is raster.

The repository holds no official logo, cover or box art: projects that ship them, in the repository or in a release,
cannot be listed on recomp catalog sites. Circuit Breakers belongs to its respective owners. This is an unofficial,
noncommercial fan port with no affiliation with them.

## README screenshot

`cb-canyon-start.jpg` is a frame of the recompiled port itself: the start of a one-player race on the CANYON 2 course,
with the default look (16:9, 4x internal resolution). It was captured with the runtime's `present_shot` (the composed
window output, 1280x720) after loading that course's savestate. It is used only in the README.

## Launcher cover

The launcher comes with no box art, so it draws its own placeholder. A player can show their own cover by putting a
PNG, JPG or TGA image in `build-win/artwork/SLUS-00697/` next to the exe; a file with `front` in its name is shown first.

## Regenerating

Run from this repository's root, with Pillow and imagequant installed:

```bash
python -I tools/icon/draw_icon.py --out assets --preview icon-preview.png
```

The output is the same on every run.
