### FREEHAND layers

A FREEHAND stick carries a stack of raster **layers**, with parity to the VECTOR stick's
shape-layer panel (see `ARCH_VECTOR.md`): visibility, name, reorder, copy/paste, flips, masks and
per-layer depth. Layers are edited only in draw mode; the `advanced_draw_tab` in `Widget`'s
constructor shows the panel.

### Data

`FreehandLayer` (`stickdata.h`) is a plain value type: `image`, `origin` (`QPoint`: where the image's
top-left sits on the stick's pixel grid), `name`, `visible`, `depth_offset`,
`mask` (INDEX into the same list, `NO_MASK` = -1), `mask_inverted`, `operator==` (compares the origin).
`StickData::freehand_layers` is a `QList<FreehandLayer>`, index 0 bottom, last on top. Value
semantics, so `Clone()`, undo snapshots and the clipboard just copy (`QImage` is copy-on-write).
`CopyFrom()` is hand-written and must copy the list (`FreehandLayersRoundTrip` pins it).

**One stick, one pixel grid; each layer covers only its own rectangle of it** (`origin` + image
size). Masks are pixel-wise on the grid, offset by the two origins. An empty layer is a NULL image and
costs nothing. `StickData::freehand_grid` (`QSize`) is the grid = the composite's size (it drives
`CalcImgSize()`). It is set by `EnsureFreehandLayers()`, `MyView::EnterDrawMode()` (the D x D session
canvas), `CropFreehandLayers()` and the loader; deleting or emptying a layer never changes it.
`FreehandGrid()` returns it, or while unset the composite's size, else the layers' extent from (0,0).
`CopyFrom()` copies it (hand-written; it must). `ConvertStick()` clears it (FREEHAND -> IMAGE keeps the
composite as the image; IMAGE -> FREEHAND sets it again through `EnterDrawMode()`).

`stick_img` / `stick_img_list[0]` stays, but for FREEHAND it is a DERIVED composite: a grid-sized image
with each visible non-null layer drawn at its origin, masks applied, depth ignored, rebuilt by
`StickData::RebuildFreehandComposite()` (a lone visible unmasked layer covering the whole grid at
origin 0 is shared copy-on-write). **Never edit `stick_img` of a FREEHAND stick
directly; change a layer and rebuild.** Every older reader (`CalcImgSize()`, `OnionGreyImg()`, the
foreign exporters) keeps working unchanged.

**Crop rule.** `OpaqueBounds(const QImage&)` (free function, `stickdata.h`) reads alpha in place for
ARGB32 and ARGB32_Premultiplied (no conversion copy). `StickData::CropFreehandLayer(FreehandLayer&)`
(static) cuts one layer to its own opaque bounds and moves its origin; empty becomes null; a layer
with an opaque pixel on each border is taken as tight without a full scan.
`StickData::CroppedFreehand() const` returns `FreehandCrop {layers, grid, img_offset, img_w_scale,
img_h_scale}`: every layer cut to its own pixels, grid = their joint painted box, placement re-solved
so nothing moves on screen (`k = len * scale / max(W,H)` units per grid pixel; `img_offset += k * (new
grid centre - old grid centre)`; `scale = k * max(w,h) / len`). Nothing painted gives a 1x1 grid at the
old centre with all layers null. `CropFreehandLayers()` applies it and rebuilds the composite. **It is
THE crop rule**: used by `MyView::ExitDrawMode()` (which resets `my_line`/`img_angle`/`img_angle_offset`
to the session's, then calls it), the file writer and the library add. Do not write a second one.

`EnsureFreehandLayers()` turns `stick_img` into one layer "Layer 1" when the list is empty (on load
of a FREEHAND record, and in `EnterDrawMode()` on any stick). `ConvertStick()` clears
`freehand_layers`, except that IMAGE -> FREEHAND keeps the picture as the one layer and FREEHAND -> IMAGE
keeps the composite as the image (see `docs/ARCH_STICK_TRANSFORM.md`).

Per-layer depth reuses `StickData::vector_depth_enabled` (now "VECTOR and FREEHAND").
`FreehandLayerDepth(i)` is the twin of `VectorShapeDepth()`: `z + depth_offset`, read only while the
switch is on.

### Serialization

`StickData::CURRENT_VERSION` went 11 to 12. After the type block, `WriteFreehandLayers()` /
`ReadFreehandLayers()` write a FREEHAND trailer with its OWN `FREEHAND_LAYERS_VERSION`
(`FreehandLayersFormat`, `FREEHAND_LAYERS_BASE` = 1; gates compare against the names): `qint32`
count, per layer the image through the image table (`WriteRecordImage`, so a `.sam` v3 dedupes), name,
visible, `double` depth_offset, `qint32` mask, `bool` mask_inverted; then the per-stick depth switch
`bool`. Versions <= 11 load as one layer (`EnsureFreehandLayers()`). `BreakBadMasks()` repairs bad
masks on load (out of range, self, loop become `NO_MASK`). Newer is refused through
`RejectNewerVersion()` as everywhere.

`StickData::CURRENT_VERSION` went 12 to 13. A v13 FREEHAND record with layers is written CROPPED
(`CroppedFreehand()` on a copy; the live record, even mid-session, is untouched) and WITHOUT its
composite (image list count 0, index -1). The image block's size slot (it was read and ignored)
carries the grid. The reader sets `freehand_grid` from it (sizes over 32767 are ignored) and rebuilds
the composite from the layers (`if FREEHAND && stick_img_list.isEmpty()`, after
`EnsureFreehandLayers()`). v <= 12 records still store and load their composite. Older builds refuse
v13 files through `RejectNewerVersion()`.

`FREEHAND_LAYERS_VERSION` went 1 to 2 (`FREEHAND_LAYERS_ORIGIN`): each layer writes `qint32` x, y of
its origin after `mask_inverted`; format 1 reads origin 0.

`FREEHAND_LAYERS_VERSION` went 2 to 3 (`FREEHAND_LAYERS_MORPH`): the morph rig follows the depth switch; see
`ARCH_MORPH.md`.

Load-time repair `FitFreehandLayersToGrid()` (after `BreakBadMasks()`): a layer partly outside the grid
keeps the inside part (origin moved), one wholly outside becomes null; an unset grid is derived first.

### Shared code with vector

`vectorshape.h` holds helpers templated over the layer type (needs `mask`, `mask_inverted`, static
`NO_MASK`), used by `VectorShape` and `FreehandLayer` alike:

- `RemoveVectorShape()`, `ReorderVectorShape()`, `MaskChainReaches()`: **every removal or reorder of
  `freehand_layers` must go through them**, since a mask is an index.
- `MaskChangeAllowed()`: the check behind `SetVectorShapeMask()` and `SetFreehandLayerMask()` (range,
  unchanged, loop; no mask forces `inverted` false).
- `KeepCopiedMasks()`: copy-time remap (a mask survives only if its layer is copied too).
- `BreakBadMasks()`: the load-time repair.
- `CutByMask(QImage&, mask, inverted, QPoint offset = QPoint())`: `DestinationOut` / `DestinationIn`.
  `offset` = the mask's top-left in the image. Inverted: the part outside the mask's rectangle is
  cleared first (`DestinationIn` alone only touches the drawn area); a null mask inverted clears
  everything. Used by vector `MaskedShapeImage()` (no offset, same-size images),
  `StickData::FreehandLayerImage()` and `StickGraphicsItem::LiveFreehandLayer()`.

`myview.cpp` file statics `ScreenMirror(centre, horizontal)` and `DepthOffset(depth, z)` (clamp to
`MINDEPTH..MAXDEPTH`, snap |offset| < 0.005 to 0) serve both the vector and the freehand ops.

### Rendering

The image branch of `paint()`: a FREEHAND stick with layers calls `PaintFreehandLayers(painter,
layer_item)`, which draws the visible layers bottom-up, each into its sub-rectangle of the target
(origin and size scaled by target/grid); the active layer in a session draws the live canvas over the
whole target. It reads the draw state only on the GUI thread (`QThread::currentThread() ==
V->thread()`), since the `ImageExport` worker paints clones. The onion render
still draws the grey composite (`OnionGreyImg()`).

A masked layer is composed by `StickData::FreehandLayerImage(index)` and served per view by
`CachedFreehandLayer(i)` (`masked_layer_cache`), keyed by (index, `cacheKey()`, inversion, origin) along
the mask chain. An unmasked or empty layer drops its entry; entries whose index is past the list end
are dropped too (`DropCacheEntriesFrom()`, shared with the vector `masked_cache`). Freed in
`itemChange()` when the view leaves its scene.

Per-layer depth reuses `VectorShapeLayerItem`, which now serves both types: `SyncShapeLayers()`
collects FREEHAND offsets too, `LayerAtOffset(offset)` finds the helper, and
`VectorShapeLayerItem::paint()` dispatches to `PaintFreehandLayers()` for FREEHAND. The ownership
rules in `ARCH_VECTOR.md` (Per-shape depth) apply unchanged.

While a stick is `draw_target`, `paint()` shows the live canvas for the active layer
(`LiveFreehandLayer()`), not the stored image.

### Draw mode

**`MyView::draw_canvas` points at a MyView-OWNED working image `draw_layer_canvas` (the active layer
`draw_layer`), NOT into `freehand_layers`.** That `QList` is implicitly shared with undo snapshots and
render clones: a pointer into it would leak strokes into clones, or dangle after a detach.
- **Only the ACTIVE layer is a full D x D canvas during a session.** `SyncDrawCanvas()` writes the
  canvas back into the active layer with origin 0 (COW, free) at every draw-local undo push.
- `LoadDrawCanvas()` expands the active layer into `draw_layer_canvas` (D x D) and also stores it back
  into the record as the active layer (origin 0, shared); any OTHER layer still holding a whole canvas
  is cut back with `CropFreehandLayer()` first ("at most one full canvas"). Called from
  `SetDrawLayer()`, `EndLayerEdit()`, `RestoreDrawState()` and `EnterDrawMode()`.
- `SetDrawLayer(i)` switches the active layer (commits a pixel float first; not an undo step).

Draw-local undo: `draw_undo` entries are `DrawUndoState{layers, layer, depth_enabled}`, restored by
`RestoreDrawState()`, capped at `MAXDRAWUNDO`. `PushDrawUndo()` stores the active layer cut to its own
pixels (`CropFreehandLayer()` on the entry's copy), not the whole canvas; `draw_last_push_key` (canvas
`cacheKey()` at the last push) lets a step that did not touch the canvas (rename, visibility, mask,
depth) reuse the previous entry's cut. ponytail: an entry still costs the active layer's painted box per
stroke and each push scans the canvas once; stroke-rectangle patches would be cheaper but would trust
every canvas-writing path to report its rectangle. The session is still ONE global undo step.

`EnterDrawMode()` bakes each layer into only its footprint on the canvas (file static
`RedrawFreehandLayer(layer, to_canvas, canvas_size)`, also used by Flip and Paste); grid = D x D;
`LoadDrawCanvas()` then builds the composite (a lone layer shares the canvas). `ExitDrawMode()` has no
crop math of its own: it resets `my_line`/`img_angle`/`img_angle_offset` to the session's, then calls
`CropFreehandLayers()` (hidden layers included).

`MyView::FlushDrawSession()` syncs the canvas into its layer (skipped while a pixel float is lifted: the
layer then still holds those pixels and the canvas has a hole) and rebuilds the composite, WITHOUT ending
the session. It is called first by `MyMainWindow`'s Save, Save As / save-current (also on close) and
figure save (.stck/.stk/.nodes/.samlib), and by `AddStickFigureToLibrary()` (which also crops the
extracted FREEHAND copies with `CropFreehandLayers()`). `MyMainWindow::AutoSave()` returns while
`view->draw_mode` (`op_count` keeps counting). `FlushDrawSessionKeepsCompositeCurrent` pins it.

Layer ops (all need draw mode; the panel enters it first through the shared `enter_draw_mode` lambda,
also used by the tool buttons): `AddFreehandLayer()` (above the active one, "Layer N"; a NULL-image layer, no canvas allocation: it
becomes active, so `LoadDrawCanvas()` gives it the canvas),
`DeleteFreehandLayers()` (never the last), `MoveFreehandLayer()` (active follows),
`SetFreehandLayerVisible()`, `RenameFreehandLayer()`, `FlipFreehandLayers()` (on screen, about the
joint scene bbox of painted pixels, conjugated through `draw_disp`; pixels past the canvas edge are
lost), `CopyFreehandLayers()` / `PasteFreehandLayers()` (`freehand_clipboard` +
`freehand_clip_to_scene`, pasted where painted, on any freehand or frame). Copy commits a lifted float
first (`CommitPixelFloat()`, one draw-undo step) and stores each layer cut to its own pixels with its
origin; `freehand_clip_to_scene` maps SOURCE GRID pixels to scene (clipboard layer pixel p = grid pixel
p + origin). Paste redraws each layer through `translate(origin) * to_pixels`, allocating only its
footprint. Then `SetFreehandLayerMask()`,
`SetFreehandDepthEnabled()`, `SetFreehandLayerDepth()`, `ResetFreehandLayerDepths()`.

**Every layer op is `BeginLayerEdit()` -> mutate -> `EndLayerEdit()`.** The end reloads the canvas,
calls `PushDrawUndo()` (which emits `FreehandLayersChanged`) and `Refresh(0)`. Skipping the pair
leaves canvas and list out of sync.

ponytail limits: a masked ACTIVE layer recomposes on each repaint during a stroke; a layer masked BY
the active one shows the mask as of the last undo step until the stroke ends; there is no
`Frame::Refresh()` in draw mode, so a new depth item tying another stick's depth stacks last until the
next frame refresh.

**Brush size by Ctrl+drag, opacity by Alt+drag.** With a stroke tool, a Ctrl or Alt press starts a
`draw_adjusting` drag (`BrushAdjust`) instead of a stroke: the horizontal drag changes `draw_brush_size` (1..500,
in scene units) or `draw_brush_opacity` (0..100, 1% per screen pixel) until the button is released, even if the key
goes up first. `BrushAdjusted` refreshes the Brush tab. `drawForeground()` paints the silhouette at the press
point with the real `BrushDab()` (pressure factors included, jitters off; its tint has the dab's opacity during an
Alt drag), and its area is in `OverlayBounds()`. `tabletEvent()` leaves `draw_pressure_val` alone meanwhile, so a
pen shows what a normal press paints.

**B and E** (brush, eraser) are window `QShortcut`s in `widget.cpp`. They emit the tool group's `idClicked`, so they
do all a click on the button does (draw mode included), but only with a freehand selected, and not during a drag or
playback. Emitting the signal instead of calling `click()` keeps a samctl recording to the one `key` line.

### Smudge, blur, burn, dodge, sponge and magnet

`DT_SMUDGE`, `DT_BLUR`, `DT_BURN`, `DT_DODGE`, `DT_SPONGE`, `DT_MAGNET` (appended after `DT_WAND`; buttons
`drawSmudgeBtn`, `drawBlurBtn`, `drawBurnBtn`, `drawDodgeBtn`, `drawSpongeBtn`, `drawMagnetBtn`) are stroke tools like
brush/eraser: `SetDrawTool()` discards the pixel selection, they paint the ACTIVE layer's canvas, and
one stroke = one draw-local undo step (`PushDrawUndo()` at release).
Each has an option row shown only while it is the tool (`drawSmudgeOptions`/`drawSmudgeForce` 0..100,
`drawBlurOptions`/`drawBlurStrength` 0..100, `drawBurnOptions`/`drawBurnStrength` 0..100 +
`drawBurnRange` combo, `drawDodgeOptions`/`drawDodgeStrength` 0..100 + `drawDodgeRange` combo,
`drawSpongeOptions`/`drawSpongeFlow` 0..100 + `drawSpongeMode` combo,
`drawMagnetOptions`/`drawMagnetStrength` 0..100; `draw_smudge_force`, `draw_blur_strength`,
`draw_burn_strength`, `draw_dodge_strength`, `draw_sponge_flow`, `draw_magnet_strength` all default 50;
the tone ranges `draw_burn_range`/`draw_dodge_range` are `MyView::TONE_SHADOWS`/`TONE_MIDTONES`/`TONE_HIGHLIGHTS`,
default `TONE_MIDTONES`; `draw_sponge_mode` is `MyView::SPONGE_DESATURATE`/`SPONGE_SATURATE`, default
`SPONGE_DESATURATE`). The rows are synced on the tool group's `idClicked` AND on
`DrawModeChanged`, so any exit hides them.

Smudge, blur, burn, dodge and sponge (not the magnet, below) run through `PaintStrokeSegment()` (the brush's
spacing/interpolation), which for them calls `MyView::FilterDab(canvas_px)` per dab instead of `StampBrush()`
and **opens no `QPainter` on the canvas**:
`FilterDab()` reads the canvas under the dab and writes it back with its own painter. The brush is the
footprint (`BrushDab(DrawBrush(), ...)`: size, tip, hardness, opacity, pen pressure apply).
- Smudge and blur pull each pixel toward a target by coverage x opacity x strength (`PullTowards()`,
  premultiplied linear):
  - Smudge: target = the paint the brush carries, `draw_smudge_carry` (result of its previous dab; reset at
    each press, the first dab only picks up; resized when pressure/jitter change the dab size).
  - Blur: target = the area through `BlurImage()` (the Blur layer option's blur, declared in
    `layeroptions.h`), reach 1/8 of the dab, source padded so the rim does not fade.
- Burn and dodge use GIMP's Dodge/Burn exposure curves (`ToneValue()` on each unpremultiplied sRGB
  channel, re-premultiplied; alpha unchanged). The signed exposure is ±strength/100 (burn negative):
  Highlights scales by `1 + exposure/3`; Midtones is a gamma curve, `pow(v, 1/(1+e))` for dodge and
  `pow(v, 1+|e|/3)` for burn; Shadows dodges with `f + v - f*v` (`f=e/3`) and burns with
  `(v-f)/(1-f)` (`f=|e|/3`, clamped to 0 below `f`). Zero/one stay fixed where the range does not
  target them, so the tools tone the paint instead of painting flat black/white.
  Application is **constant per stroke** like GIMP: a press snapshots the canvas (`draw_tone_source`)
  and clears a canvas-sized coverage mask (`draw_tone_mask`, Grayscale8); each dab raises the mask to
  the max of `dab alpha * dab_opacity`, and the canvas is recomputed from the source through the curve
  weighted by the mask. Overlapping dabs in one stroke therefore do not compound; repeated strokes
  do. Both images are cleared at release, in `ExitDrawMode()` and in `LoadDrawCanvas()` (Ctrl+Z with the
  button down replaces the canvas: the old snapshot would paint undone pixels back; the next dab takes a
  new one).
- Sponge (`SpongePixel()`) works in HSL and keeps hue, lightness and alpha. Each dab multiplies a per-pixel
  `keep` by `1 - dab alpha * dab_opacity * flow` (half that weight for Saturate). Desaturate multiplies the
  saturation by `keep`; Saturate divides its odds `s / (1 - s)` by it, so a barely tinted pixel stays barely
  tinted. A neutral pixel is left alone: it has no hue, and hue 0 turned it red.
  `keep` accumulates in `draw_sponge_keep` (Grayscale16) over a snapshot, `draw_sponge_source`, and the canvas is
  recomputed from the two. Never apply a dab to the 8-bit canvas itself: changes under half a level are rounded
  away, so a low Flow or a soft rim stalls. Unlike burn/dodge the pair outlives the stroke, so strokes build up
  without re-rounding; it starts over when the canvas `cacheKey()` is not the one the last dab left
  (`draw_sponge_key`: undo, another tool, a layer switch) or the mode changed, and is freed by `SetDrawTool()`
  (any other tool) and `ExitDrawMode()`.

The magnet (`DT_MAGNET`) is a grab-and-pull on the DRAG and does not go through `PaintStrokeSegment()` or
`FilterDab()`. The press stores `MyView::draw_magnet_source` (the active canvas, premultiplied; a copy-on-write
share), `draw_magnet_press` (canvas px) and `draw_magnet_radius` = brush size (times pen pressure at the press
when `draw_pressure_size`) / 2. Every mouse move calls `MyView::MagnetDrag(scene)`, which re-applies the WHOLE
drag (cursor minus press, times the intensity) to that press-time source: nothing compounds, holding still
changes nothing and nothing gathers into a point. A pixel within R of the PRESS point moves by
`drag * (1 - (d/R)^2)^2` (`CoreFalloff(u, 0)`, `morphrig.h`), d = its distance from the press: the one under
the press follows the cursor, farther ones less, none past R. `MagnetDrag()` rewrites the reach at the press
and where it went, plus the previous move's rect (`draw_magnet_dirty`, restored from the source), and repaints
only that rect. It draws backward: output pixel q shows the source at `q - drag*v`, v solving
`v = f(|q - drag*v - c|/R)` on 0..1 (a 1-D search: scan 8 steps down from v = 1, then 12 halvings), sampled
with `SampleBilinear()`. Past a drag of about 0.65 R the map folds; the largest v is taken so the grabbed
pixels stay on top. Size only: tip shape, hardness and opacity are not used. Release and `ExitDrawMode()`
free `draw_magnet_source`; one drag = one undo step.

ponytail: dabs sit on whole pixels; the smudge near the canvas edge carries transparent pixels in; no
brush-outline cursor (as for the brush); the magnet's per-pixel root search runs on the GUI thread, about
(2R + |drag|)^2 pixels per move (split rows over threads, like `DeformImage()`, if a big brush lags).
`SmudgeBlurAndMagnetReworkPaintedPixels` pins it (the magnet drags the square's edge along; held still it
leaves the canvas identical).

### Pattern mode (brush and bucket)

The Style column's Fill type combo (`fill_type_combo`, mirrored in the Brush tab) picks it: a `Qt::TexturePattern` brush ("Pattern" from
`PatternLibrary`, or "Image") makes the brush dab a stencil and the pixels come from the texture; "Color"
paints one colour as before. A gradient still tints with its first stop (`FillColor()`). Eraser, smudge, blur,
burn, dodge, sponge and magnet ignore the pattern. `Animation::UpdateSliders()` and `MyView::EnterDrawMode()` enable the combo for
FREEHAND (a stick just turned FREEHAND by `DrawCmd()` was last synced as a LINE).

`MyView::CanvasPaint(origin)` (next to `FillColor()`) returns the texture placed on the canvas. The pattern
sits in the SCENE like a stick fill that does not follow the stick (the brush transform maps the tile to scene
units, then `draw_disp_inv` maps that into canvas pixels), so dabs, strokes, sessions and neighbouring sticks
line up on one pattern. `StampBrush()` fills a dab-sized image with it and keeps it only where the dab is
(`DestinationIn`), without smooth transform so pixel-art tiles stay crisp. `BucketFill()` fills its runs with
it at the texture's opacity (`ReadPaintOpacity()`: a texture keeps opacity in its brush colour). The brush's
own opacity/size/pressure still apply; the texture colour's alpha is ignored by the brush, as a solid fill's is.
The bundled `Pixel screentones` pack (8x8 designs stored as 64x64 PNGs, so the default 48 px tile gives 6 px per
design pixel) is SAM's own work (`NOTICE.md`).
`BrushAndBucketPaintThePatternInPatternMode` pins it. ponytail: the pattern is nearest-sampled (a downscaled
photo texture aliases); the bundled tiles are black only (colour comes from the tile); a gradient is not a
stencil source.

### Panel

The tool buttons are in the freehand palette next to the Draw Tools group, not in the tab; the brush settings and
brush library are in the Style column's Brush tab (`ARCH_STYLE_PAINT.md`).
The wand, smudge, blur, magnet, burn, dodge and sponge buttons and option rows are created LAST through the
shared `add_tool` lambda (`AddOptionSpin()` for spin boxes, `AddOptionCombo()` for mode combos,
`NewToolButton()` for buttons; `AddOptionSpin()` and `NewToolButton()` are also used by the vector panel),
so samctl `Class[i]` addresses of older unnamed widgets do not shift.

`LayerPanelOps<Layer>` and `BuildLayerSection<Layer>()` (anonymous namespace, `widget.cpp`) build the
layer section: the list (top first, row `r` = layer `count-1-r`), one row of small icon buttons (New
(freehand only), Delete, Up, Down, Copy, Paste, Flip H, Flip V), the Mask combo plus Invert, and the depth
controls ("Set depth" and "Reset depths" are icons at the end of the slider row). The layer
thumbnail (`FreehandLayerIcon(const StickData*, int)`, `widget.cpp`) draws the layer at its origin on a
grid-shaped thumbnail. BOTH
`Widget::BuildVectorPanel()` and the draw panel use it, so a panel fix goes there once.

`refresh_vector_panel` and the new `refresh_freehand_panel` (`uiItems.h`, called from
`Animation::UpdateSliders()`, null in tests) rebuild the list. **The refresh connections
(`FreehandLayersChanged`, `DrawModeChanged` for freehand) are QUEUED**, for the same reason as the
vector panel: a rename or visibility edit fires from inside the list's own `itemChanged`.

### Tests

`tests/tst_characterization.cpp`: `FreehandLayersRoundTrip` (stream, `Clone()`, `CopyFrom()`, v<=11
load, the v13 cropped/no-composite write, a v12 record, the load-time repair),
`FreehandLayerOpsInDrawMode` (the ops and their undo/redo pixel equality, one full canvas per session),
`FreehandLayerMasksAndDepthRender` (mask cut, inversion, depth interleaving),
`FreehandLayerOriginsRenderInPlace`, `FreehandCropKeepsPixelsInPlace`,
`FlushDrawSessionKeepsCompositeCurrent`, `MaskCachesDropStaleEntries`,
`BrushAndBucketPaintThePatternInPatternMode` (red/blue checker, canvas rotated -90 deg: each painted pixel
takes its cell's colour, for a dab and a bucket fill). No counterproof was done for
any of them.

### Memory

- Steady state: each layer's own painted box plus one grid-sized composite; empty layers are free.
- Session: one full canvas for the active layer (about 19 MB at 1080p, 78 MB at 4K) plus the composite,
  with the other layers at their own size.
- Draw undo: the active layer's painted box per entry.

**Benchmark.** Slots `MemBenchFreehand` and `MemBenchVector` in `tests/tst_characterization.cpp`. Rerun
`tst_characterization.exe MemBenchFreehand MemBenchVector` on two commits and compare. QtTest prints the
`BENCH ...` lines as warnings; use `-o file,txt`, as stdout prints nothing on Windows. Process memory is
Windows-only (0 elsewhere); layer, composite and cache bytes are portable. The slots assert nothing about
absolute sizes.

Baseline, before = `919e577`, after = `08d4619`, 3 identical runs each. The test view is not shown, so the
canvas is about 2.5 MB, far below the ~19 MB of a real 1080p window: only the ratios carry over.

| Case | Before | After |
|------|--------|-------|
| Freehand (5 layers, 3 dabs of size 30 per layer, 12 extra strokes): session layer+composite pixels | 14.9 MB | 5.4 MB |
| Same, session process growth incl. the draw-undo chain | +59.9 MB | +13.7 MB |
| Same, pixels after exit | 4.2 MB | 1.7 MB |
| Same, process after exit | +4.7 MB | +2.1 MB |
| Same, serialized stick | 72 KB | 49 KB |
| Vector (8 shapes, 4 masked, 1920x1080 render): mask cache | 9.0 MB, 4 entries | 9.0 MB, 4 entries |
| Same, after unmasking every shape | 9.0 MB | 0 KB (stale entries are dropped) |

Caveats: the dabs are small, so layers with big painted areas shrink less in the steady state. Process
memory is only good to about +-1 MB.

### Limits

- Layer thumbnails ignore masks.
- No per-layer opacity or blend modes.
- Inbetweens keep the base frame's layers (images are not blended).
- Flips lose pixels that land past the canvas edge.
- A save during draw mode keeps the session; the file is cropped by the writer.
- See the ponytail limits under Draw mode.
