### The VECTOR stick

`StickData::VECTOR` (tool `DRAWVECTOR`, both 30 — the tool-id == stick-type
convention; 26-29 were taken) is a stick that carries a stack of Bezier
**shapes**, each with its own fill and stroke, like layers in a vector editor.
The toolbar button is `drawVectorBtn` (`ui/widget.ui`, icons
`resources/addvector_0000{1,2,3}.png`, generated in the style of the other
draw-tool icons). Drawing is two clicks (origin, free end) like every type; the
2-click preview is the skeleton, which `paint()` draws only while no shape is
visible. Everything after that is shapes, edited in a modal "vector draw mode".

### Data: shapes are values

`StickData::vector_shapes` is a `QList<VectorShape>`; `VectorNode` (`pos`,
`in_handle`, `out_handle`, `smooth`) and `VectorShape` (`name`, `visible`,
`closed`, `nodes`, `pen`, `brush`, `brush_follows_stick`, `texture_tiled`,
`stroke_brush`, `depth_offset`, `mask`, `mask_inverted`) are plain value types in `vectorshape.h`. The paint fields have
`StickData`'s names and meaning on purpose: that is what lets the whole
fill/stroke machinery be reused per shape (see Rendering). **Handles are OFFSETS
from `pos`**, not points, so moving an anchor needs no handle bookkeeping and a
transform maps them through the linear part only (`MapShape()`). List index is
drawing order within one depth, last on top (see Per-shape depth).

Coordinates are normalized stick-local through `StickData::PolygonTransform()`,
exactly like POLYGON, so shapes follow, rotate and scale with the stick and its
Stick Transform. Value semantics mean there are **no ownership rules**: delete,
`Clone()`, undo snapshots and the clipboard all just copy, and textures are
copy-on-write. The one trap is that `CopyFrom()` is hand-written and must copy
`vector_shapes`; `VectorStickRoundTrip` fails without that line (counterproof
done).

Free functions in `vectorshape.cpp`: `VectorPath()` (a `cubicTo` where a segment
has a handle, a `lineTo` when both inner handles are zero, plus the closing
segment), `MapNode()`, `MapShape()`, `VectorShapesCompatible()`, `ShapeAt()` (topmost visible
shape hit by area or by outline, the outline widened by the pick radius) 
`StrokeBrushFor()` (shared with `StickData::StrokeBrush()`), and the mask
helpers `RemoveVectorShape()`, `ReorderVectorShape()` and `MaskChainReaches()`
(see Masks). These three are templates over the layer type, shared with FREEHAND layers
(`ARCH_FREEHAND_LAYERS.md`), as are `MaskChangeAllowed()` (the check behind
`SetVectorShapeMask()`), `KeepCopiedMasks()` (copy-time remap), `BreakBadMasks()` (load-time
repair) and `CutByMask(QImage&, mask, inverted, QPoint offset = QPoint())` used by `MaskedShapeImage()` (no
offset there: same-size images; the offset is for FREEHAND layers, see `ARCH_FREEHAND_LAYERS.md`).

### Serialization

`StickData::CURRENT_VERSION` went 10 to 11. VECTOR sits in the type-gated `img_*`
block (`PolygonTransform()` reads `img_offset`/`img_angle_offset`) and then
`WriteVectorShapes()` follows with its OWN `qint32` `VECTOR_SHAPES_VERSION` (3, `= VECTOR_SHAPES_MASK`, from the enum
`StickData::VectorShapesFormat`: `VECTOR_SHAPES_BASE` 1, `VECTOR_SHAPES_DEPTH` 2,
`VECTOR_SHAPES_MASK` 3; the read gates compare against these names, never bare
numbers; newer is refused through `RejectNewerVersion()`), a `qint32` count, and per shape
name/visible/closed, the nodes, then pen, brush and stroke-brush tip. Format 2
appends a `double` `depth_offset` at the END of each shape and the
`vector_depth_enabled` bool AFTER the last shape, so the head of the block
(version, count, first shape) is unchanged. Format 3 appends a `qint32` `mask`
and the `bool` `mask_inverted` after each shape's `depth_offset`; the trailing
bool is unchanged. Formats 1 and 2 still load (offsets 0, switch off, no masks).
`StickData::CURRENT_VERSION` stays 11. `ReadVectorShapes()` sanitizes after
reading: a mask out of range, naming its own shape or closing a loop
(`MaskChainReaches()`) becomes `NO_MASK`, so the paint recursion always ends. `WriteVectorShapes()`/`ReadVectorShapes()` take the `StickData`,
not just the list, for that bool. Those go
through the SAME file-static image-table helpers as the stick record
(`WriteRecordPen`/`Brush`/`Image`), so a `.sam` v3 dedupes shape textures;
`WriteStrokeBrush`/`ReadStrokeBrush` were factored out of the stick record for
this. `VectorStickRoundTrip` pins it.

### Rendering: the `paint_shape` seam

The VECTOR branch of `paint()` draws in SCENE coordinates (it is in
`PainterIsLocalFor()`'s scene list). Rather than duplicate the fill/stroke code,
`StickGraphicsItem::paint_shape` (a `const VectorShape*`) is set while one shape
is painted, and the accessors `PaintFollowsStick()`, `PaintTiled()` and
`PaintStrokeBrush()` answer for the shape or for the stick. `AlignBrush()`,
`TextureToScene()`, `SingleInstancePath()`, `FillAndStroke()` and
`StrokeWithBrush()` read through them. **A helper that reads
`data->brush_follows_stick`, `texture_tiled` or `stroke_brush` directly silently
paints every shape with the stick's flags.** `VectorShapesRenderPerShapePaintInLayerOrder`
is the pin: making `PaintTiled()` return the stick's flag fails it (counterproof
done).

Onion skins grey the shape pen. `ConstructBr()` unions anchors, handle tips and
the drawing preview. The edit overlay `PaintVectorOverlay()` (anchor squares,
handles of selected anchors and of the shape being drawn, a dashed
next-segment preview) is live UI only and never reaches a render. Rotate,
Manipulate, `PreviewDrawing` and `SolveIkChain` `img_angle` lists, and `Scale()`
(shape pen widths), include VECTOR. A master change re-anchors anchors AND
handle tips (`CaptureVertexScenePositions()`/`ReanchorVertexScenePositions()`),
pinned by `ChangeMasterKeepsVectorShape`.

### Per-shape depth

**`StickGraphicsItem::SyncShapeLayers()` is the ONLY code that creates,
destroys or adds a `VectorShapeLayerItem` to a scene, and every paint path for
shapes must go through `PaintVectorShapes()`.** Never assume one scene item per
stick.

`VectorShape::depth_offset` (default 0) is the shape's depth as an OFFSET from
the owning stick's `z`; 0 is the stick's own plane. `StickData::
vector_depth_enabled` (default false) is the per-stick switch. Off: every shape
is drawn at the stick's z in layer order, and the offsets are ignored but kept.
On: a shape is drawn at `StickData::VectorShapeDepth(i)` = `z + depth_offset`, a
frame-wide depth, so it can show in front of or behind OTHER sticks; shapes
sharing a depth keep their layer order. It is an offset on purpose: whatever
moves the stick's z (the Depth tab buttons, `StickFigure::UpdateZ()` on a layer
reorder, inbetweens) carries the shapes along with no extra code, and "reset"
is all offsets = 0. `CopyFrom()` copies the switch; `ShapeAt()` walks the shapes
in drawing order (layer order stable-sorted by `VectorShapeDepth()`).

A `QGraphicsItem` has one z, so a shape at another depth cannot be painted by
its stick's item. `VectorShapeLayerItem` (`stick.h`/`stick.cpp`) is a top-level
helper at `z + depth_offset`, one per DISTINCT non-zero offset in use. It paints
through its owner, `StickGraphicsItem::PaintVectorShapes(painter, layer)`
(`layer == nullptr` is the stick's own item painting the offset-0 shapes), holds
no data, takes no mouse input (`setAcceptedMouseButtons(Qt::NoButton)`) and
reports the owner's bounding rect. `StickGraphicsItem::shape_layers` owns them.
The class also serves FREEHAND layers: `paint()` dispatches to `PaintFreehandLayers()` for a
FREEHAND owner (`ARCH_FREEHAND_LAYERS.md`).

`SyncShapeLayers()` runs from `itemChange(ItemSceneHasChanged)` and from
`Refresh()`, so the layers follow their view into every scene
(`Frame::Refresh()`, `MoveToFrame()`, `AttachView()` and the throwaway render
scenes of icons, onion skins and `ImageExport`) with no call site knowing they
exist. Ownership: `~StickGraphicsItem()` nulls each layer's `owner` then deletes
it; `~VectorShapeLayerItem()` removes itself from `owner->shape_layers` when the
owner is still set (a scene being cleared may destroy the layer first).
`SceneRemover()` skips items that already left the scene. `ShapeLayer(shape)`
matches a shape to its layer by the STORED offset (exact equality on the same
stored number, never on a computed depth); a shape whose layer does not exist
yet is painted by the stick's own item rather than not at all.

`SyncShapeLayers()` also calls `setZValue(data->z)` on the stick's own view.
One-shot render scenes (icons, onion skins, exports) used to apply z only inside
the first `paint()`, too late for that render, so they stacked by insertion
order; they now stack by depth like the live canvas. A shape layer's depth only
means something against the other sticks' z, hence this. The edit overlay
`PaintVectorOverlay()` is painted by `TopShapeLayer()` (the layer with the
greatest positive offset) when there is one, else by the stick's own item, so a
raised shape cannot cover its own anchors.

Interaction: `MyView::SetVectorDepthEnabled(bool)`,
`SetVectorShapeDepth(const QList<int>&, double)` and `ResetVectorShapeDepths()`
are one undo step each (the reset takes none when every offset is already 0).
Each ends with `VectorEdited()` then `Frame::Refresh()`, like the stick Depth
buttons: that re-adds the frame's views in `total_sticks` order, so a new layer
tying with another stick's depth stacks right after its own stick, not last in
the scene. `SetVectorShapeDepth()` takes an ABSOLUTE depth, clamps it to
`MINDEPTH..MAXDEPTH` and stores `depth - z`; an offset under 0.005 in magnitude
snaps to 0 (the spin box has two decimals and z is often float-rounded, such as
1.0099999), so typing the stick's own depth puts the shape back in layer order.
`VectorShapeDepthInterleavesWithOtherSticks` pins render order against another
stick (raised, lowered, shared depth, switch off), one-shot scenes stacking by
z, stream and `Clone()` round trip, `ShapeAt()` order, and on the live canvas
the undo steps and the helper items' presence in the scene (also after an
undo). No counterproof was done for it.

### Masks

`VectorShape::mask` (default `VectorShape::NO_MASK`, a `static constexpr qint32`
of -1) is the INDEX, in the same stick's `vector_shapes`, of the shape that masks
this one; `mask_inverted` (default false) flips the effect. Not inverted: the
shape turns transparent where the mask is (its alpha times `1 - mask alpha`,
pixel by pixel). Inverted: it shows only where the mask is (alpha times mask
alpha). A HIDDEN mask still masks: visibility only decides whether the mask
itself is painted. Masks compound: a mask that is itself masked cuts with what is
left of it after its own mask.

Invariant: a mask is never the shape itself nor part of a loop.
`MaskChainReaches(shapes, from, target)` is the loop test (true when following
masks from `from`, itself included, reaches `target`). Because a mask is an
index, **every removal or reorder of `vector_shapes` must go through
`RemoveVectorShape(shapes, index)` (clears the masks naming the removed shape,
their inversion too, and shifts higher indices down) or
`ReorderVectorShape(shapes, from, to)` (a `QList::move` with the masks following
their shapes).** Current callers: `EndVectorShape()`, `DeleteSelectedVectorNodes()`,
`DeleteVectorShapes()` (the panel Delete; a shape whose mask was deleted is left
unmasked) and `MoveVectorShape()`.

Rendering: `PaintVectorShapes()` loops by index. An unmasked shape is painted by
`PaintShape(painter, index)` (the `paint_shape` seam plus `FillAndStroke()`). A
masked one is composed OFFSCREEN by `MaskedShapeImage(index, to_image, size, dpr,
hints, depth)`: the shape alone into a transparent `Format_ARGB32_Premultiplied`
image at the target painter's device resolution (combined transform, device pixel
ratio, render hints), then the mask's own `MaskedShapeImage()` (recursive, hence
the compounding) drawn over it with `CompositionMode_DestinationOut` (normal) or
`DestinationIn` (inverted). The area is `boundingRect()` mapped to the device and
intersected with `painter->viewport()`; the result is drawn back 1:1 after
`resetTransform()` (the clip is kept, it lives in device space). `depth`, starting
at the shape count, bounds the recursion even over a loop. ponytail: one or more
viewport-sized images per masked shape on every paint; cache on the view if a
crowded frame drags. (Done: see "Masked shape cache" below.)

*Masked shape cache*: `StickGraphicsItem::CachedMaskedShape()` keeps each masked shape's composed
image per view (`masked_cache`). The key is compared by VALUE: the whole `vector_shapes` list
(through `VectorShape::operator==`, `VectorNode::operator==`, `BrushStroke::operator==`), the
`PolygonTransform()`, the stick's local frame, the device transform, area, dpr, hints,
`onion_render` and the scene rect. Only images <= 4 Mpx are kept. **A field added to
`VectorShape`, `VectorNode` or `BrushStroke` must be added to its `operator==`, or a masked shape
keeps a stale image.** At paint time the entry of a shape that is no longer masked, and entries whose
index is past the end of the list (deleted shape), are dropped (`DropCacheEntriesFrom()`). The cache
is freed in `itemChange()` when the view leaves its scene. 3 masked
sticks: 4.04 -> 0.19 ms. Pinned by `MaskedVectorShapeCacheFollowsShapesAndZoom`.

Every image/video export, icon and onion skin renders through
`QGraphicsScene::render()` into `paint()`, so they show masks with no extra code.
The foreign `.stk`/`.nodes` exporters still write a vector stick as a plain
segment. `Clone()`/`CopyFrom()`, undo snapshots and the library carry masks by
value.

Interaction: `MyView::SetVectorShapeMask(index, mask, inverted)` is one undo step
and ends with `VectorEdited()`. It returns false, with no step, for no vector
stick, an index out of range, unchanged settings, or a mask that would close a
loop; no mask forces `inverted` to false.

v1 limits: the layer thumbnails (`VectorShapeIcon`) ignore masks, and `ShapeAt()`
hit-tests geometry, so a fully masked-away area is still clickable by the buckets
and the Transform tool. `VectorShapeMasksCutCompoundAndFollowEdits` pins the
normal/inverted cut with a hidden mask, a half-opaque mask giving half alpha,
compounding, `MaskChainReaches()`, `ReorderVectorShape()` bookkeeping, the stream
and `Clone()` round trip, a loop broken on load (and rendering a loop still
ending), and on the live canvas `SetVectorShapeMask()` (undo steps; loop, self and
unchanged refused), `MoveVectorShape()`, copy/paste remapping, delete clearing the
mask and the undo of that delete. No counterproof was done for it.

### Interaction (`myview.cpp`, end of file)

`MyView::vector_tool` (`VectorTool`: `VT_NONE`, `VT_PEN`, `VT_LASSO`, `VT_FILL`,
`VT_STROKE`, `VT_TRANSFORM`, `VT_MAGNET`, `VT_SMUDGE`, `VT_FILL_STROKE` (both buckets in one click), `VT_RECT`/`VT_ELLIPSE`
(drag a box: `VG_SHAPE` adds a closed shape at the drag threshold, one undo step, with
`NewVectorShape()`'s Style paint, and rebuilds its anchors from the box on every move); `VT_PEN` is "vector draw mode"; `VT_MORPH_ADD`/`VT_MORPH_MOVE`/`VT_MORPH_EDIT` are appended and act on FREEHAND sticks, see `ARCH_MORPH.md`) is modal like draw mode:
`VectorMousePress/Move/Release/KeyPress` run before the tool switch. **No
`StickData*` is stored**: `VectorStick()` re-derives the current stick on every
use (the `PolySessionStick()` rule), and gesture state is indices
(`vec_drawing_shape`, `vec_edit_shape/node/side`) re-checked against the stick.
Every gesture must name its shape and anchor: `VectorEditPress` once left
`vec_edit_shape` unset for an anchor press, a stale index from a previous stick
made the move gesture abort.

Pen: a click is a corner anchor, click+drag a smooth anchor with symmetric
handles, a click within the pick radius of the first anchor (shape has >= 2)
closes, a right click ends an open shape, and the next click starts a new top
shape with the current paint (`my_pen`/`my_brush`/...). One `StoreUndo()` per
anchor, the placing drag takes none. `EndVectorShape()` drops a one-anchor shape.

`VectorPenStartOnShape()` checks the FIRST click of a pen shape (nothing being drawn)
before any undo step. On an end anchor of a visible open shape the pen continues that
shape: a click on the first anchor reverses the node list and swaps each node's in/out
handles (one undo step; the picture is unchanged) so the pen always appends; a click on
the last anchor takes no undo step. A click on any other anchor (a middle one, or one of
a closed shape) starts a new shape as before. Otherwise, on the outline of a SELECTED
shape (the current layer `CurrentVectorShape()`, or any shape with a selected anchor) a
new anchor is inserted there as one undo step and becomes the only selected anchor: the
segment is split with de Casteljau so the path is unchanged, and a straight segment
(both inner handles null) stays straight. ponytail: the outline is hit by sampling each
segment 32 times. A drag from the inserting press moves the new anchor (`VG_MOVE`) inside
the insertion's undo step (`vec_undo_taken` makes `VectorMouseMove()` skip the threshold
snapshot, as for `VG_PLACE`; it is reset at every left press); no drag follows a continued
shape. `VectorPenContinuesAndSplitsShapes` pins it.

The mode is entered by `DrawCmd()`'s 2nd click for `DRAWVECTOR` and by the
panel's pen button. It is left by Esc, Enter, a double click, `SetTool()`
(`ChangeTool`), a REAL frame change, and `ExitDrawMode()`, which calls
`ExitVectorMode()`, so every existing "end the drawing session" call site ends
vector mode too. `MoveToFrame()` exits only when the frame differs: undo/redo
goes through `MoveToFrame(current)` and must keep the mode.

Editing: Ctrl+press on a selected vector stick (selection tools NOTOOL/CLAMP/
DISPLACE, or any vector tool) picks handles of selected anchors first, then the
nearest anchor; Shift adds it (a selected one stays selected), Alt takes a selected one
out, leaving the rest, and neither drops the selection on a miss. A drag moves the selected anchors (handles follow,
being offsets). A handle drag keeps a smooth anchor's opposite handle collinear
at its own length, Alt breaks it to a corner. `StoreUndo()` is deferred to the
drag threshold, so a click leaves no empty step. A consumed press clears
`is_pressed` so no tool drag starts, and a double click outside pen mode is
treated as the press it replaces (re-grabbing an anchor quickly is a double
click to Qt). The lasso (`VT_LASSO`, drawn in `drawForeground()`) ends in
`LassoSelectVectorNodes()`. Rectangle select (`VT_RECT_SELECT`, the freehand panel's
`36_rectangle_selection` icon) is the same `VG_LASSO` gesture: each move replaces `vec_lasso`
with the closed box from `vec_press_scene` to the cursor, so the trace, release and selection
code are shared. `VectorRectSelectPicksAnchorsInTheBox` pins it. Delete runs `DeleteSelectedVectorNodes()` first (one
undo step, shapes left with < 2 anchors go), then the old vertex/stick deletion.

The panel's "Sharp / Curved" button runs `ToggleVectorNodeCurves()` on the selected
anchors as one undo step. An anchor is curved when it has a handle; a selection with
any sharp anchor becomes all curved, otherwise all sharp. Curved handles are the
Catmull-Rom tangent `(next - prev) / 6`, symmetric, `smooth = true`, computed in
stick-local space (affine-invariant); an end of an open shape gets no handle on its
missing side. Sharp clears both handles and `smooth`. Pinned by the same test.

**The Transform tool** (`VT_TRANSFORM`) has no selection of its own: it works on the
anchor selection, so a "selected shape" is a shape with every anchor selected, and
whatever the lasso or a Ctrl+click picked is what it transforms. `VectorTransformPress()`
gives a press to the first of: a box handle; an anchor or shown curve handle
(`VectorEditPress()`'s rules); a shape (`ShapeAt()`: all its anchors, Shift adds or
removes it; a shape that already has selected anchors keeps the selection so the drag
moves it, and a release without a drag then takes the whole shape, `vec_click_shape`);
empty canvas, a lasso. A drag on the selection is the ordinary `VG_MOVE`. The box
(`VectorSelectionBox()`: the anchors plus the exact extent of every curve between two
selected neighbours) is drawn in `drawForeground()` with `DrawTransformHandles()` and
`BoxHandles()`, shared with the figure box; its squares come BEFORE the anchors (a corner
often sits on one), and Ctrl+click still picks that anchor. `VG_SCALE` fixes the opposite
handle (a side handle scales its own axis, past it mirrors, Shift on a corner keeps the
proportions); `VG_ROTATE` turns about the box centre (Shift: 15° steps).
`VectorGestureTransform()` builds the scene map, `ApplyVectorTransform()` conjugates it
through `PolygonTransform()` and maps every selected node from `vec_shapes0`, the
shapes latched at press, through `MapNode()` (handles by the linear part): the whole drag
is re-applied each move, so nothing drifts. The undo snapshot waits for the drag threshold
as everywhere here. Since the box lives in the foreground, `VectorEdited()`, the presses,
the moves, the release and `undo_stack` `indexChanged` repaint the viewport while the tool
is active. `VectorTransformToolSelectsMovesScalesAndTurns` pins it.

**The Magnet tool** (`VT_MAGNET`, gesture `VG_MAGNET`; appended after `VT_RECT_SELECT`) is a grab-and-pull on
the drag. The press stores `vec_press_scene` and `vec_shapes0` (the press snapshot the Transform tool's
`VG_SCALE`/`VG_ROTATE` use); every mouse move with the left button calls `MyView::VectorMagnetStep(coord)`,
which first resets the current shape's nodes to `vec_shapes0`, then moves them by the WHOLE drag: an anchor
at distance d < R from the PRESS point goes to `at + drag*weight`, `weight = (1 - (d/R)^2)^2`, so the one
under the press follows the cursor, farther ones less, none past R. Nothing compounds, holding still changes
nothing and nothing gathers into a point (a timer-driven pull did). It affects only the CURRENT shape
(`CurrentVectorShape()`, visible); handles are offsets so they ride along and keep their length. Undo:
`vec_needs_undo` is set at press and the first step that really moves an anchor takes the one `StoreUndo()`,
so a press with nothing in reach (or held still) leaves no empty step; release ends with `VectorEdited()` when
something moved. Ctrl+press still edits anchors. `MyView::vector_magnet_strength` (0..100 %, default 50) and
`vector_magnet_radius` (5..500, default 60) are in SCREEN pixels, converted like the pick radius. ponytail: no
reach circle is drawn. `VectorMagnetDragsTheCurrentShapesAnchorsWithFalloff` pins it. The step itself is
`MyView::MoveCurrentShapeNodes(centre, radius_px, core, move)`, shared with the smudge: current visible shape,
screen-pixel radius, weight `(1 - t^2)^2` beyond the `core` fraction (that is `CoreFalloff()`, `morphrig.h`;
the magnet passes 0 as core and the PRESS point as centre), lazy undo, scene space through
`PolygonTransform()`.

**The Smudge tool** (`VT_SMUDGE`, after `VT_MAGNET`; gesture `VG_SMUDGE`) uses the FREEHAND brush: size =
diameter in SCREEN pixels (radius = size/2, converted like the pick radius), hardness = the full-weight core
of the radius, then the weight falls as `(1 - t^2)^2` to 0 at the rim; opacity = the intensity (100 % = an
anchor in the core follows the cursor exactly). Tip shape, spacing, jitter and pressure are not used. Every
mouse move of the drag is a step, `MyView::VectorSmudgeStep(from, to)`: anchors of the CURRENT visible shape,
weighted around `from` (the segment start), move by `(to - from) * opacity * weight`; handles ride along.
Undo as the magnet: `vec_needs_undo` at press, the first step that moves an anchor takes the one
`StoreUndo()`, a drag that moves nothing leaves no step. Ctrl+press still edits anchors.
`VectorSmudgeDragsAnchorsUnderTheBrush` pins it (no counterproof).

The selection (`selected_vector_nodes`, a `QSet<QPair<shape,node>>`) lives on the
view and is cleared by `Animation::SwitchVectorStick()` whenever the current stick
changes (all three `UpdateSelection` overloads), by `DeselectAllVertices()` (tool
switches, plain clicks) and on a real frame change. `DrawVectorViaRealMouseEvents`
and `VectorNodeEditingLassoAndDelete` pin the gestures.

### Current shape and the Style column

`Animation::vector_shape_row` is the current shape (selection state, clamped by
`CurrentVectorShape()`); `SwitchVectorStick()` points it at the new stick's top
shape. `StickData::Paint(shape_index)` returns a `PaintRef` of pointers (pen,
brush, follows, tiled): the current shape's for a VECTOR stick, the stick's
otherwise. `UpdateStyleControls()` echo, `Widget::SetPaintOpacity` live edit and
the Texture-follows/Tile check boxes all go through it. `SetGraphics()` (Apply)
goes through `ApplyStyleToStick()`: the stick fields always, plus the current
shape (single Apply) or every shape ("all"). The buckets use `BucketVectorShape()`
(via `ShapeAt()`) and `ApplyStyleToShape()` (fill: brush/follows/tiled; stroke:
`CopyPenPaint()` + width + border brush), one undo step each.
`VectorStyleTargetsTheCurrentShape` pins it. The texture arrow goes through `Paint()` too
(`MyView::ArrowPaint()`): it aims the current shape, and is off when there is none. It can be
dragged with the selection tool and with VT_TRANSFORM, where it comes after the box and the
anchors (`TextureArrowEditsTheCurrentVectorShape`).

### Panel, clipboard, inbetweens

`Widget::BuildVectorPanel()` builds the code-built `advanced_vector_tab` ("Vector
Shapes", inserted by `Animation::UpdateTab`). Its layer section (list, buttons, mask row, depth
controls) is `BuildLayerSection<Layer>()` in `widget.cpp`, shared with the freehand draw panel;
the description below applies to both. The tool buttons are not in the tab but in
`vectorToolPalette` next to the Draw Tools group (`ARCH_STYLE_PAINT.md`), in a NON-exclusive
`QButtonGroup` (so "no tool" is possible, synced by `VectorToolChanged`), and a
layer `QListWidget` listing the TOP shape first (row `r` = shape `count-1-r`)
with a check box for visibility, an editable name, a 32px thumbnail
(`VectorShapeIcon`, plain `QPainter`) and one row of icon buttons: Delete/Up/Down/Copy/Paste/Flip H/Flip V.
The flips run `MyView::FlipVectorShapes(indices, horizontal)`: one undo step that mirrors the
selected rows together on SCREEN (about their joint scene bounding-box centre, conjugated
through `PolygonTransform()` like `ApplyVectorTransform()`), handles via `MapNode()`. Textures
and masks are not mirrored. `FlipVectorShapesMirrorsOnScreen` pins it.
`refresh_vector_panel` (`uiItems.h`, null in tests) is rebuilt on
`VectorShapesChanged` and on `undo_stack` `indexChanged`. **Both connections are
QUEUED**: a rename or visibility edit fires from inside the list's own
`itemChanged`, and rebuilding there deletes the item being reported.
Both tool palettes (vector and freehand) use 36x36 `:/resources/36_*.png`
icons shown 1:1 in 42x42 buttons (smaller when space is short); `ToolButtonStyle` (`toolpalette.h`, shared with the panels' small
icon buttons) draws the hover/pressed/checked look, so each tool needs one image only. The magnet button
(`vectorMagnetBtn`, the tenth in the palette) is created LAST, with its option row, so samctl `Class[i]`
addresses do not shift. Its option row `vectorMagnetOptions` ("Intensity" `vectorMagnetStrength`, "Radius"
`vectorMagnetRadius`) shows only while `vector_tool == VT_MAGNET`, synced on `VectorToolChanged`, so every
exit (Esc, Enter, its button, another tool, a real frame change, `ExitDrawMode()`) hides it.
The smudge button (`vectorSmudgeBtn`, `36_smudge` icon, the eleventh in the palette) and its row `vectorSmudgeOptions`
("Size" `vectorSmudgeSize`, 1..500 px; "Opacity" `vectorSmudgeOpacity`, 0..100 %) work the same way, on the
same `VectorToolChanged` connection. The spin boxes write the FREEHAND brush's own state
(`draw_brush_size`, `draw_brush_opacity`), so both panels share one brush: the vector row re-reads them on
every `VectorToolChanged`, the draw panel re-syncs its controls on `DrawModeChanged`. Both vector tools and
the freehand wand/smudge/blur/magnet are built by the file-static `AddToolWithOptions()` in `widget.cpp`
(button + hidden option row, created last for the samctl addresses).

Below the layer buttons, before the depth controls, is the mask row: a "Mask" label,
a `QComboBox` and an "Invert" check box. The combo lists "None" then the stick's
other shapes, front first like the rows; shapes the current one already masks
(directly or through a chain) are listed but disabled, since picking them would
close a loop. It echoes the CURRENT shape (`Animation::CurrentVectorShape()`),
refilled by `refresh_vector_panel` and on every `currentRowChanged` of the layer
list. Invert is enabled only when a mask is set. Both controls call
`SetVectorShapeMask()` with the pair, so each edit is one undo step. A masked
row's tooltip says "Masked by <name>" or "Shown only inside <name>" (joined with
the "Depth N" line when per-shape depth is on).

Below that are the depth controls: the check box "Own depth per
shape" (off by default; it enables the rest), a slider and spin box with the
range and resolution of the stick Depth tab's `depthSlider`/`depthSpinbox`
(0..99.99, two decimals, slider x100) that only hold a value, then two icon
buttons at the end of the slider row: "Set depth" (applies it to the SELECTED
shapes) and "Reset depths" (all offsets to 0; the switch stays on). `refresh_vector_panel` echoes the switch, enables the
controls, shows the current shape's depth in the spin box and puts "Depth N" in
each row's tooltip.

`MyView::vector_clipboard` is a `QList<VectorShape>` in SCENE space (`MapShape`
through the source stick's `PolygonTransform()`). Paste maps through the target's
inverse, appends on top, leaves the buffer (repeatable, survives frame changes)
and keeps widths absolute. `depth_offset` is copied with the shape (value copy);
a shape drawn with the pen starts at offset 0. A mask is kept by `CopyVectorShapes()`
only when the mask shape is copied too, re-expressed as that shape's place in the
buffer (otherwise `NO_MASK`, not inverted); `PasteVectorShapes()` offsets buffer
masks by the index of the first pasted shape, so a pasted block keeps its internal
masks. There are no Ctrl+C/V shortcuts,
the app has none.

`GenerateInbetweens()` refuses (no change, no undo step, an explanatory message)
unless `VectorShapesCompatible()`: same shape count, and per shape the same anchor
count and open/closed. `InterpolateStickData` blends anchors, both handles, pen
width, `depth_offset` and solid colours only (masks are left alone: the generated
frames take the base frame's), and guards on compatibility too. Disabling the check
fails `VectorBucketCopyPasteAndInbetween` (counterproof done).

`ConvertStick()` clears `vector_shapes` and the anchor selection. VECTOR is a "Convert to"
target (combo item "Vector", last in `widget.cpp`): LINE and POLYGON keep what is drawn as ONE
shape layer with the stick's `pen`, `brush_follows_stick`, `texture_tiled` and `stroke_brush`. A
POLYGON's shape takes the stick's `brush` and is closed; a LINE's shape ("Line") is open with
`Qt::NoBrush`. The file-static `PathNodes()` (`myview.cpp`) builds the outline in SCENE space
(LINE: `DrawnLine()`; POLYGON: `CurvedPath()` over the scene vertices, now a free function declared
in `stick.h`, so a rounded corner measured on screen comes out exact: two anchors whose handles are
the quadratic's control points as cubic), then `MapShape()` maps it into the new frame through the
inverse of the new `PolygonTransform()`. `Animation::vector_shape_row` is set to 0.
TEXT becomes one closed, unstroked shape per glyph ("Letter N"), filled with the pen colour: the outlines
come from `TextGlyphOutlines()` (`stick.cpp`, the same `LayoutText()`/`TextFrame()` as `paint()`; underline
and strike-out are not glyphs and are dropped). FREEHAND becomes one such shape per colour ("Colour N",
largest first = bottom) traced from the composite `stick_img` through `FreehandGridToScene()`:
`TracedShapes()` picks up to 16 colours (most used 4-bit-per-channel bins, near duplicates skipped,
alpha < 128 left out), `TraceLabelLoops()` walks the pixel edges, `SimplifyLoop()` is Douglas-Peucker at
1 grid px, specks under 2 px² are dropped. A shape is ONE contour, so `AddFilledShape()` splices every
subpath (holes, separate parts, a glyph's counters) into it with `BridgeLoop()`: a zero-width cut walked
there and back, invisible under the odd-even fill of `VectorPath()` but drawn by a stroke, hence
`Qt::NoPen`. Known limits: straight segments only, hairline gaps between touching colours, a font with
overlapping contours shows the overlap as a hole (odd-even). Any other type (IMAGE and MULTILINE
included) converts to an empty VECTOR stick: skeleton shown, vector mode not entered.
`ConvertStickKeepsPixelsAndOutlines` pins it. The foreign `.stk`/`.nodes` exporters write a vector stick as a
plain segment (default branch).
