#!/usr/bin/env python3
"""Builds the Maatje pet artwork (src/activities/pet/PetSprites.cpp) from the
1-bit source sheets in tools/sticky/pet_art/src.

The sources were drawn with Gemini (gemini-3-pro-image) as black line art and
are thresholded to 1 bit. Each sprite is scaled down with area averaging and
thresholded again, and gets a mask: the inside of the drawing is opaque white
(with a thin halo) so the pet covers the room behind it.

Pixels are stored as run lengths, one byte per run: state in the top 2 bits
(0 = transparent, 1 = white, 2 = black) and run - 1 in the low 6 bits; runs
continue across rows.

    python tools/sticky/pet_art/pet_art.py            # writes the .cpp/.h
    python tools/sticky/pet_art/pet_art.py --mockup DIR   # also previews
"""
import argparse
import pathlib

import numpy as np
from PIL import Image
from scipy import ndimage

HERE = pathlib.Path(__file__).resolve().parent
SRC = HERE / "src"
OUT = HERE.parents[2] / "src" / "activities" / "pet"

STAGES = ["baby", "kid", "teen", "champ"]
POSES = ["happy", "excited", "sad", "sleepy", "eating", "asleep"]
SMALL_POSES = ["happy", "excited", "sad"]
# Height of the standing (happy) pose per stage, in pixels.
ROOM_HEIGHT = {"baby": 196, "kid": 210, "teen": 222, "champ": 232}
SMALL_HEIGHT = 104
SLEEP_SCALE = 1.3  # the asleep pose on the night screen, relative to the room size
ICONS = {  # name: (sheet, column, row, columns, rows, height)
    "bowl": ("items", 0, 0, 4, 2, 62),
    "ball": ("items", 1, 0, 4, 2, 62),
    "chat": ("items", 2, 0, 4, 2, 58),
    "moon": ("items", 3, 0, 4, 2, 62),
    "poop": ("items", 0, 1, 4, 2, 62),
    "heart": ("items", 2, 1, 4, 2, 40),
    "trophy": ("items", 3, 1, 4, 2, 120),
    "bowl_s": ("items", 0, 0, 4, 2, 34),
    "ball_s": ("items", 1, 0, 4, 2, 34),
    "moon_s": ("items", 3, 0, 4, 2, 34),
    "math": ("menu", 0, 0, 4, 2, 104),
    "german": ("menu", 1, 0, 4, 2, 104),
    "football": ("menu", 2, 0, 4, 2, 104),
    "facts": ("menu", 3, 0, 4, 2, 104),
    "penalty": ("menu", 0, 1, 4, 2, 96),
    "story": ("menu", 1, 1, 4, 2, 104),
    "joke": ("menu", 2, 1, 4, 2, 104),
    "riddle": ("menu", 3, 1, 4, 2, 104),
}
EGG_HEIGHT = 230
ROOM_SIZE = (480, 440)
NIGHT_SIZE = (480, 600)


def load(name):
    """Ink as a bool array (True = black)."""
    return np.array(Image.open(SRC / f"{name}.png").convert("L")) < 128


def cell(ink, col, row, cols, rows):
    h, w = ink.shape
    return ink[row * h // rows:(row + 1) * h // rows, col * w // cols:(col + 1) * w // cols]


def bbox(ink, pad=6):
    ys, xs = np.nonzero(ink)
    y0, y1 = max(0, ys.min() - pad), min(ink.shape[0], ys.max() + pad + 1)
    x0, x1 = max(0, xs.min() - pad), min(ink.shape[1], xs.max() + pad + 1)
    return ink[y0:y1, x0:x1]


def scaled(arr, scale, threshold):
    """Area-averaged downscale of a bool array, thresholded."""
    h, w = arr.shape
    size = (max(1, round(w * scale)), max(1, round(h * scale)))
    im = Image.fromarray((arr * 255).astype(np.uint8)).resize(size, Image.BOX)
    return np.array(im) >= threshold


def sprite(ink, scale, masked=True, halo=2):
    """States: 0 transparent, 1 white, 2 black."""
    # Black where at least ~30% of the area is ink keeps thin lines solid.
    black = scaled(ink, scale, 76)
    if not masked:
        return np.where(black, 2, 0).astype(np.uint8)
    # The mask at full size: ink closed over small gaps, holes filled.
    closed = ndimage.binary_closing(ink, iterations=4)
    filled = ndimage.binary_fill_holes(closed)
    mask = scaled(filled, scale, 128)
    if halo:
        mask = ndimage.binary_dilation(mask, iterations=halo)
    return np.where(black, 2, np.where(mask, 1, 0)).astype(np.uint8)


def rle(states):
    flat = states.flatten()
    out = bytearray()
    i = 0
    while i < len(flat):
        s = flat[i]
        j = i
        while j < len(flat) and flat[j] == s and j - i < 64:
            j += 1
        out.append((int(s) << 6) | (j - i - 1))
        i = j
    return bytes(out)


def build():
    sprites = {}  # name -> states
    for stage in STAGES:
        ink = load(stage)
        poses = [bbox(cell(ink, i % 3, i // 3, 3, 2)) for i in range(6)]
        scale = ROOM_HEIGHT[stage] / poses[0].shape[0]
        for pose, art in zip(POSES, poses):
            factor = SLEEP_SCALE if pose == "asleep" else 1.0
            sprites[f"{stage}_{pose}"] = sprite(art, scale * factor)
        small = SMALL_HEIGHT / poses[0].shape[0]
        for i, pose in enumerate(SMALL_POSES):
            sprites[f"{stage}_{pose}_small"] = sprite(poses[i], small)
    egg = load("egg")
    frames = [bbox(cell(egg, i % 2, i // 2, 2, 2)) for i in range(4)]
    scale = EGG_HEIGHT / max(f.shape[0] for f in frames)
    for i, art in enumerate(frames):
        sprites[f"egg{i}"] = sprite(art, scale)
    for name, (sheet, col, row, cols, rows, height) in ICONS.items():
        art = bbox(cell(load(sheet), col, row, cols, rows))
        sprites[f"icon_{name}"] = sprite(art, height / art.shape[0], halo=1)
    sprites["room"] = fit(load("room"), ROOM_SIZE, anchor="bottom")
    sprites["night"] = fit(load("night"), NIGHT_SIZE, anchor="bottom")
    return sprites


def fit(ink, size, anchor):
    """Scale to cover `size`, crop the sides (and the top when anchored to the bottom)."""
    w, h = size
    scale = max(w / ink.shape[1], h / ink.shape[0])
    black = scaled(ink, scale, 76)
    y0 = black.shape[0] - h if anchor == "bottom" else (black.shape[0] - h) // 2
    x0 = (black.shape[1] - w) // 2
    return np.where(black[y0:y0 + h, x0:x0 + w], 2, 0).astype(np.uint8)


def ident(name):
    return "k" + "".join(p.capitalize() for p in name.split("_"))


def write_cpp(sprites):
    total = 0
    body = []
    for name, states in sprites.items():
        data = rle(states)
        total += len(data)
        hexes = ",".join(f"0x{b:02x}" for b in data)
        body.append(f"const uint8_t {ident(name)}Data[] = {{{hexes}}};\n")
    lines = [
        "// Generated by tools/sticky/pet_art/pet_art.py; do not edit.\n",
        '#include "PetSprites.h"\n\nnamespace pet::sprites {\n\nnamespace {\n',
        *body,
        "}  // namespace\n\n",
    ]

    def ref(name):
        h, w = sprites[name].shape
        return f"{{{w}, {h}, {ident(name)}Data}}"

    lines.append("const Sprite kPets[4][kPoseCount] = {\n")
    for stage in STAGES:
        lines.append("    {" + ", ".join(ref(f"{stage}_{p}") for p in POSES) + "},\n")
    lines.append("};\n")
    lines.append("const Sprite kPetsSmall[4][kSmallPoseCount] = {\n")
    for stage in STAGES:
        lines.append("    {" + ", ".join(ref(f"{stage}_{p}_small") for p in SMALL_POSES) + "},\n")
    lines.append("};\n")
    lines.append("const Sprite kEggs[4] = {" + ", ".join(ref(f"egg{i}") for i in range(4)) + "};\n")
    lines.append("const Sprite kIcons[kIconCount] = {\n")
    for name in ICONS:
        lines.append(f"    {ref('icon_' + name)},\n")
    lines.append("};\n")
    lines.append(f"const Sprite kRoom = {ref('room')};\n")
    lines.append(f"const Sprite kNight = {ref('night')};\n")
    lines.append("\n}  // namespace pet::sprites\n")
    (OUT / "PetSprites.cpp").write_text("".join(lines), newline="\n")

    icons = ",\n  ".join(f"{''.join(p.capitalize() for p in n.split('_'))}" for n in ICONS)
    header = f"""// Generated by tools/sticky/pet_art/pet_art.py; do not edit.
#pragma once

#include <cstdint>

// Bitmap artwork for the pet: run-length coded, one byte per run (state in
// bits 7-6: 0 transparent, 1 white, 2 black; run - 1 in bits 5-0).
namespace pet::sprites {{

struct Sprite {{
  uint16_t width;
  uint16_t height;
  const uint8_t* data;
}};

enum Pose : uint8_t {{ Happy, Excited, Sad, Sleepy, Eating, Asleep, kPoseCount }};
enum SmallPose : uint8_t {{ SmallHappy, SmallExcited, SmallSad, kSmallPoseCount }};
enum Icon : uint8_t {{
  {icons},
  kIconCount
}};

// [stage - 1][pose]: Baby, Kid, Teen, Champ.
extern const Sprite kPets[4][kPoseCount];
extern const Sprite kPetsSmall[4][kSmallPoseCount];
// Egg in its nest: intact, cracked, broken, hatching.
extern const Sprite kEggs[4];
extern const Sprite kIcons[kIconCount];
// Backgrounds: the room ({ROOM_SIZE[0]}x{ROOM_SIZE[1]}) and the night scene ({NIGHT_SIZE[0]}x{NIGHT_SIZE[1]}).
extern const Sprite kRoom;
extern const Sprite kNight;

}}  // namespace pet::sprites
"""
    (OUT / "PetSprites.h").write_text(header, newline="\n")
    return total


def to_image(states):
    rgb = np.full(states.shape + (3,), 255, np.uint8)
    rgb[states == 0] = (200, 230, 255)  # transparent shows as blue in previews
    rgb[states == 2] = 0
    return Image.fromarray(rgb)


def blit(canvas, states, x, y):
    h, w = states.shape
    region = canvas[y:y + h, x:x + w]
    s = states[: region.shape[0], : region.shape[1]]
    region[s == 1] = 255
    region[s == 2] = 0


def mockups(sprites, out):
    from PIL import ImageDraw, ImageFont
    out.mkdir(parents=True, exist_ok=True)
    font = ImageFont.truetype("arialbd.ttf", 26)
    small = ImageFont.truetype("arial.ttf", 20)
    for stage in STAGES + ["egg"]:
        c = np.full((800, 480), 255, np.uint8)
        blit(c, sprites["room"], 0, 120)
        ground = 120 + 440 - 52
        if stage == "egg":
            e = sprites["egg1"]
            blit(c, e, 240 - e.shape[1] // 2, ground + 14 - e.shape[0])
        else:
            p = sprites[f"{stage}_happy"]
            blit(c, p, 240 - p.shape[1] // 2, ground - p.shape[0])
            q = sprites["icon_poop"]
            blit(c, q, 30, ground + 20 - q.shape[0])
        im = Image.fromarray(c).convert("RGB")
        d = ImageDraw.Draw(im)
        d.text((16, 12), "Maatje", font=font, fill=0)
        d.line((16, 57, 464, 57), fill=0, width=2)
        for i, icon in enumerate(["bowl_s", "ball_s", "moon_s"]):
            x = 16 + i * 154
            ic = sprites[f"icon_{icon}"]
            tmp = np.array(im.convert("L"))
            blit(tmp, ic, x, 72)
            im = Image.fromarray(tmp).convert("RGB")
            d = ImageDraw.Draw(im)
            d.rounded_rectangle((x + 42, 78, x + 140, 100), 8, outline=0, width=2)
            d.rectangle((x + 46, 82, x + 110, 96), fill=0)
        d.rounded_rectangle((24, 128, 456, 190), 18, fill=255, outline=0, width=3)
        d.text((60, 145), "Hoi! Ik heb honger.", font=small, fill=0)
        labels = [("bowl", "Eten"), ("ball", "Spelen"), ("chat", "Kletsen"), ("moon", "Slapen")]
        tmp = np.array(im.convert("L"))
        for i, (icon, text) in enumerate(labels):
            x = 16 + (i % 2) * 230
            y = 572 + (i // 2) * 112
            ic = sprites[f"icon_{icon}"]
            blit(tmp, ic, x + 30, y + 50 - ic.shape[0] // 2)
        im = Image.fromarray(tmp).convert("RGB")
        d = ImageDraw.Draw(im)
        for i, (icon, text) in enumerate(labels):
            x = 16 + (i % 2) * 230
            y = 572 + (i // 2) * 112
            d.rounded_rectangle((x, y, x + 218, y + 100), 16, outline=0, width=3)
            d.text((x + 110, y + 36), text, font=font, fill=0)
        im.save(out / f"room_{stage}.png")
    for stage in STAGES + ["egg"]:
        c = np.full((800, 480), 255, np.uint8)
        blit(c, sprites["night"], 0, 0)
        if stage == "egg":
            p = sprites["egg0"]
        else:
            p = sprites[f"{stage}_asleep"]
        blit(c, p, 240 - p.shape[1] // 2, 520 - p.shape[0])
        im = Image.fromarray(c).convert("RGB")
        d = ImageDraw.Draw(im)
        d.text((120, 640), "Ssst... Maatje slaapt.", font=font, fill=0)
        im.save(out / f"night_{stage}.png")
    sheet = Image.new("RGB", (1000, 1200), "white")
    x = y = 0
    rowh = 0
    for name, states in sprites.items():
        if name in ("room", "night"):
            continue
        im = to_image(states)
        if x + im.width > 1000:
            x, y, rowh = 0, y + rowh + 4, 0
        sheet.paste(im, (x, y))
        x += im.width + 4
        rowh = max(rowh, im.height)
    sheet.save(out / "sheet.png")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mockup", type=pathlib.Path)
    args = ap.parse_args()
    sprites = build()
    total = write_cpp(sprites)
    print(f"{len(sprites)} sprites, {total} bytes of run-length data")
    if args.mockup:
        mockups(sprites, args.mockup)


if __name__ == "__main__":
    main()
