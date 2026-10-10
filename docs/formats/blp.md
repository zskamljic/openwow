# BLP — Blizzard Picture

BLP is the texture container the 3.3.5a client (build 12340) ships. This note records what we
verified against the actual files in `Data/`, not just what the public documentation says.

Source module: `src/formats` (`ow::formats`). Reference for the layout: wowdev.wiki/BLP, read but
not copied; every claim below was checked against client files with `owtool blp scan`.

## Header

`BLPFile::parse()` accepts only `BLP2` (the WoW version; `BLP0`/`BLP1` are Warcraft III and do not
occur here). The file starts with a 0x94-byte header followed by a 1024-byte region that is either
the colour palette or a shared JPEG header, so the first level's data starts at **0x494**.

| Offset | Size | Field |
|---|---|---|
| 0x00 | 4 | magic `BLP2` |
| 0x04 | 4 | version, always 1 |
| 0x08 | 1 | colour encoding (0 JPEG, 1 palettised, 2 DXT, 3 BGRA, 4 BGRA duplicate) |
| 0x09 | 1 | alpha bit depth (0, 1, 4, 8) |
| 0x0A | 1 | pixel format; for encoding 2 this selects BC1/BC2/BC3 |
| 0x0B | 1 | mipmap level flags |
| 0x0C | 4 | width |
| 0x10 | 4 | height |
| 0x14 | 64 | 16 mip offsets, absolute from the start of the file |
| 0x54 | 64 | 16 mip sizes |
| 0x94 | 1024 | palette (256 × BGRX) or JPEG header |

## What the 3.3.5a client actually ships

`owtool blp scan '*.blp'` over all **111 072** textures takes about 110 s in a release build and
decodes every level 0. On a stock enUS install:

| Encoding | Pixel format | Files (approx.) |
|---|---|---|
| palettised | unspecified | ~41 000 |
| DXT | BC1 (DXT1) | ~68 000 |
| DXT | BC3 (DXT3) | a few hundred |
| DXT | BC5 (DXT5) | ~2 000 |
| BGRA | unspecified | 2 |
| JPEG | - | **none** |

Alpha depths 0, 1, 4 and 8 all occur in both the palettised and DXT branches. Because the client
ships no JPEG textures, `decodeMip` reports `UnsupportedEncoding` for encoding 0 rather than
guessing at a decode.

How each one is decoded:

- **Palettised** — one index byte per pixel, then the alpha plane. Alpha depths 0, 1 (one bit per
  pixel, LSB first), 4 (one nibble, low nibble first) and 8 (one byte) all occur. Palette entries
  are stored BGRX and are swizzled to RGBA on decode.
- **DXT** — pixel format 0 = BC1, 1 = BC2, 7 = BC3. See the gotchas below.
- **BGRA** — straight 32-bit BGRA pixels; byte order is flipped on decode.

Only two kinds of file fail to parse, and both are benign:

- **4241 zero-length files** under `Textures\Minimap\`, listed in the listfiles but with no data.
  They are placeholders for tiles the client generates. `parse` returns the distinct `Empty` error
  so they are not confused with a truncated header.
- **1 file with an invalid alpha depth**, `Textures\SunGlare.blp` (`alpha bits = 136`). It is not
  referenced by the renderer. Reported as `UnsupportedAlpha`.

Apart from those two, **every one of the 106 830 real textures parses and decodes.**

## Mip levels

`levelCount()` is **derived from the offsets, not from the flag byte**. A level counts as present
when it has a non-zero size, an offset at or beyond 0x494, and enough bytes remaining in the file.
This is deliberate: the 0x0B flag is only a hint and lies in several places (0x00 on the single-level
minimap tiles, 0x02 and 0x11 elsewhere). `Interface\GLUES\CREDITS\Illidan7.blp` is a normal
example: 256x256, flag 0x01, nine levels down to 1x1.

Dimensions halve per level and clamp at 1, so an 8x4 texture has levels 8x4, 4x2, 2x1, 1x1.

**1315 levels record a size that is too small** - never less than one DXT block. The world map
tiles do this for their last levels (`Interface\WORLDMAP\Westfall\TheDustPlains2.blp`, 32x256,
records 16 bytes for the 8x4 and 4x2 levels where 64 and 32 are needed). `expectedLevelSize()`
computes the size the encoding and dimensions imply, and `mipData()` uses that, clamped to what the
file actually holds, so these decode correctly anyway. This is the documented BLP quirk; the tests
cover it.

## The DXT gotchas

Blizzard's BLP block layout is **not** the textbook S3TC layout, and getting it wrong produces
noise rather than an error. Everything below was verified pixel-for-pixel against Pillow's
independent BLP decoder over the client credits textures (see "Verifying a decode").

1. **The alpha half comes first.** In a 16-byte BC2/BC3 block, bytes 0-7 are alpha and bytes 8-15
   are colour - the reverse of the standard D3D block layout. BC1 blocks are 8 bytes and are all
   colour. Swapping the halves still yields plausible-looking colours, because they are the alpha
   bytes reinterpreted, but the image is noise.
2. **Every index field is least-significant-first**, including alpha. The BC1/2/3 *colour* indices
   (colour half bytes 4-7) put pixel 0 in the lowest two bits; the BC2 alpha nibbles are read
   low-nibble-first; the BC3/BC4/BC5 alpha indices are read from the low end of the 48-bit field.
   Several published descriptions (and an earlier draft of AGENTS.md) claim the alpha is
   most-significant-first. That is wrong for these files, and the mistake is silent because the
   image still decodes — it just has scrambled alpha. Measured against Pillow over 20 DXT5
   textures (135 424 pixels): **LSB-first matches 100% of pixels, MSB-first only 71.9%**.
3. **BC2/BC3 always use the four-colour ramp.** The "colour 3 is transparent black" three-colour
   mode is BC1-only, selected when `c0 <= c1`. Because BC2/BC3 store alpha separately it does not
   apply to them even when the endpoints compare that way.
4. **Alpha interpolation divides by 7 or 5, not 6 or 4.** With `a0 > a1` there are six
   interpolated entries stepping over 7 intervals; with `a0 <= a1` there are four over 5, plus the
   explicit 0 and 255 at indices 6 and 7.
5. **5/6-bit channels expand by replicating the high bits**: `r8 = (r5 << 3) | (r5 >> 2)`,
   `g8 = (g6 << 2) | (g6 >> 4)`. This is what the D3D11 functional spec prescribes and what the
   GPUs do, so the CPU path matches what texture upload will eventually show. Pillow truncates
   instead (`r8 = r5 << 3`); that is a known Pillow deviation and makes its output differ from
   ours by up to 7 per channel. Ours is the correct one.

## Verifying a decode

The reliable check is to decode the same texture twice with independent decoders and compare. The
cross-check used here was Pillow, which ships its own BLP decoder:

```sh
export OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal
build/release/src/tools/owtool/owtool blp topng 'Interface\GLUES\CREDITS\Illidan7.blp' /tmp/ours.png
python3 -c "
from PIL import Image
import numpy as np
a = np.asarray(Image.open('/tmp/ours.png').convert('RGBA')).astype(int)
b = np.asarray(Image.open('illidan7.blp').convert('RGBA')).astype(int)
print('alpha exact:', np.array_equal(a[:,:,3], b[:,:,3]))
d = a[:,:,:3] - b[:,:,:3]
print('colour delta range:', d.min(), d.max())   # expect 0..7, the 565 expansion gap
"
```

Passing means: alpha identical everywhere, and colour within 0..7. That proves the block layout,
index order, colour ramp and alpha interpolation are all correct, and isolates the single
intentional difference (565 expansion). Every DXT texture in `Interface\GLUES\CREDITS` passes.

Note that `owtool` re-mounts all 16 archives on every invocation (about 5 s in a release build), so
use `blp scan <mask>` for anything that touches many files, or extract in bulk first.

### How this decoder got wrong twice, and what caught it

The first implementation used textbook S3TC (colour half first) and produced noise. Fixing it with a
hand-written Python reference decoder then pushed the alpha index order the *wrong* way, because that
reference was written from the same misremembering. Two rules came out of it:

- **Never use a reference you wrote yourself to settle a format question.** Use a second real
  implementation. Pillow's `PIL.BlpImagePlugin` is the one that finally settled it.
- **A wrong bit order still decodes**, so "it looks like an image" proves nothing. Compare pixels
  against the reference and let the numbers decide.
- Pillow is authoritative for *alpha* and for block layout, but not for *colour*: it truncates the
  5/6-bit expansion where the spec and the hardware replicate the high bits. Keep the two separate.

## GPU path

The container is zero-copy: `mipData()` returns a `std::span` over the original file bytes, and the
DXT levels stay compressed so they can go to the GPU as BC1/BC2/BC3 images without a decode step.
The block decoders in `src/formats/src/dxt.cpp` exist for the CPU path (tools, tests, and software
mip generation), not for texture upload.