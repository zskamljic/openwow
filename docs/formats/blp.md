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

## Mip levels

`levelCount()` is **derived from the offsets, not from the flag byte**. A level counts as present
when it has a non-zero size, an offset at or beyond 0x494, and enough bytes remaining in the file.
This is deliberate: the 0x0B flag is only a hint, and trusting it produced wrong level counts on
real files. `Interface\GLUES\CREDITS\Illidan7.blp` is a normal example: 256×256, flag 0x01, nine
levels down to 1×1.

Dimensions halve per level and clamp at 1, so an 8×4 texture has levels 8×4, 4×2, 2×1, 1×1.

Some shipped files record a too-small size for their last levels. `expectedLevelSize()` therefore
computes the size the encoding and dimensions imply, and `mipData()` uses that, clamped to what the
file actually holds.

## Encodings

`owtool blp scan '*.blp' --limit N` reports the combination histogram over real files. What the
3.3.5a client ships:

- **Palettised (encoding 1)** — one index byte per pixel, then the alpha plane. Alpha depths 0, 1
  (one bit per pixel, LSB first), 4 (one nibble, low nibble first) and 8 (one byte) all occur.
  Palette entries are BGRX; `decodeMip` swizzles them to RGBA.
- **DXT (encoding 2)** — pixel format 0 = BC1, 1 = BC2, 7 = BC3. BC1 is common for UI and terrain;
  BC2/BC3 carry real alpha.
- **BGRA (encodings 3 and 4)** — straight 32-bit BGRA pixels, used by `Tileset\Terrain Cube Maps\`.
- **JPEG (encoding 0)** — the 3.3.5a archives contain none, so `decodeMip` reports
  `UnsupportedEncoding` rather than pretending to decode it.

## The DXT gotchas

Blizzard's BLP block layout is **not** the textbook S3TC layout, and getting it wrong produces
noise rather than an error. Everything below was verified pixel-for-pixel against Pillow's
independent BLP decoder over the client credits textures (see "Verifying a decode").

1. **The alpha half comes first.** In a 16-byte BC2/BC3 block, bytes 0-7 are alpha and bytes 8-15
   are colour - the reverse of the standard D3D block layout. BC1 blocks are 8 bytes and are all
   colour. Swapping the halves still yields plausible-looking colours, because they are the alpha
   bytes reinterpreted, but the image is noise.
2. **Index bit order is not uniform.** The BC1/2/3 *colour* indices (colour half bytes 4-7) are
   least-significant-first: pixel 0 takes the lowest two bits. The BC2 alpha nibbles and the
   BC3/BC4/BC5 alpha indices are **also** least-significant-first, with the BC2 nibble pair read
   low nibble first. Several published descriptions claim the alpha is most-significant-first;
   that is wrong for these files, and the mistake is silent because the image still decodes.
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

## GPU path

The container is zero-copy: `mipData()` returns a `std::span` over the original file bytes, and the
DXT levels stay compressed so they can go to the GPU as BC1/BC2/BC3 images without a decode step.
The block decoders in `src/formats/src/dxt.cpp` exist for the CPU path (tools, tests, and software
mip generation), not for texture upload.