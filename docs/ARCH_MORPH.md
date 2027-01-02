### Morph vertices (FREEHAND rig)

A FREEHAND stick can carry a **rig** of "morph vertices": posing it deforms the stick's pixels (linear blend
skinning). Any number of independent rigs (trees) per stick. Needs the FREEHAND layers (`ARCH_FREEHAND_LAYERS.md`);
the tools are modal like the vector tools (`ARCH_VECTOR.md`). The panel is the freehand draw panel.

### Data: the rig is a value

`MorphVertex` (`morphrig.h`, pure data like `vectorshape.h`): `rest` (`QPointF`), `pos` (`QPointF`; `pos == rest`
means unposed), `parent` (`qint32` INDEX into the same list, -1 = root), `weight` (`double` 0..1, a strength
multiplier), `size` (`double`, influence radius). `StickData::morph_vertices` is a `QList<MorphVertex>`: value
semantics, so `Clone()`, undo snapshots, variations and the clipboard just copy it. **`CopyFrom()` is hand-written
and must copy it (one line).** `MorphVertex::operator==` compares field by field and **the skin cache compares rigs
by value through it: a field added to `MorphVertex` must be added there**, or a posed layer keeps a stale image.

**Invariant: `parent` < own index.** Adding always appends after the parent; removal keeps the order. Every tree
walk is therefore ONE forward pass (`MorphSubtree()`). **Remove only through `RemoveMorphSubtree()`** (drops the
subtree, remaps the higher indices).

**Coordinates are freehand GRID pixels**, the space every layer lives in (`ARCH_FREEHAND_LAYERS.md`), so the rig
follows the stick's move, turn, scale and Stick Transform with no code. **Only two places re-grid pixels and must
remap the rig; never add a third:**
- `StickData::CroppedFreehand()`, THE crop rule: shifts `rest`/`pos` by `-used.topLeft()`
  (`FreehandCrop::morph_vertices`). Used by `ExitDrawMode()`, the file writer and the library add.
- `MyView::EnterDrawMode()`: maps `rest`/`pos` through the layers' bake transform without a layer's origin, and
  scales `size` by `sqrt(|det|)`.

Free functions (`morphrig.h/.cpp`):
- `CoreFalloff(u, core)` (inline): the `(1 - t^2)^2` falloff with a full-weight core. Shared with the vector
  magnet and smudge (`MyView::MoveCurrentShapeNodes()`, `ARCH_VECTOR.md`).
- `SampleBilinear()`: moved here from a `myview.cpp` static; the freehand magnet warp still uses it.
- `MorphSubtree()`, `MorphPosed()`, `MoveMorphVertex(rig, i, target, free, rest)`, `RemoveMorphSubtree()`,
  `MorphBoneTransform()`, `MorphBounds()`, `MorphRigsCompatible()`, `RepairMorphRig()`.
- `DeformImage(image, origin, rig, &out_origin, MorphSkin *skin = nullptr, MorphBinding binding = MorphBinding::Circles)`.
- `MorphSegmentTransform()`, `BonesInfluences()`, `MorphBonesReach()` (see "Binding (per stick)").

### Posing: the chain rule

Same as a stick (`StickGraphicsItem::Rotate()`/`Manipulate()`):
- A dragged vertex turns about its parent at FIXED length (`QLineF::setAngle`); its subtree translates by the same
  delta (children keep their angle).
- A root translates its whole tree (like a master's origin), never another rig.
- Ctrl = free move of that vertex alone. A zero-length bone translates.
- `rest == true` (Edit tool) moves `rest` and applies the same deltas to `pos` (exact on an unposed frame).

Bone transform: `T_i(x) = pos_i + R(theta_i) (x - rest_i)`, `theta_i = angle(pos_i - pos_parent) -
angle(rest_i - rest_parent)` in y-down `atan2` terms; a root or zero-length bone has `theta = 0`.

### Skin: `DeformImage()`

Forward linear blend skinning in rest space: `x -> x + sum w_i (T_i(x) - x) / max(sum w, 1)`, with
`w_i = weight_i * CoreFalloff(|x - rest_i| / size_i, 0)`. **Weight is a strength, not a share**: below a total of 1
nothing is normalized, so pixels at the rim of an influence stretch, by design.

The image is cut into a mesh of 8 px cells (`MORPH_MESH_STEP`):
- A cell no posed vertex reaches is copied row by row (`memcpy`). Transparent cells are skipped.
- A reached cell is two textured triangles, rasterized by scanline with `SampleBilinear()`, drawn AFTER all the
  copies, so a swung limb is drawn over the body.
- Moved cells are drawn as single triangles in this order: the turned-over ones first (orientation flipped relative
  to the source cell: the back face of a fold), then the rest by increasing displacement (key = squared length of
  the sum of the cell's 4 corner shifts). Why: with the `(1 - u^2)^2` falloff (max slope about 1.54 / size) the mesh
  folds once weight x travel passes about 0.65 x size; the pixels ahead of the moved vertex are squeezed until
  cells turn over. Measured on an 8 px mesh, size 40: 0 of 196 moved triangles turned at 0.44 x size, 13 at 0.87 x,
  20 at 1.0 x, 50 at 2.5 x. In mesh order the overlapping layers took turns cell by cell (a jagged fringe) and,
  moving right or down from 1.2 x size, the vertex's own pixels were hidden under the fold. Now they stay on top in
  all four directions up to 1.75 x size. At 2.5 x size the 8 px mesh cannot follow the map right next to the vertex
  (resolution limit, not order).
- **Squeezed triangles are supersampled** (`RasterTriangle()`). The affine output -> source map of a triangle gives
  how many source pixels one output step crosses along x and along y (the lengths of its two columns). `nx`, `ny` =
  that length rounded, clamped to 1..8 (`MAX_SAMPLES`, local). Up to about 1.5x squeeze (what bilinear handles) both
  are 1: one bilinear sample per pixel, output unchanged. A squeezed triangle averages an `nx` x `ny` grid of
  bilinear samples spread over the output pixel, about one per source pixel (premultiplied, so a plain mean). Why: in
  a fold, and just before one, the pixels ahead of a moved vertex are squeezed 3-12x; one sample picked a single
  stroke out of several and the band was jagged noise. Measured on 4 px black/white columns, vertex moved 0.6 x its
  size: the three most squeezed pixels of its row went from 255, 255, 240 (pure white) to 213, 115, 145. Past 8x per
  side it still aliases a little (`ponytail:`).
- **Fully transparent samples are not written.** (An earlier bug: transparent samples of later cells erased
  pixels an earlier cell had moved there.)
- **The moved triangles are drawn in threaded row bands.** The still cells are copied first, on one thread. Then
  the output rows are split into up to 8 bands (`std::thread::hardware_concurrency()`, at least about 32 rows per
  band), run on `std::async`. Bands are used only from 512 moved triangles; below that it is one band. Each band draws
  EVERY triangle in the same sorted order, clipped to its rows, so the result is identical to one pass.
  `RasterTriangle()` takes the raw pixel pointer and stride (`out_bits`, `stride`), the size and a row band
  (`band_first`, `band_last`): it writes only its band's rows and never calls into the `QImage` (`scanLine()`
  detaches). `out.bits()` is taken once, before the threads start.
- Returns the input unchanged (no copy) when nothing painted moves; refuses outputs over 8192 px a side
  (`MORPH_MAX_SIDE`, drawn undeformed).
- It is a FORWARD map: pixels leave holes where they came from.

`MorphSkin` (`morphrig.h`) is the pose-independent part kept across a drag: the source `cacheKey()`, the
premultiplied source (shared when it already was), the per-cell "filled" flags, the weights' key (`setup`: the
binding first, then per vertex rest x/y, weight, size and parent, plus the origin) and per-node sparse influence
lists. `DeformImage()` rebuilds whatever no longer matches, so a stale skin only costs memory. The key lists the
parent because Bones weights read the bone (parent -> vertex).

### Binding (per stick)

`enum class MorphBinding { Circles, Bones }` (`morphrig.h`). Circles = everything above (each vertex pulls the pixels
inside its circle, the rest stay put; folds past about 0.65 x size). Bones = every pixel follows its nearest bones.
Mesh, still/moved cells, fold draw order and squeeze supersampling are shared: `DeformImage()` only swaps the
influence lists and the per-vertex transform.

**Weights** (`BonesInfluences()`, called by `PrepareSkin()`): `w_i = weight_i / (1e-4 + (d_i / size_i)^4)`, `d_i` =
distance to the REST bone segment parent -> i (for a root: to its point). Behind the parent's joint the distance
also counts the depth behind it: `d = SegmentDistance + max(0, -((x - a) . (b - a)) / |b - a|)`, `a` = parent rest,
`b` = vertex rest. Why: pixels behind a root are equally far from the root and from its first bone, so without this
they followed the bone halfway; now a root that does not move keeps the pixels behind it still. Continuous at the
joint (no tear). Vertices with weight 0 or size 0 are skipped. Normalized to sum 1; shares under 0.2 % (`MIN_SHARE`) are dropped and the rest renormalized, so the far nodes of a
moved bone stay put and keep the still-cell `memcpy` fast path. Nothing is left unbound: a vertex that does not move
pins the pixels near it (a lone root = a pin; a plain click with the Add tool makes one).

**Transform**: `MorphSegmentTransform(rig, i)` maps the rest bone (parent -> i) onto the posed one, turned AND
stretched along its length (the distance across the bone is kept). Both ends land exactly, so bones meeting at a
joint agree there. A root or a zero-length rest bone translates by its vertex's move. Equal to `MorphBoneTransform()`
when the bone kept its length (every chain-rule pose). Circles keeps `MorphBoneTransform()`.

**Keys**: `MorphSkin::setup` starts with the binding; `StickGraphicsItem::MorphLayerCache` has a `binding` field
compared in `CachedMorphedLayer()`. A binding change therefore re-skins.

**Field**: `StickData::morph_binding` (`MorphBinding`, default Circles) belongs to each FREEHAND stick, so two sticks
can use different methods. `CopyFrom()` copies it (one line), so clones, undo snapshots, variations, the clipboard
and the library carry it. Inbetweens keep the base frame's binding (the target is its clone). Read by
`PaintFreehandLayers()`'s skin (`MorphLayerCache::binding`), the onion ghost, `ConstructBr()` (`MorphBonesReach`) and
the overlay's capsules, all through `data->morph_binding`. There is no app-wide setting, no config.json key and no
Settings dialog entry.

**Saved** in the FREEHAND layer trailer, format `FREEHAND_LAYERS_MORPH_BINDING` = 4 (see "Serialization"). Formats 1-3
load as Circles; an unknown value loads as Circles.

**Panel**: the draw panel's second option row `drawMorphBindingOptions` (under the Weight/Size row) has the label
"Weights" and the radio buttons `drawMorphCirclesRadio` ("Circles") and `drawMorphBonesRadio` ("Bones"), with
tooltips. It is shown while a morph tool is active on a freehand stick and shows THAT stick's binding. It is refreshed
on `VectorToolChanged`, `MorphVerticesChanged`, a stick selection (the freehand panel's `refresh_freehand_panel` hook
also calls it) and every undo-stack change (queued). A click calls `MyView::SetMorphBinding(binding)`: `StoreUndo()`
on `MorphStick()` (one undo step), then `MorphEdited()`. It returns false, with no undo step, when there is no morph
stick or the stick already has that binding.

**Overlay** (`PaintMorphOverlay()`): with Bones, each non-root vertex's outlines are capsules round its bone
(`QPainterPathStroker`, round caps, width 2 x size, dashed at size x weight). Roots (and zero-length bones) keep
circles.

**Bounding rect**: with Bones `ConstructBr()` also covers `MorphBonesReach(rig, grid)` = the grid rect through every
vertex's `MorphSegmentTransform()` (every skinned pixel is a blend of those). `MorphBounds()` now also covers each
bone's capsule at the parent's end (parent rest/pos +- the child's size).

### Rendering (`stick.h/.cpp`)

`StickGraphicsItem::FreehandGridToScene()` is **the one grid -> scene map**: grid -> painted size, centred,
`img_offset`, `img_angle_offset`, `StickLocalFrame()`. `PaintFreehandLayers()` draws through it, and so do the
skin, the overlay, `ConstructBr()` and the tools. Do not rebuild that chain elsewhere.

**Skinned layers are painted only by `PaintFreehandLayers()`**: when the stick is posed, is not the draw target
and the view is not the rest view, each visible layer goes through
`CachedMorphedLayer(i, CachedFreehandLayer(i), origin)` (masks first, then the skin). The per-view `morph_cache`
(`QHash<int, MorphLayerCache>`: the image, its grid origin, the source `cacheKey()` + origin, the rig BY VALUE and
the `MorphSkin`) is pruned by `DropCacheEntriesFrom()`, cleared when nothing is posed and in `itemChange()` when
the view leaves its scene.

Exports, icons and thumbnails render clones through `paint()`, so they are deformed with no extra code. The onion
ghost of a posed FREEHAND is the composite skinned, then greyed (`GreyKeepingAlpha()`, extracted from
`OnionGreyImg()`).

**Rest view** = GUI thread AND `vector_tool` is `VT_MORPH_ADD` or `VT_MORPH_EDIT` AND `MorphStick() == data`: the
drawing is shown unbent while the rig is being built.

**Overlay** `PaintMorphOverlay()`, only while a morph tool is on this stick (`MorphOverlayShown()`: live, GUI
thread, not onion): 1 px cosmetic bone lines, two 1 px cosmetic circles per vertex (outer = `size`, inner dashed =
`size * weight`), in grid space; vertex squares through `PaintAnchorSquare()` (now shared with
`PaintVertexSquares()` and `PaintVectorOverlay()`): red, root green like a master origin, selected orange. Painted
by `TopShapeLayer()` else the own item, like the vector overlay.

`ConstructBr()` for FREEHAND unions the mapped rig discs (`rest` and `pos` +- `size`) and the points plus the
handle margin: skinned pixels never leave grid + discs, so the bounding rect needs no more.

### Tools (`myview.h/.cpp`)

`VT_MORPH_ADD`, `VT_MORPH_MOVE`, `VT_MORPH_EDIT` are appended to `MyView::VectorTool`; `IsMorphTool()`. They
reuse the vector tools' modal plumbing: `VectorMousePress/Move/Release/KeyPress` dispatch to
`MorphMousePress/Move/Release` first; Esc/Enter, `SetTool()`, `ExitDrawMode()`, layer reorder and file ops end
them; `VectorToolChanged`, `vec_gesture` (`VG_MORPH`), `vec_press_pos`, `vec_needs_undo` with the drag threshold and
the deferred `StoreUndo()`, `PolyPickRadius()`.

**No `StickData*` is stored.** `VectorStick()`'s derivation was factored into `CurrentToolStick(type)`;
`MorphStick()` is the FREEHAND twin, re-derived on every use. The selection is an INDEX on the view
(`StickGraphicsItem::morph_selected`, like `selected_vector_nodes`), re-checked against the rig on every event.
`Animation::SwitchVectorStick()` clears it and repaints both views on a stick change.

- **Add**: a click on a vertex picks it (a drag moves its `rest`, like Edit). On empty canvas a plain click adds a
  NEW ROOT (a separate rig); Ctrl+click adds a vertex as a child of the selected one (with nothing selected it also
  makes a root). `rest` = the click on the grid, `pos` =
  `MorphBoneTransform(parent).map(rest)`, so on a posed frame the new vertex rides its parent. `weight`/`size` =
  the panel values. One `StoreUndo()` per vertex.
- **Move**: a click picks (on `pos`); a drag is `MoveMorphVertex(free = Ctrl, rest = false)`.
- **Edit**: as Move, on `rest`, with `rest = true`.
- **Delete** key: `DeleteSelectedMorphVertex()` (subtree, one undo step). Nothing selected: as vector (exit the
  tool, the key goes on).
- `SetMorphVertexParams(weight, size)`: the first change after a selection or a press takes one undo step, the
  spin steps join it (`morph_params_undo_taken`). **It re-reads the vertex AFTER `StoreUndo()`**: the snapshot
  shares the `QList`, so a reference taken before would write into the snapshot.
- `SelectMorphVertex()`. `MorphEdited()` = the shared `StickEdited()` tail (also used by `VectorEdited()`) plus the
  signal `MorphVerticesChanged()`.
- `SetVectorTool()` validates with the stick the tool needs, and refreshes the morph stick's view on enter and
  leave (rest view, overlay).
- `EnterDrawMode()` calls `ExitVectorMode()` first: draw mode paints the REST drawing.
- A REAL frame change KEEPS a morph tool (posing frame after frame); the vector tools still exit.

### Panel (`widget.cpp`, draw panel)

Buttons `drawMorphAddBtn`, `drawMorphMoveBtn`, `drawMorphEditBtn` (last in the freehand palette next to the Draw Tools group,
`ARCH_STYLE_PAINT.md`; the option rows are in the draw panel), created last so samctl `Class[i]`
addresses do not shift (`AddToolButton()` was split out of `AddToolWithOptions()`). Ids `MORPH_TOOL_ID (100) +
VT_MORPH_*` in the draw tool group; a morph click ends draw mode, then `SetVectorTool()`. One option row
`drawMorphAddOptions` with `drawMorphWeight` (0..100 %) and `drawMorphSize` (1..2000 px), shown while any morph tool
is active; it echoes the selected vertex on `MorphVerticesChanged` and `VectorToolChanged`, and its edits call
`SetMorphVertexParams()`. A second row `drawMorphBindingOptions` (label "Weights", `drawMorphCirclesRadio` /
`drawMorphBonesRadio`) picks the stick's binding through `SetMorphBinding()` (see "Binding (per stick)"). Icons: add `resources/36_pin_add_00001.png`, move `36_pin_displace_00001.png`, edit
`36_pin_transform_00001.png`.

### Serialization

FREEHAND trailer format `FREEHAND_LAYERS_MORPH` = 3 (the rig), then `FREEHAND_LAYERS_MORPH_BINDING` = 4
(`FREEHAND_LAYERS_VERSION` is now 4). **No `StickData::CURRENT_VERSION` bump.** After the depth switch: `qint32`
count, per vertex `double` rest x, y, pos x, y, `qint32` parent, `double` weight, size; then, from format 4, a `qint32`
`morph_binding` after the rig. Formats 1-2 load with no rig; formats 1-3 load as Circles; an unknown binding value
loads as Circles; newer than 4 is refused through `RejectNewerVersion()`. The count is capped at 100000 and a
truncated stream stops. `RepairMorphRig()` runs after the read: a `parent` >= its own index or < -1 becomes a root,
`weight` is clamped 0..1, `size` >= 0.

A v13+ FREEHAND is written cropped, rig and binding included (`crop.morph_vertices`). Covers `.sam`, `.samlib`,
`.stck`, undo and the clipboard.

`ConvertStick()` clears the rig. `InterpolateStickData()`: identical trees (same count and parents,
`MorphRigsCompatible()`) blend `rest`/`pos` with `MixPoint` and `weight`/`size` with `Mix`; otherwise the base
frame's rig stays.

### Tests

`tests/tst_characterization.cpp`: `MorphRigChainRules`, `MorphDeformMovesPixels`, `MorphRigRoundTrip` (the rig and the binding stream and copy, Bones on the
source; a format-3 trailer, rig and no binding, loads its rig as Circles; the format-2 check drops 8 bytes, rig count
+ binding),
`MorphToolsViaRealMouseEvents`, `MorphRigMemorySafety` (copy paths equal and independent; a vertex, figure or frame
deleted and an undo mid-gesture with a tool on, then events, keys and paints; the scene item count and the skin cache
back to baseline), `MorphBonesBinding` (segment transform = bone transform on a chain pose, both ends land on a
stretched bone; a lone vertex moved 1.5 x its size carries the whole image pixel for pixel; a block outside the turned
bone's circle turns with it under Bones and stays under Circles; two bars in one frame with the same pose, one
per binding, skin differently; `SetMorphBinding()` is one undo step (a second call with the same value takes none),
re-skins, and undo puts Circles back; the lone-vertex check uses a 512 x 512 image, about 8000 moved triangles, so it runs the threaded bands: a
gap or a doubled row between bands breaks its pixel-for-pixel copy), `BenchMorphDrag` (prints a second BENCH line for
Bones), `MemBenchMorph`. The suite passed twice in a row (224/224). `MorphDeformMovesPixels` also checks the fold order (its last block: the vertex's
own pixels stay on top moving in all four directions up to 1.75 x size). Counterproof done for that check: it
fails with the old mesh order, moving right or down, at 1.2 and 1.75 x size. It also checks the squeeze averaging
(stripes: pixels 95-97 of the vertex row must be mixed, red in 30..235); counterproof done: the old single-sample
code gives 255, 255, 240 there and fails. No counterproof for the other slots. No ASan run
(MinGW has none; the WSL Ubuntu has no Qt kit).

Memory safety instead: the whole suite was run on the Debug test build under gdb. The Windows debug heap traps a
write to freed memory ("HEAP: Free Heap block ... modified ... after it was freed") at the next allocation. Final
state: 223/223 pass, no trap; the release suite passes 223/223 in 4 consecutive runs.

That run found four memory bugs in OLDER test slots, all fixed in `tests/tst_characterization.cpp` (no app code
changed). The morph slots only exposed them by allocating differently.
- `DeletingChainMemberClearsWholeChain` read the grandchild after `DeleteStick()` freed it, and left the freed sticks
  in `Frame::total_sticks`.
- `WeldTargetIntoNodeBecomesTarget` and `WeldStartAndTargetDissolvesChain` left the sticks freed by `Weld()` in
  `total_sticks`. In all three slots the next `StoreUndo()`'s `UpdateFrameOrder()` wrote `order` into freed memory.
- `ViewDestructorHandlesImageStickWithoutCrash` built a throwaway `MyView`. Its constructor replaces the global
  `stick_library_buffer` and its destructor frees it, so the suite's view kept a dangling library buffer (a later
  `AddStickFigureToLibrary()` crashed in release).

### Performance

`BenchMorphDrag`: 3 layers on a 1920x1080 grid, each about a third painted, a 10-vertex chain, 100 pose steps.

| Case | Skin | Render |
|------|------|--------|
| Naive (every node x every vertex, full-bbox barycentric raster of every cell) | 174.8 ms/step | 175.7 ms/step |
| Now (skin cache, identity cells `memcpy`, empty cells skipped, untouched layers unchanged, scanline raster) | 10.0-10.5 ms/step | 10.6-11.1 ms/step |
| Now + squeeze supersampling (single run) | 11.69 ms/step | 12.30 ms/step |
| Circles, before bands | 11.73 ms/step | 12.34 ms/step |
| Bones, before bands (single run) | 29.04 ms/step | - |
| Circles, after bands (two runs) | 6.30-6.35 ms/step | 6.84-6.89 ms/step |
| Bones, after bands (two runs) | 10.57-10.91 ms/step | - |

Bones before bands: the triangle drawing was the cost (node blending about 0.8 ms per 1920x1080 layer).

The cache holds 5.3 MB in 3 entries. `MemBenchMorph` (200 pose steps + 20 undos): process growth within +-0.4 MB. ponytail:
a half-resolution skin during a drag was planned only for more than 16 ms/step; not done. Band-parallel
rasterization is done (see Skin).

### Limits

ponytail unless noted:
- Rig edits are per frame (like sticks): no "apply rest pose to all frames".
- Layer thumbnails (`FreehandLayerIcon`), `FlipFreehandLayers()` and the `.stk`/`.nodes` exporters ignore the rig.
- Inbetweens blend only identical trees and assume the same grid in both frames.
- A fold shows a hard crease (the fold itself). The squeezed band ahead of the vertex is averaged by the
  supersampling and only still aliases past 8x squeeze per side.
  The fold starts when weight x travel passes about 0.65 x size; a bigger Size avoids it (Size at least about 1.6 x the
  distance the vertex travels, at weight 100 %).
- The Edit tool on a posed frame moves `pos` by the rest's deltas (exact only unposed).
- A posed source that is not premultiplied keeps a converted copy in the skin.
- Bones still folds where neighbouring bones pull apart (inside a sharply bent joint), not at circle edges.
- No `ShapeAt()`-like hit test on deformed pixels: vertices are picked by position only.
