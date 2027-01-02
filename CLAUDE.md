# SAM - Stickman Animation Maker

Qt5/C++ desktop app (qmake project) for drawing and frame-by-frame animating
stick figures, with video export via ffmpeg. Windows/MinGW 6.6.1 Qt kit; Linux builds with Qt 6.6.1 gcc_64 too.
Build directories (`build-SAM-*-Debug/Release`) live as siblings
of this folder, not inside it (qmake shadow build).

Layout: C++ sources and headers in `src/` (on the include path, so `<myview.h>` works),
Designer forms in `ui/`, design documents (`REFACTOR_PLAN.md`, `STK_IMPORT_EXPORT_PLAN.md`,
`FOREIGN_FORMATS_MANIFEST.md`) in `docs/`, and icons in `resources/`,
the `samctl` command-line client in `tools/samctl/`,
the end-user manual in `manual/` (plain HTML + `images/`, opened in the browser by Help > User manual; both
installer scripts ship it: `<app>/manual` on Windows, `share/sam/manual` on Linux). `SAM.pro`, `myres.qrc` and
the license files stay at the root, so the root listing stays short and the README sits
near the top of the GitHub page. Generated files (moc/uic output, `SAM.pro.user*`) are not
tracked.

Deep-dive design notes (rationale, measurements, pinning tests) live in `docs/ARCH_*.md`. They are NOT
loaded automatically: **read the matching file before touching that area.** The rules below are the
ones that break things silently if you don't know them.

## Data model

`Animation` owns `QList<Frame*> frame_list`. `Frame` owns `QList<StickFigure*> stick_figures` plus a
flattened `QList<StickData*> total_sticks` (all sticks of all figures, used for Z-ordering).
`StickFigure` owns `QList<StickData*> stick_list`.

A "stick" is two objects:
- `StickData` (`stickdata.h/cpp`): the persistent record. No scene/widget dependency; also used for
  every scratch/buffer object (undo snapshots, copy/paste buffers, library) as pure-data
  `FrameData`/`StickFigureData`/`StickData`.
- `StickGraphicsItem` (`stick.h/stick.cpp`, files deliberately still named `stick.*`): the
  `QGraphicsItem` view. Holds a non-owning `StickData *data`, plus only what needs a scene or live
  UI/drag state.
- The intra-figure tree (`parent`/`children`) lives on `StickData`. `children` lists ALL
  descendants, not just direct children.

**`StickData::view`** (non-owning `StickGraphicsItem*`) is `nullptr` for every scratch/buffer/undo
object and briefly for an in-progress draw until `MyView::DrawCmd()` calls
`FramePresenter::AttachView()`. Code walking `stick_list`/`total_sticks`/the tree that needs the view
must go through `->view->` with a null check.
- `FramePresenter::AttachView()`/`DetachView()` (`framepresenter.h/cpp`) are the ONLY code that
  constructs or destroys a `StickGraphicsItem` for a stick on screen.
- Never wrap a LIVE `StickData` in a second `new StickGraphicsItem(...)`: it steals the real view's
  back-pointer. `Clone()` first and wrap the clone (pattern: `StickFigure::UpdateIcon()`). Destroy the
  render scene's views BEFORE `qDeleteAll()`-ing the clones, since `~StickGraphicsItem()` reads
  `data->view`.
- `StickData::is_linker`: invisible `NoPen` bridge stick made by `MergeStickFigures()`;
  `SplitStickFigures()` deletes linkers left childless (walking up chained linkers).
- `StickData::frozen` (Pivot/Stick Nodes "static"): selectable, but the stick tools never drag it (a frozen
  master's origin still moves the figure); handles hidden via `SyncHandleVisibility()` unless `show_frozen_handles`.

`QGraphicsScene::addItem()` transfers ownership to the scene. A `QGraphicsItem` destructor detaches
itself from its scene, so never assume `removeItem()` must precede `delete`.

Reach "the current X" through `Animation::CurrentFrame()` / `Frame::CurrentStickFigure()` /
`Frame::CurrentStick()`: inline accessors returning a **reference to the pointer** (assignable).
They replaced the old `CS`/`CURRENTSTICKFIGURE`/`CURRENTFRAME` macros.

## Command flow and undo (details: `docs/ARCH_LIFETIME_UNDO.md`)

Every mutating UI handler has this shape:
```cpp
void Widget::on_someBtn_clicked(){
    view->StoreUndo(CMD_XXX);   // snapshot PRE-change state, BEFORE mutating
    // ...mutate the live Animation/Frame/StickFigure/stick directly...
}
```
- `StoreUndo()` pushes a `FrameUndoCommand` onto `MyView::undo_stack` (`QUndoStack`, limit `MAXUNDO`).
  Its first `redo()` is a deliberate no-op (the caller mutates inline right after); the first `undo()`
  captures the "after" state lazily. Drag/slider gestures call it once at gesture start.
- The one exception is `FrameBatchUndoCommand` (a block of frames appearing/disappearing, used by
  `InsertFrames()`/`DeleteFrames()`/`GenerateInbetweens()`): there `push()` performs the edit. Snapshot
  ownership passes to the stack. `Remove()` must `ClearLayerRows()` first (segfault otherwise).
- No lifetime flags exist any more (`undoFlag` etc. are gone): `~StickFigure()` owns stick cleanup and
  `Frame::ClearFrame()` is a plain `qDeleteAll(stick_figures)`.
- `StickFigure::linked_item` is the layer row; only `MoveToFrame()` and `Frame::AddStickFigure()`
  create it, `~StickFigure()` never frees it, and `PopulateLiveFrame()` leaves it `nullptr`. Null-check
  it anywhere that can run on a non-displayed figure.
- App-level globals were folded into their owning class (`play_back`, `onion_render`,
  `clearing_animation`, `sliderFlags`, ...). If a global you remember has no file-scope declaration,
  grep the owning class.
- The frame list is `ContiguousSelection`; `MoveToFrame()` selects with `ClearAndSelect`; shift-click
  extends a block without switching frame. Pasting several frames inserts them as frames; pasting one
  frame merges its figures into the current frame as layers.
- `ImageExport::run()` renders a snapshot cloned in its constructor and never reads the live animation.

## Open animations (tabs) (details: `docs/ARCH_LIFETIME_UNDO.md`)

- One `MyView`, one scene and one frame/layer list show the ACTIVE `AnimationDocument` (`MyView::documents`,
  `active_document`): its Animation, its `QUndoStack` (`MyView::undo_stack` is a pointer to it), its path and `op_count`
  (no globals any more). `my_animation`/`undo_stack` are re-pointed only by `ActivateDocument()`.
- The globals `W`/`H`, `my_rect`/`limit_rect` and the scene rect belong to the active document; a parked one keeps its
  size in `Animation::width/height` and its frame rows in `frame_rows`. Save only the active document (`operator<<`
  writes `W`/`H`).
- Leaving a document ends every session first (draw, vector, polygon, IK, half-drawn stick) while it is still
  active, never through `ChangeTool()` (frees `image_draw_buffer` while `tool` stays DRAWIMG).
- A parked document is in the state a file load leaves: no stick views and no onion ghosts (`ActivateDocument()`
  frees them, and deletes the ghost items `onion_skins` too; `EnterFrame()` rebuilds the shown frame's). Never keep a `StickGraphicsItem*` or a view-only state
  across a tab switch.
- Free an inactive document only through `DestroyDocument()`, never `DeleteFrame()`/`ClearAnimation()` (they clear
  the shared scene and lists). It disconnects the stack before deleting it (`~QUndoStack` emits `indexChanged`).
- Widgets follow `MyView::UndoIndexChanged`, never a stack directly (the stack changes under them).
- Clipboards and the library (`copy_stick_figure_buffer`, `stick_copy_buffer`, `multi_copy_buffer`,
  `vector_clipboard`, `freehand_clipboard`, `Widget::frame_copy_buffer`, `stick_library_buffer`) are pure data
  OUTSIDE the documents: that is what makes cross-animation paste work. Never move one into a document.
- Playback blocks switching and closing tabs. Closing the last tab closes the window.

## Serialization (details: `docs/ARCH_SERIALIZATION.md`)

- `.sam` = animation, `.samlib` = library (formerly `.mAnim`/`.marlib`; both still load, saves write the
  new ones). Persistent state lives in `StickData`/`StickFigureData`/`FrameData`, each with its own
  `operator<<`/`>>` and `Clone()`. Live `StickFigure`/`Frame` delegate through bridge functions
  `Extract*Data()`/`PopulateLive*()`.
- New serialized fields: use `qint32` and explicit `double`, never `int`/`qreal`.
- Raising a format means raising its `CURRENT_VERSION` (`Animation` 3, `StickFigureData` 4,
  `StickData` 16). `operator<<` gates newer fields on the record's version; `operator>>` raises an
  older record to current at its end.
- Newer-than-supported files are refused (`RejectNewerVersion()` + `file_load_error`, shown through
  `MyView::ReportRejectedFile()`). A refused load must change nothing: parse into pure data first, and
  never set `animation_path` or overwrite a library file before the load succeeded.
- `QImage` is copy-on-write: `Clone()`, undo snapshots and copy/paste are free, don't "optimize" them.
  Duplication only happened at file ends: load-time image pool (`ClearStickImagePool()`, drained from
  `ReportMissingTextFonts()`) and the save-time `ImageTable` (`.sam` v3 only; always restore the
  previous table from `InstallImageTable()`).
- Frame names are a trailer at the end of `Animation::operator<<` (format v2), not in `FrameData`.
- Brush tips are `Format_Alpha8` masks. `QMessageBox` is modal: a test that reaches one needs
  `ModalDismisser`.

## Feature rules (details in the linked files)

**Stick Transform, convert, copy/paste, view navigation** (`docs/ARCH_STICK_TRANSFORM.md`)
- Every type draws through `ShapeFrame() = LocalTransform · global_xf · spine · InheritedTransform()`.
  Local (`local_xf`) moves this shape; global (`global_xf`) moves this stick and descendants.
- Render clones (icons, onion skins, `ImageExport`) must use `CloneForRender()` so the tree, and with it
  inherited globals, survives.
- A LINE's frame comes from its line, never from `img_angle`. `img_*` fields are internal placement,
  not the user's. MULTILINE is edited where it is drawn (`SceneVertices()`/`SetDrawnLine()`).
- `ConvertStick()` is destructive by spec and one undo step; the caller asks for IMAGE/TEXT input
  BEFORE calling it. Except IMAGE<->FREEHAND (pixels and placement kept) and LINE/POLYGON->VECTOR
  (one shape layer); no file is asked for FREEHAND->IMAGE. Stick-branch copy/paste is `CopyStickBranch()`/`PasteStickBranch()`.
- ZOOMVIEW/ROTATEVIEW/PANVIEW change only the `QGraphicsView` transform: no `StoreUndo()`, nothing a
  render reads. Not the same as `ROTATESCENE`/`MOVESCENE`.

**TEXT and MULTILINE** (`docs/ARCH_TEXT_MULTILINE.md`)
- `TextFrame()`/`LayoutText()` are the single source for `paint()` and `ConstructBr()`. The text colour
  is the pen colour and the wrap width is `my_line.length()`.
- MULTILINE is a vertex TREE. Read parents/caps only via `MultilineParents()`/`MultilineCaps()`, fetch
  them BEFORE changing `polygon_points`, and keep widths, curvatures, caps and parents parallel in every
  vertex operation. `DeletePolygonPoint()` takes its branches along. `paint()` fills all bands and
  (reversed) discs as one `WindingFill` path.

**VECTOR stick** (`docs/ARCH_VECTOR.md`)
- `vector_shapes` are values in normalized stick-local space (through `PolygonTransform()`); handles are
  OFFSETS from the anchor; the hand-written `CopyFrom()` must copy them.
- Per-shape paint reuses the stick's helpers through `paint_shape`/`PaintRef`: never read
  `data->brush_follows_stick`/`texture_tiled`/`stroke_brush` directly in a paint helper.
- Vector tools never store a `StickData*` (`VectorStick()` re-derives it); every gesture names its
  shape and anchor index.
- Inbetweens only between `VectorShapesCompatible()` shapes; the panel refresh connections stay queued.
- A shape's depth is an OFFSET from the stick's `z` (`depth_offset`), read only through
  `StickData::VectorShapeDepth()` and only while `vector_depth_enabled`; the hand-written `CopyFrom()`
  must copy the switch. `VECTOR_SHAPES_VERSION` is 3 (`VECTOR_SHAPES_MASK`; gates use the `VectorShapesFormat` names;
  mask index + inversion trail each shape after the offset, the switch trails the list).
- A shape's `mask` is an INDEX into the same list: every removal/reorder goes through
  `RemoveVectorShape()`/`ReorderVectorShape()`, loops are refused via `MaskChainReaches()`, and a masked
  shape is painted offscreen by `MaskedShapeImage()`.
- Shapes at another depth are painted by `VectorShapeLayerItem` helper items: only
  `StickGraphicsItem::SyncShapeLayers()` may create, destroy or scene-add them, and shape painting goes
  through `PaintVectorShapes()`. Never assume one scene item per stick.

**Freehand layers** (`docs/ARCH_FREEHAND_LAYERS.md`)
- `MyView::draw_canvas` points at the MyView-owned `draw_layer_canvas`, NEVER into `freehand_layers` (shared with undo snapshots and render clones: leaks or dangles). `SyncDrawCanvas()`/`LoadDrawCanvas()` move pixels in and out.
- `stick_img` of a FREEHAND stick is a DERIVED composite: change a layer, then `RebuildFreehandComposite()`; never edit it directly.
- One grid per stick (`freehand_grid`), each layer its own rectangle on it (`FreehandLayer::origin` + image size); masks are pixel-wise on the grid, offset by the two origins. An empty layer is a NULL image.
- Pattern mode: a texture Style fill turns the brush dab and bucket into stencils over the texture placed in the SCENE (`CanvasPaint()`); raster tools never read `my_brush` for a texture except through it.
- A draw session keeps ONE full canvas (the active layer); `LoadDrawCanvas()` enforces it. Never allocate a canvas per layer.
- `CropFreehandLayers()`/`CroppedFreehand()` is the only crop rule (exit draw mode, file writer, library add). `OpaqueBounds()` is a free function in `stickdata.h`.
- A save or library add during a session goes through `MyView::FlushDrawSession()` first (autosave skips draw mode). v13 writes a FREEHAND record cropped and without its composite; the reader rebuilds it.
- Mask removal/reorder/copy/load go through the shared templates in `vectorshape.h` (`RemoveVectorShape`, `ReorderVectorShape`, `MaskChainReaches`, `MaskChangeAllowed`, `KeepCopiedMasks`, `BreakBadMasks`), same as VECTOR.
- Layer edits need draw mode and are `BeginLayerEdit()` -> mutate -> `EndLayerEdit()`; the panel is `BuildLayerSection<Layer>()`, shared with the vector panel.
- Smudge/blur/burn/dodge/sponge dab through `FilterDab()`, which opens its own painter: `PaintStrokeSegment()` must not hold one open on the canvas for them. Burn/dodge apply GIMP-style exposure curves (`ToneValue()`) once per stroke from the press-time canvas (`draw_tone_source`) through a max-coverage mask (`draw_tone_mask`): overlapping dabs in one stroke must not compound, repeated strokes must. Sponge changes HSL saturation (Desaturate/Saturate mode, Flow), keeping hue, lightness and alpha, from a snapshot (`draw_sponge_source`) through a 16-bit mask (`draw_sponge_keep`) that outlives the stroke until something else writes the canvas (`cacheKey()`): never apply its dabs to the 8-bit canvas directly (a low Flow stalls). Both magnets (draw and vector) work on the DRAG from a press-time snapshot (`draw_magnet_source` / `vec_shapes0`) and re-apply the WHOLE drag each move (`MagnetDrag()`, `VectorMagnetStep()`): never make them incremental or timer-driven again (that collapsed everything into the press point).

**Morph rig (FREEHAND)** (`docs/ARCH_MORPH.md`)
- `StickData::morph_vertices` is in freehand GRID pixels. Only `CroppedFreehand()` and the `EnterDrawMode()` bake remap it: never add a third re-grid site without remapping the rig.
- `parent` < own index always (one forward pass per tree walk); remove only through `RemoveMorphSubtree()`.
- `CopyFrom()`'s `morph_vertices` line and `MorphVertex::operator==` (the skin cache key) must list every field.
- The morph tools store no `StickData*`: the selection is `StickGraphicsItem::morph_selected`, re-checked every event; `SetMorphVertexParams()` re-reads the vertex AFTER `StoreUndo()` (the snapshot shares the `QList`).
- Skinned pixels are painted only by `PaintFreehandLayers()` via `CachedMorphedLayer()`; `FreehandGridToScene()` is the one grid-to-scene map.
- `DeformImage()` never writes fully transparent samples and draws moved cells AFTER the still ones, or later cells erase moved pixels; moved triangles go turned-over first, then least moved first, or a fold hides the vertex's own pixels.
- `DeformImage()` draws the moved triangles in threaded row bands (each band draws ALL triangles in the sorted order): `RasterTriangle()` must write only its band's rows through `out_bits` and never call into the `QImage` (`scanLine()` detaches).
- The weighting method (Circles/Bones) is per stick: `StickData::morph_binding` (a `CopyFrom()` line; FREEHAND trailer format 4). It is part of both skin keys (`MorphSkin::setup`, `MorphLayerCache::binding`): a new input of the weights goes in `setup`. Change it only through `MyView::SetMorphBinding()` (one undo step).

**Variations (stick and layer)** (`docs/ARCH_VARIATIONS.md`)
- The live record IS the shown variation: the snapshot at `active` is `nullptr`, and empty `names` = one implicit variation (no creation site sets anything up). `VariationList` is non-copyable; copy through `CopyFrom()`.
- Edit variations ONLY through `MyView::EditVariations()`/`EditStickVariations()` (edit on pure data, then `RestoreFrameSnapshot()` rebuilds the frame, one undo step). Never mutate a variation list on a live `StickFigure`/stick.
- Figure variation ops go through `EditFigureInFrame()`: it pulls the figure's sticks out of `total_sticks` before the edit can free them and renumbers `order`/`num_of_items`.
- A stick variation keeps the fields that place the stick (tree links, stepchild, `is_linker`, IK, `z`, `order`) and stores `my_line` relative to the parent's angle. A new `StickData` field travels in variations through `CopyFrom()` by itself; a field that PLACES the stick must be added to `RestoreVariation()`'s kept list.
- Chop and Split StickFigures copy variations to both parts; Weld keeps the first stick's; Merge keeps the host layer's and drops the merged-in layer's.
- IMAGE holds exactly one image (`SetSingleImage()`); `MigrateImageVariants()` turns a pre-v15 multi-image stick into variations and runs in `StickFigureData::operator>>` AFTER the tree is rebuilt.

**Fill, stroke, texture, opacity, brush border, layout** (`docs/ARCH_STYLE_PAINT.md`)
- `pen`/`brush` are whole `QPen`/`QBrush`: patterns, images and gradients need no new fields.
  `SetGraphics()` assigns the whole brush/pen paint (`CopyPenPaint()`), not a colour.
- Opacity = the brush colour's alpha for solid and texture fills, and the stop alphas for a gradient.
  Always go through `ReadPaintOpacity()`/`WritePaintOpacity()`. Set a stroke's paint with `setBrush()`,
  never `QPen::setColor()` (it flattens a texture).
- Change `brush_follows_stick` of an existing paint only through `StickGraphicsItem::SetPaintFollows()`: the flag alone turns and moves the texture.
- `AlignBrush()` anchors paint per type and per brush style; an ObjectMode gradient that must not
  follow the stick is rebuilt as LogicalMode (`SceneAnchoredGradient()`).
- Raster tiles are never used 1:1: scaled through the brush transform (`TextureBrush()`).
- A brush border (`stroke_brush`) is stamped by `StampAlongPath()` inside `paint()` via
  `StrokeWithBrush()`; the onion render goes through it too. Colour, size and opacity come from the pen.
- Icon buttons paint through the stylesheet `image:` property, never `background-image:`. Sidebar and
  shrink behaviour is set in `widget.ui` plus `BottomRowSplitter`; read the doc before changing sizes.
- Mode tool palettes (same doc) follow the selected stick through `SyncModeTools()`: never show/hide them from an event
  handler (it waits for drags to end). A selection must never resize a column or the canvas. A new mode tool goes through `AddToolButton()`/`AddToolWithOptions()`.
- The Brush tab is shown only through `ShowBrushTab()`, its paint controls mirror the fill via
  `RefreshStyleSwatch(true)`, and its page must stay within 156 px of minimum width.
- Interface colours are palette roles (`palette(...)`) in `resources/theme.qss` and in widget stylesheets,
  never literals; the values live only in `ApplyColorScheme()` (`src/theme.cpp`).

**Layer options (opacity, shadows, glow, outline, colorize, blur, pixelate)** (`docs/ARCH_LAYER_OPTIONS.md`)
- Options live per figure per frame in the `StickFigureData` v2 trailer; `StickFigure::version` must default to `CURRENT_VERSION` or a save drops them.
- A figure with active options renders as ONE block at its top stick's z (`LayerGroupItem` + `LayerEffect`).
- Only `StickFigure::SyncLayerGroup()` manages the live group (sync via `Frame::Refresh`/`MoveToFrame`/`MyView::QueueLayerSync`). Never connect `QGraphicsScene::changed`. `~StickFigure` deletes the group after the views.
- A group leaves a scene only through `StickFigure::DropLayerGroup()` (delete), never `removeItem()`: its children-derived bounding rect goes stale in the BSP index and a removed group stays in stale leaves (crash on repaint after a frame change).
- `ImageExport` rebuilds the groups in its render scene; thumbnails and onion skins ignore options.
- `LayerEffect::draw()` renders the source itself with `drawSource()` into a `QImage` covering only the part on the paint device plus `(Reach()+2) * zoom` px; never use `sourcePixmap()` (renders the whole layer at view zoom, even off-screen, and pads in device px, which cuts effects off when zoomed in). It reuses its result while the source pixels (`QImage::operator==`), transform (`SameTransform`), options and image size are unchanged; only a real difference recomposes.
- A live effect (`LayerEffect::live`, set only by `SyncLayerGroup()`) only partly exposed (`MyView::paintEvent()` records `exposed_region`; Qt culls children outside it) reuses its cached image, or with none draws the layer plain once and requests a full repaint (`retried` stops a loop).
- "Fast move" (`fastMoveCheckBox`, `MyView::fast_move_effects`, off, not persisted): while a button is down and the mouse moves, `layer_effects_paused` makes live effects paint plain; `MyView::ResumeLayerEffects()` at every mouse release composes once. Slider gestures are not covered.
- Soft parts (shadow, glow, Blur) run at 1/2..1/4 size from 4 px of blur (`SoftFactor()`); outline and blurs under 4 px stay full resolution. Each effect part is built on its own thread (`std::async`, `BuildPart`), then drawn in order (`PaintPart`).

**Render caches and overlays** (onion: `docs/ARCH_LIFETIME_UNDO.md`; freehand, TAPER, brush border, item cache: `docs/ARCH_STYLE_PAINT.md`; text/multiline: `docs/ARCH_TEXT_MULTILINE.md`; masked vector: `docs/ARCH_VECTOR.md`)
- Onion ghosts are cached on `Frame` (`onion_pixmap`, `onion_dirty`) and re-rendered only when dirty. `MoveToFrame()` calls `MyView::MarkFrameEdited(frame)` (raises `Frame::content_version`, sets `onion_dirty`) on the frame it leaves ONLY if `MyView::edit_serial` moved since `entered_serial` (undo `indexChanged` and every canvas-stick `Refresh()` raise it). Code that edits a frame that is NOT current must call `MarkFrameEdited(frame)` itself (see `SizeChange()`), or the ghost goes stale. `QueueFrameIcons()` skips thumbnails while `icons_version == content_version`; `UpdateOnionSkins()` keeps the CURRENT frame's ghost too.
- `OnionGreyImg()` greys IMAGE/FREEHAND ghosts keeping alpha (never `Format_Grayscale8`: transparent pixels turn black). Caches are app-wide `QCache`s behind a mutex (`ImageExport` worker): onion grey image (64 MiB, key `cacheKey()` + painted size) and `CachedDab()` for brush borders (16 MiB, key tip `cacheKey()`, `rgb()`, diameter, rotated flag, angle). A key must list every input of the cached result.
- `CachedTextLayout()` serves `paint()`/`ConstructBr()` (per-view `text_layout_*` key, then a content-keyed app-wide `QCache`, 16 MiB). GUI thread only: the `ImageExport` worker lays out its own. MULTILINE `paint()` reuses `multiline_spine`/`multiline_bands` while the `multiline_*` keys match: a new input of the outline goes in the key.
- `CachedMaskedShape()` (`masked_cache`) compares the whole `vector_shapes` list BY VALUE through `VectorShape`/`VectorNode`/`BrushStroke::operator==`: a field added to any of them must be added to its `operator==`, or a masked shape keeps a stale image.
- `SyncCacheMode()` sets `DeviceCoordinateCache` on TEXT/MULTILINE/VECTOR/brush-bordered sticks that are top-level on the canvas and not being edited or in a rotated view. `CheckCachedViews()` (top of `MyView::paintEvent()`) purges a cache whose `PaintState` changed without `update()`: a new input of `paint()` that a call site changes without `update()`/`Refresh()` must be added to `PaintState`.
- The mask caches (`masked_layer_cache`, vector `masked_cache`) drop entries whose index is past the list end or whose shape/layer is no longer masked (`DropCacheEntriesFrom()`).
- Per-view caches (masked images, text layout, multiline paths) are freed in `itemChange()` when the view leaves its scene: views of visited frames stay alive off-scene (in the active tab only: parking a tab frees them).
- A live stick's `order` and `Frame::num_of_items` lag a just-drawn or pasted stick until the next `StoreUndo()` (`UpdateFrameOrder()`). So `EnterFrame()` attaches EVERY stick of `total_sticks` (never gate on `num_of_items`), and `ExtractFrameData()` (snapshots, copy, the file writer) numbers each copy's `order` from its position (a figure stick not yet in `total_sticks`, e.g. TEXT during its dialog, is appended on top): every rebuild of `total_sticks` (`PopulateLiveFrame()`, the reader) trusts `order`.
- Playback previews are all held until playback ends: `ImageExport::PreviewBudgetScale()` shrinks them to fit `ImageExport::preview_budget` (1 GiB). Never add a per-frame buffer to playback without counting it there.
- Per-mouse-move repaints of the foreground go through `UpdateOverlay()`, never `viewport()->update()` (a full repaint re-renders every `LayerEffect`). A new `drawForeground()` overlay must add its geometry to `OverlayBounds()`.
- `MoveToFrame()` does not call `Frame::Refresh(0)`; thumbnails come from the queued `QueueFrameIcons()`. `PaintStrokeSegment()` repaints only the dabs' dirty rect and never calls `Refresh()`. `taper_key` must list every input of the TAPER outline.

**Command line (samctl)** (`docs/ARCH_CLI.md`; `src/controlserver.*`, client in `tools/samctl/`)
- `ControlServer` drives the UI by `objectName` (unnamed ones get fragile `Class[i]` addresses), and a modal must be a `QDialog` so `dialog`/`answer` reach it. Every Designer handler runs unchanged: no per-feature code.
- The recorder hooks user-only signals (`clicked`, `triggered`, `sliderReleased`, `activated`, `editingFinished`, ...). Designer handlers run before its slots, so `Echo()`/`FlushDeferred()` defer lines to keep an opener before its dialog: read the doc before reordering them.
- Commands run from `ProcessPending()`, outside `readyRead`, so a nested dialog loop can run the `dialog ...` that closes it; replies are therefore last-in first-out around a `modal` notice.
- Headless = offscreen QPA, plus `QT_QPA_FONTDIR` on Windows (`main.cpp`), and `qoffscreen` shipped by both installer scripts (`bundled-libs-covered` line on Linux).

**Keyboard shortcuts** (`src/shortcuts.*`)
- `TABLE` in `shortcuts.cpp` is the only place with default keys (none in a `.ui`, no literal `Qt::Key_*` in a handler). A new shortcut = a `ShortcutId`, a `TABLE` row in the same order, and `BindShortcut()` (QShortcut, QAction) or a `case` on `ShortcutOf(event)` in a `keyPressEvent()`.
- `HELD_TABLE` holds the default Ctrl/Shift/Alt keys of mouse actions: a mouse handler tests `IsHeld(HK_..., event->modifiers())`, never a literal `Qt::*Modifier`. Exceptions that stay: `== Qt::NoModifier` ("nothing held") and `Widget::on_frameListWidget_itemClicked()` (Shift is Qt's own ContiguousSelection key there; the layer lists' ExtendedSelection likewise). Code comments in `myview.cpp` name the default keys.
- `HELD_TABLE`'s `tools` bits mark actions read in the same gesture: two actions sharing a bit may not share a modifier (`HeldClashOf()`). A new action read together with another needs a common bit, or a user can make both fire at once.
- A tooltip or label names a key as `{name}` (`{undo}`, `{finish}`, `{addToSelection}`: the names of both tables), in a `.ui` or in code, never as literal text: `BindShortcutTexts()` fills the `toolTip` and `text` of all existing widgets once at the end of the `Widget` constructor's UI setup. A widget built later needs its own call.
- A row's `name` is the config.json key: never rename it. Changing a row's first default key drops the users' change of that action at the next start (by spec).
- Default keys must be unique across the table, `also` keys included: two actions on one key both stop working, and `ShortcutsFromJson()` only reverts users' keys, so it cannot fix a default clash.
- `ShortcutOf()` ignores extra held modifiers unless another action matches exactly (Del with Ctrl still held must work).
- `Widget::ReadJson()` loads shortcuts before its validity checks, so a config reset keeps them.

**Release** (`docs/ARCH_RELEASE.md`): `VERSION` in `SAM.pro` is the single source; it reaches the code
only through the generated `version.h` (`APP_VERSION`), never a `-D` define or a literal in a `.ui`.
The installer is per-user on purpose. Attach the installer to the GitHub release as `SAM-Setup.exe`.
Linux: `installer/build-appimage.sh` makes the AppImage, attached as `SAM-x86_64.AppImage`. Windows-only code
(`mfvideo`, the MP4 menu entry) stays behind `Q_OS_WIN`/`win32:`. AVI export is `MjpegAviWriter` (`src/avimjpeg.*`), written on the `ImageExport` thread, on every platform.
A non-Windows start copies `share/sam/content` into `Documents/SAM` with `SeedBundledContent()`. The script refuses to
build when a file in `AppDir/usr/lib` or `usr/plugins` matches no line of `installer/linux/bundled-libs-covered`: explicit paths,
never a wildcard (some Qt add-ons are GPL-only); a `source` line is an LGPL-2.1 library whose source goes into
`SAM-x86_64-LGPL-sources.tar`, a second release asset. Packaging tools are SHA-256-pinned: bumping one means re-checking the allowlist.
Bundled brush and pattern packs are third-party CC0/CC BY and stay outside SAM's license (verify a
license and add a NOTICE.md row before adding a pack).

## Conventions

- Comments should always be in english, if you find italian comments, translate them.
- Refactored/new code (from refactor Phase 1 on): plain, navigable C++ (no
  clever tricks), English Doxygen on every touched symbol — `@brief`/
  `@param`/`@return` in headers, `@details` (the symbol's relevance) in
  source files. See docs/REFACTOR_PLAN.md "Code style requirements".
- Naming (realized by docs/REFACTOR_PLAN.md Phase 7): variables — locals,
  parameters, member fields — are `snake_case`; functions and classes are
  `UpperPascalCase`. Exceptions, never renamed: Qt virtual overrides
  (`paint`, `boundingRect`, `mousePressEvent`, etc.), Designer auto-connect
  `on_<objectName>_<signalName>` slots and any `.ui` `objectName`, and
  macros/`#define` constants (`UPPER_SNAKE_CASE`, unchanged). When a name
  is shared across unrelated classes or shadows a real Qt method (Phase 7
  hit this with `scale`/`QGraphicsView::scale`, `rotate`/
  `QPainter::rotate`, `currentRow`/`QListWidget::currentRow`,
  `fileName`/`QFileInfo::fileName`), check every call site's receiver
  before renaming — a shared name doesn't mean a shared meaning.
- Terse, minimal-diff style (ponytail-lite even without the plugin active):
  no speculative abstractions, no unrequested refactors alongside a bug fix.
- Before adding a null/bounds check "just in case," trace actual callers
  (grep + read) to confirm the state is reachable — this codebase has
  several call sites where a value that *looks* nullable is actually
  guaranteed non-null a few lines up (e.g. `Frame::AddStickFigure()`
  unconditionally sets `current_stick_figure` before returning).

  


## Tests

`tests/tests.pro` is a standalone qmake QtTest project (characterization suite, `docs/REFACTOR_PLAN.md`
Phase 0). The slots share ONE animation and run in declaration order: a test that leaves the current
frame somewhere other than the last one breaks later tests that assume `AddFrame()` appends. It links the
model/undo/serialization sources directly and does NOT link `widget.cpp`/`mymainwindow.cpp`; the globals
those own are re-defined in `tests/test_globals.cpp`, and the fixture replicates the parts of `Widget`'s
constructor the model layer needs. Test helpers replicate UI handlers verbatim and cite the call site:
if a handler changes, update the helper. Real-mouse tests (`DrawViaRealMouseEvents` etc.) drive
`QTest::mouse*` through `MyView`'s overrides; `view->mapFromScene()` converts coordinates.

Build/run (Qt 6.6.1 MinGW 64-bit, shadow build dir):
```
qmake <repo>/tests/tests.pro && mingw32-make
release/tst_characterization.exe
```
- **After ADDING a test slot, run the moc target first**, or the stale metaobject is used and the new slot
  silently never runs: `mingw32-make -f Makefile.Release compiler_moc_source_make_all && mingw32-make -f Makefile.Release`
- **To prove a test fails without some code** (counterproof): patch, build, restore, then `sleep 1`
  THEN `touch` the file and rebuild (or `mingw32-make clean`). Timestamps have 1 s resolution, so a
  same-second patch/restore leaves the OLD object file and the suite reports a failure the source no
  longer explains.
- A slot that fills in a `uiItems.h` UI global (null in the test binary) must restore it to `nullptr`
  from a **destructor**, not at the end of the slot: a failing `QVERIFY` returns early and every later
  slot would segfault on the dangling global. See `Restore` in `ApplyingAGradientEnablesTheStyleCheckBoxes`.
- `QT_QPA_PLATFORM=offscreen` works but has an empty `QFontDatabase::families()`: font-dependent tests
  must skip (see `TextStickRendersTextAndPreviewSkeleton`).
- A test that frees sticks itself (`StickFigure::DeleteStick()`, `Weld()`) must remove them from
  `Frame::total_sticks` first, as the app paths do: the next `StoreUndo()` runs `UpdateFrameOrder()`, which
  writes `order` into every listed stick (heap corruption that crashes a LATER slot).
- A throwaway `MyView` replaces the global `stick_library_buffer` in its constructor and frees it in its
  destructor: save and restore the global from a destructor (see `ViewDestructorHandlesImageStickWithoutCrash`).
- The Debug test build run under gdb (`gdb -batch -ex run --args debug/tst_characterization.exe -o out.txt,txt`)
  is the use-after-free check here: the Windows debug heap traps writes to freed memory. MinGW has no ASan.

## Known unresolved items

- "Rescale animation" has a width-only scale-factor bug (non-uniform stretch instead of uniform
  best-fit): diagnosed, fix withheld pending a design decision.
- Frame/layer lists have no native bottom-to-top growth in Qt; scroll-to-latest was proposed, not built.
- `Animation::current_frame` is never persisted: loading a `.sam` always lands on frame 0. Open design
  question.
- `GradientDialog` can't read an existing gradient back into its controls (keeps the last one built).
  Upgrade: a `Seed(const QGradient&)` inverting `Gradient()`.
- A textured STROKE's opacity is written but never rendered (solid and gradient strokes are fine).
- `StickFigure::SetStepChildAsMaster()` has an unused local `oldParent` (harmless warning).
- A master change reverses sticks and inverts the tree without conjugating Stick Transforms, so
  transformed sticks on that chain jump (MULTILINE excepted: its drawn ends are carried across).
- Transform scale/flips aren't in the texture arrow's unit/angle, and don't scale a LINE's pen or a
  MULTILINE's vertex widths. Stick handles stay on the skeleton under any transform. The foreign
  `.stk`/`.nodes` exporters ignore transforms except where already in the geometry they read.
- An `ObjectMode` gradient's bounding box stays axis-aligned, so a follow-the-stick gradient stretches
  slightly when the stick rotates (`ObjectGradientTurn()` `ponytail:`; upgrade: a LogicalMode gradient
  built from the stick's endpoints).
- The texture arrow's anchor jumps to the mirror side when a tip drag crosses the stick's direction
  (deliberate; a fixed side has an ungrabbable tip at one scale).
- A brush border is stamped at scene scale, so a dab is resampled when zoomed in or exported larger.
- Tiling is fill-only: a stroke texture always repeats.
- Vector layer thumbnails (`VectorShapeIcon`) ignore brush borders, texture placement and masks.
- `ShapeAt()` ignores masks (a masked-away area is still clickable).
- MULTILINE -> VECTOR converts to an empty vector stick (the vertex tree with per-vertex widths has no single-shape equivalent).
- FREEHAND -> IMAGE takes the rest-pose composite: a posed morph rig is not baked.
- `.stk`/`.nodes` export a vector stick as a plain segment.
- Layer/frame thumbnails and onion skins ignore layer options; a drag inside a layer with effects, and zoom, recompose the layer per change (idle repaints and scroll are cached), bounded by the viewport size; "Fast move" avoids it during drags. Zoomed in, a stick wholly outside the viewport is culled, so its shadow/glow does not reach into the viewport edge; scrolling over a layer larger than the viewport shows the new strip without effects for one repaint. A group's BSP rect stays stale while it is on screen, so a partial repaint can miss it where the layer moved to.

- Measured perf follow-ups not done: `UpdateBr()` mode 1 unions old+new rect so a bounding rect grows during a drag (and vector pen hover); parallel PREVIEW render in `ImageExport`. `QGraphicsScene::NoIndex` on the throwaway render scenes was measured at 6.6% and not applied.
- A jittered brush border on a cached stick (`SyncCacheMode()`) re-randomizes only when re-rendered, not on every repaint.

## Tooling

Don't trust tokensave's dead-code, inheritance, god-class or "no callers" results here: Qt moc,
`connect()` and Designer auto-connect wiring is invisible to the graph (verified on v7.15.0:
`Widget::on_PlayButton_clicked` shows zero callers). Lifetime and serialization bug hunts need
hand-tracing with Read/Grep.
