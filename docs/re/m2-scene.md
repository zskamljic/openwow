# M2 scene: the order models' batches are drawn in

How the client's `CM2Scene` (M2Scene.cpp) collects and orders the batches of every model it draws, and what
`ow::world::M2Renderer` (src/world/src/m2.cpp) does of it. Found for T-0298 (2026-11-13).

## Prepare: one element per batch

`CM2Scene` prepare (`0x00821A20`, called by `CWorldScene_Cull`, `CSimpleModel_Render` `0x0095FC30` and the other
scene owners) walks the scene's models and adds one **element** (0x44 bytes, array at scene `+0x3C`, count `+0x38`)
per skin batch, plus elements for particle emitters and ribbons (`0x00821930`):

| Offset | Field |
|---|---|
| +0x00 | type: 0 batch, 1 batch with a projected texture (M2Batch flag 4), 2 a batch of the special list, 3/4 particles, ribbons |
| +0x04 | the CM2Model |
| +0x08 | flags: 1 depth-only duplicate, 2 a plane split, 4 an alternative skin |
| +0x0C | alpha: model alpha (`+0x19C`) x colour alpha x transparency weight |
| +0x10 | sort key A |
| +0x14 | sort key B |
| +0x18 | batch index |
| +0x24 | M2Batch priorityPlane (signed byte) |
| +0x28 | the M2Batch (0x18 bytes) |
| +0x2C | the skin section (0x30 bytes) |

A batch is **blended** when the blend mode of its material's first layer (`materialIndex - materialLayer`) is over
1, or its alpha is under 0.99999 (`0x00A45528` = `0x3F7FFF58`). Opaque elements go to the list at scene `+0x58`
(sorted by `0x0081EEA0`: type, then render state), type 2 to `+0x48` (`0x0081EA90`), blended ones to `+0x68` and
`+0x78` (the two sides of a plane the model's `+0x2A8` object holds, flags 0x20/0x40).

The list only follows the first layer: each element still draws with its own layer's material. The batch draw
`0x008203B0` takes the material at the batch's `materialIndex` (M2Batch `+0xA`, models' material table `+0x74`)
and `0x0081FE90` sets the blend state from its blend mode (`+0x2`). So a blended layer over an opaque base layer
(ui_human.m2 batch 22: layer 1, blend 2 over blend 0) sits in the opaque list and is drawn alpha blended; drawn
opaque it covers the Human character screen's curb in black.

### The keys of a blended batch

- Centre: the skin section's sortCenter (`+0x20`) through the matrix of its centerBoneIndex (`+0x12`), from the
  model's bone matrices in view space (model `+0x98`). B = its squared length.
- Batch flag 1: the centre moves towards the camera by sortRadius (`+0x2C`) times the length of the bone matrix's
  first row; flag 2 away from it. With either, B is negated when the moved centre is behind the camera. Flag 1 is
  tested first.
- M2 global flag 0x10 (`header +0x10`): B is the plain squared length, and A is the model's distance.
- Otherwise A = B, except in the depth-prepass case below.
- The model's distance (`+0x88`, written by `0x0082E140`) is the squared length of the model's origin in view
  space; an attached model takes its parent's (unless the parent's `+0x4` has bit 1).
- An opaque batch has A = B = the model's distance.

### The order: `0x0081EF30`

1. A, larger first (back to front).
2. Element flag 1 first.
3. priorityPlane, smaller first.
4. B, larger first.
5. With gx flag `0x00AF5898 & 0x4000`: texture keys (only group equal draws).
6. Model pointer.
7. Type, then materialLayer (batch `+0xC`), smaller first; then `0x0081EEA0` (state).

The sort itself is `0x0083DCF0` (comparator, index array, count, context), the same one the ray queries use.

### The depth prepass of a translucent model

When the scene's options (`*(scene +0x4)`, the global `0x00D3FCF0`) have bit 0 at `+0x4`, the model's `+0x10`
has 0x40 and the model's `+0x4` lacks bit 0, a blended batch whose own material (`materialIndex`) writes depth
(render flag 0x10 clear) and has no projected texture takes A = the model's distance, and a copy of it is added
with B = FLT_MAX (`0x009EA8FC`) and element flag 1. `CM2Scene_SetBatchState` `0x0081FE90` draws a flag 1 element
with colour writes off (render state 0x10 = 0) and blend state "alpha key" for blend mode 1, opaque otherwise:
the model's front surface goes into the depth buffer first, then its batches are blended over it, so a
translucent model shows one layer (no far arm or back through the body). Found for T-0468 (the glue ghost).

- **The option bit** is `M2UseZFill` (default 1): `M2_RegisterOptionCVars` `0x00402760` returns bit 0 for it.
- **The model's 0x40** is set by the CM2Model constructor `0x0082BE60` (`+0x10 = 0x340` in its low bits), so every
  model has it. A map entity (ADT and WMO doodads through `0x0077FD60`/`0x0077FDD0`, game objects through
  `0x00783500`) loses it in `CMapEntity_ModelBounds` `0x007BDB10` when the longest side of its world box (the
  header box at `+0xA0` through the placement) is under 15 yards (size classes 1, 4, 15, 100 at `0x00ADF378`),
  unless `objectFadeZFill` (default 0) set `0x00CD774C` 0x8000. Units keep it.
- **Live check** (hook `OWPEEK`, glue character screen, Owtwo as a ghost): the character's model (character
  `+0x188` -> `+0x38`) has `+0x4` = 0, `+0x10` = `0x004283C3`, alpha `+0x178` = `+0x19C` = 0.5; the glue scene's
  options pointer is `0x00D3FCF0`, whose `+0x4` is `0xE4AF`.

Colour elements take depth write, depth test and culling from the material flags (0x10, 0x8, 0x4) in
`0x0081FE90`, blended or not.

## Draw

`0x00823CB0` (pass): pass 0 draws the opaque list and then the type 2 list, pass 1 the `+0x68` list, pass 2 the
`+0x78` list, each through `0x00823130`, which dispatches on the element type (0: `0x008203B0`).
`CSimpleModel_Render` draws passes 0 and 1.

## Ours

`M2Renderer::prepare` collects every visible instance's blended batches (`collectBlended`) with keys A and B and
sorts them with `detail::drawsBefore` (steps 1, 3, 4, 6 with the visit order for the pointer, 7 without the type);
`drawBlended` draws them in that order, switching between the alpha and additive pipelines. The depth prepass
(T-0468): `Instance::zfill` (true, false for a doodad under 15 yards: `detail::keepsZFill`) adds the depth-only
copies (`BlendedKey::depthOnly`, sorted right after A) drawn with a depth-only pipeline. A game object
(`CharacterLook::mapEntity`) takes the doodads' size rule on each placement (T-0489). Every M2 draw, opaque or
blended, sets culling, depth test and depth write from its material's flags 0x4/0x8/0x10 as dynamic state
(T-0489; Goldshire at a matched camera: tree canopies closer to the original than with no culling). Not done:
particles and ribbons sorted in the same list (ours draw after all batches), the plane split.
