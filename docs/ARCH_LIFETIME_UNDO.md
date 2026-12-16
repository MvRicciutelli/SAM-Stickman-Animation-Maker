## The flag-guard system (read this before touching lifetime/serialization code)

Historically, six global booleans gated whether a `StickFigure`/`Frame`/
`stick` under construction or destruction was "live" (attached to the real
scene/UI) or "scratch" (an invisible buffer that must not touch the scene
or UI widgets): `undoFlag`, `copyFlag`, `libFlag`, `loadingAnimationFlag`,
`clearUndoFlag`, `switchFrameFlag`. This was the single most bug-dense
subsystem in the codebase.

**All six flags are gone.** `copyFlag`, `libFlag`, `clearUndoFlag`,
`loadingAnimationFlag` had zero remaining declarations or assignments once
Phase 2b turned every scratch object into pure data — a `StickFigureData`
has no scene, no list widget, no icon to guard, so there was nothing left
for those flags to disambiguate. `switchFrameFlag` (Phase 2c) turned out
to already be unreachable dead state after Phase 2b (its only set-site no
longer wrapped any call that reads it). `undoFlag` (Phase 4 follow-up) was
the last: it guarded a double-free between `Frame::ClearFrame()` and
`StickFigure::~StickFigure()`, both of which thought they owned stick
cleanup. Fixed at the root instead of guarded: `~StickFigure()` now
unconditionally owns cleanup (removes each stick from the scene, deletes it — no flag needed since every
remaining `StickFigure` is guaranteed live post-Phase-2b), and
`ClearFrame()` no longer duplicates that work — it's a plain
`qDeleteAll(stick_figures)`. Fixing this also closed a real, pre-existing
leak: undoing an add-frame (or redoing a delete-frame) used to leak that
frame's sticks, since the old flag-guarded destructor skipped freeing them
during `Animation::DeleteFrame()`'s teardown. See "Serialization" below
for the data classes and their bridge functions.

`stick.cpp` itself has been flag-free since Phase 1b: `~StickGraphicsItem`
never touches UI widgets. (The old image-variants list widget and its
`RemoveImagesFromListWidget()` cleanup are gone; image sticks hold one image and
variations are a data list, see `docs/ARCH_VARIATIONS.md`.)

### The second wave: dangling app-level globals (post-refactor safety sweep)

A later, separate pass (unrelated to the six historical flags above, which
were about live/scratch disambiguation) audited every remaining
file-scope global in the project — mostly single-purpose booleans/state
that only one class ever touched, left at file scope from before the
class existed or as a habit. Two outcomes per global:

- **Genuinely dead → deleted.** `change_type_flag` (never read anywhere),
  `load_file` (write-only — set around `Animation::LoadAnimation()`, never
  checked), `render_flag` (write-only — set around `ImageExport::run()`'s
  render, never checked), `busy_play` (always exactly mirrored
  `play != nullptr`; `Widget::on_PlayButton_clicked()` now checks `play`
  directly instead of a redundant twin).
- **Actually needed, but scoped wrong → folded into the one class that
  reads it**, as a member instead of a free global:
  - `clearing_animation` → private member of `Animation`.
  - `play_back` → member of `MyView` (read throughout `MoveToFrame()`).
  - `start_stick_figure_rotation`/`start_stick_figure_scale` → `static`
    members of `StickFigure` (one rotate/scale gesture at a time exists
    app-wide, hence `static` rather than per-instance).
  - `onion_render` → `static` member of `StickGraphicsItem` (same
    one-at-a-time reasoning; read by `paint()`). Later made a per-view member, set only on the
    throwaway views `MyView::RenderOnionSkin()` creates: as a static it raced with the `ImageExport`
    worker, and an export during an onion render painted frames grey.
  - the `sliderFlags` struct → private member of `Widget`; the analogous
    per-tab drag latches (`rect_w_slider_flag`, `taper_w_slider_flag`/
    `taper_h_slider_flag`) → members of `AdvancedTab`/
    `AdvancedTaperWidget` respectively (renamed to `snake_case` in the
    move).
  - `MySleeper`'s `pausePressed`/`intervalTime`/`previewGenerator` → members
    (`pause_pressed`/`interval_time`/`preview_generator`).
  - `imageexport.cpp`'s `render_option`/`export_path` → members of
    `ImageExport` (found later: a preview started during an export overwrote
    them, and the export finished without encoding its video).

**`ImageExport::run()` never reads the live animation.** The user keeps
editing while an export or a playback preview renders, so the constructor
(UI thread) clones every frame's `total_sticks` plus `W`/`H`/`my_rect`, and
the worker renders only that snapshot — cheap, since the images inside are
shared copy-on-write. PREVIEW mode is the same class (`MyView::PreparePreview()`
is gone): it returns `QImage`s, and `MySleeper::StartPlaying()` turns them into
pixmaps on the UI thread, because `QPixmap` is GUI-thread only. Preview frames
are rendered at the view's zoom (capped at 1:1, times the device pixel ratio)
and scaled back up by the item, so a zoomed-out preview no longer holds
full-canvas pixels per frame.

The re-scoping itself is behavior-preserving. The same pass also fixed a
number of unrelated memory-safety issues found along the way (out-of-bounds
reads on corrupt/malformed files, `nullptr` dereferences of
`Frame::CurrentStick()`/`CurrentStickFigure()` reachable after an
undo/redo restore, a stale `StickData*`→`QGraphicsItem*` cast in
`MyView::ChangeTool()` left over from before the Phase 2c stick/view
split, a thread-teardown race in the image-export/playback path) — see
git history (`Full-project safety sweep...`) for the complete list rather
than duplicating it here. If you go looking for one of the old flag names
(e.g. a stale memory of `start_stick_figure_rotation` as a bare global)
and don't find a file-scope declaration, check the owning class first —
it's now a member, not gone.

## Command flow: how a UI edit reaches the data model and becomes undoable

Since refactor Phase 4, undo/redo is driven by a `QUndoStack` member on
`MyView` (`undo_stack`), not hand-rolled buffers. Every mutating UI handler
still follows the exact same shape it always has — **this did not change**:

```cpp
void Widget::on_someBtn_clicked(){
    view->StoreUndo(CMD_XXX);   // snapshot PRE-change state, BEFORE mutating
    // ...directly mutate the live Animation/Frame/StickFigure/stick objects...
}
```

`StoreUndo(command)` still runs *before* the mutation, with the exact same
signature and call sites as before Phase 4. Internally it now constructs a
`FrameUndoCommand` (`myview.cpp`, not exposed in any header — only
`StoreUndo()`/`RestoreFrameSnapshot()` need it) and pushes it onto
`undo_stack`. `command` (`CMD_SIMPLE` — default, `CMD_ADDFRAME`,
`CMD_DELETEFRAME`, `CMD_MOVETOFRAME`, see `myview.h`) still records *what
kind* of structural change is about to happen, not the change itself.

**Why the call sites didn't need to change**, even though `QUndoCommand`'s
contract is normally "`redo()` performs the mutation": several tools in
this app are drag/multi-click gestures whose mutation spans multiple event
handler calls (`mouseMoveEvent` during a drag, `valueChanged` during a
slider drag, the second click of a 2-click draw) — for these, `StoreUndo()`
was always called once at gesture *start*, and the pre-Phase-4 code never
captured an explicit "after" state either; it only computed one lazily, at
the moment the user actually clicked Undo. `FrameUndoCommand` preserves
this exactly:
- **Constructor** captures `before_` (`ExtractFrameData` of the current
  frame) — this is what `StoreUndo()` always did.
- **`redo()`'s first call** (made automatically by `QUndoStack::push()`,
  before the caller's mutation has even run) is a deliberate no-op — the
  caller's own inline code, unchanged, performs the edit immediately after
  `StoreUndo()` returns, exactly as before Phase 4.
- **`undo()`'s first call** captures `after_` lazily (the live frame,
  whatever the edit produced) before restoring `before_`.
- Every subsequent `redo()`/`undo()` is a pure, symmetric snapshot restore.

`MyView::RestoreFrameSnapshot(command_tag, mode, snapshot)` is what
`FrameUndoCommand::undo()`/`redo()` call to actually restore a snapshot —
it is the pre-Phase-4 `undoRedo()`'s dispatch body, verbatim, just taking
an explicit snapshot argument instead of popping one off a buffer:
- `CMD_ADDFRAME`+undo or `CMD_DELETEFRAME`+redo → the frame at
  `snapshot->frame_number` must disappear: `DeleteFrame(current_frame)`,
  then clear and re-populate the (now-shifted) frame at that index.
- `CMD_DELETEFRAME`+undo or `CMD_ADDFRAME`+redo → the opposite: a frame
  must be (re)created at `snapshot->frame_number` via `SetUpFrame()` before
  populating it.
- `CMD_MOVETOFRAME` → just clear + repopulate the frame at
  `snapshot->frame_number` (no add/remove, only content changed).
- `CMD_SIMPLE` (else) → clear + repopulate `current_frame` directly; used
  for in-place edits (stick moves, scale/rotate, add/remove stick or
  stickfigure) that don't change which frame is current.

`QUndoStack` handles what the old code did by hand: pushing a new command
after an undo (without redoing first) automatically discards the stale
redo history (replacing the old manual `!undoFlag` + `redoBuffer.clear()`
check), and `undo_stack.setUndoLimit(MAXUNDO)` (set once, in the
constructor) replaces the hand-rolled per-push eviction. Autosave
(`op_count`/`auto_save_interval`/`AutoSaveTrigger()`) moved to a lambda
connected to `QUndoStack::indexChanged`, which fires on push *and* on
undo/redo — so autosave now also triggers after an undo/redo, not just
fresh edits.

`RestoreFrameSnapshot()` calls `Frame::ClearFrame()` with no flag needed
around it — see "The flag-guard system" above for how `undoFlag` (the
last of the original six) was eliminated by fixing the double-ownership
it guarded, rather than guarding it more carefully.

**The one exception to the `StoreUndo()` shape** is
`FrameBatchUndoCommand` (`myview.cpp`, the second and only other
`QUndoCommand` in the project): a contiguous BLOCK of frames appearing or
disappearing at once. `FrameUndoCommand` snapshots exactly ONE frame, so it
cannot express "N frames appeared at once"; this command instead owns the
N ready-made `FrameData` snapshots and is a textbook `QUndoCommand` —
`QUndoStack::push()` calls `redo()` and that is what actually performs the
edit, so the two directions are symmetric. Its two halves are `Insert()`
and `Remove()`, and a single `inserting_` flag decides which one is
`redo()`, **because "undo an insertion" and "do a deletion" are the same
operation**: one class covers all three callers instead of one per verb.
- `MyView::GenerateInbetweens(start_index, count)` (the "generate
  inbetweens" button) → `InsertFrames()`. It does NOT call `StoreUndo()`
  and does NOT mutate anything inline — it validates, builds the
  snapshots, and pushes; neither direction touches the two keyframes.
- `MyView::InsertFrames(insert_at, snapshots)` — also the multi-frame
  paste (see below). **Ownership of the snapshots passes to the undo
  stack**, which frees them when the entry is evicted, so a caller that
  keeps a copy buffer must hand over `Clone()`s.
- `MyView::DeleteFrames(first_index, count)` — the delete-frame button
  with several rows selected. It snapshots the whole block FIRST (that is
  what an undo restores it from) and refuses to empty the animation.

**`Remove()` empties the layer list up front** (`MyView::ClearLayerRows()`), and that is
not tidying: `Animation::DeleteFrame()` cleans up the layer rows for
`frame == current_frame` only — using "is the current frame" as a proxy for "its figures
own real rows" — yet it is **itself what reassigns `current_frame`** on every call. So from
the second iteration of the loop on, `current_frame` is a frame that was never displayed,
and if a later iteration deletes it, `QListWidget::row()` is handed a `QListWidgetItem`
that `MoveToFrame()` already destroyed → **segfault**. It needs the block to sit at the
END of the animation (there the reassignment falls back on `frame_list[count-1]`, i.e. the
very next frame the loop deletes), which is why inbetweens — always between two keyframes,
so never last — never hit it, and a paste at the end does. Clearing at the top of
`Remove()`, where `current_frame` is still genuinely the displayed one, is what makes every
iteration safe rather than making each one guess.

`ClearLayerRows()` is also what `MoveToFrame()` clears the list through, which closes the
underlying hole for good: the rows are the only `QListWidgetItem` a `StickFigure` may own,
and nothing used to null `StickFigure::linked_item` when they died, so **every frame that
was displayed and then left kept dangling ones**. Reachable by any future code that deletes
a non-displayed frame, not just this command. Every other reader of a non-displayed
figure's `linked_item` already null-checks (`StickFigure::UpdateIcon()`,
`MyView::UpdateSelectionDecorations()`, the layer-selection helpers), so nulling costs
nothing.

`Insert()` passes `attach_to_scene = false` to `PopulateLiveFrame()` (like
the file-load path) because attaching would put every frame of the block's
sticks on the scene at once, while `MoveToFrame()` only ever removes one
frame's worth. It also **rewrites each snapshot's `frame_number` to the
position it is entering at**, since `PopulateLiveFrame()` copies that field
from the data onto the live frame and would otherwise undo what
`SetUpFrame()` just numbered (a pasted snapshot carries its ORIGIN's
number). `Remove()` deletes from the last index down, so the earlier
indices stay valid, and lands on the frame before the block.

### Multiple frames: selection, copy/paste, delete

The frame list is a `QAbstractItemView::ContiguousSelection` (set in
`Widget`'s ctor) — shift-clicking a row extends the block, and that native
mode is the whole of the "select more than one frame" feature.
`ExtendedSelection` was not used on purpose: it also allows *sparse*
selections, which none of the three operations below can treat as a block.

**The previewed frame stays the one the selection started from**, which is
why `Widget::on_frameListWidget_itemClicked()` returns early on a shift
click: Qt has already extended the block by then, and `MoveToFrame()` would
both switch frame and collapse the selection back to one row through its
own `setCurrentItem()` call. Qt's shift anchor is the last *pressed*
position (not the current index), so it stays on the previewed frame across
repeated shift clicks on either side of it.

**`MoveToFrame()` passes `QItemSelectionModel::ClearAndSelect` explicitly** when it selects
the new frame's row, instead of the `linked_item->setSelected(true)` it used to: Qt takes a
different branch per selection mode inside `QListWidgetItem::setSelected()` and only clears
the previous selection in **SingleSelection** (measured with a throwaway probe — in
ContiguousSelection two rows end up selected, and a following bare `setCurrentItem()` does
not collapse them either). So the moment the list stopped being SingleSelection, every frame
switch left the frame it came FROM selected next to the new one — most visible on "duplicate
frame", where the source and the copy both stayed highlighted. A frame switch always defines
a fresh one-row selection; the multi-frame selection is built by shift-clicking, which never
reaches `MoveToFrame()` (`Widget::on_frameListWidget_itemClicked()` returns first).
`MoveToFrameSelectsOnlyTheNewFrame` pins it and was checked to fail with the old pair
restored — the frame-list selection mode is set in `Widget`'s ctor, which the test binary
does not link, so the slot sets it itself and restores it from a destructor.

`Widget::SelectedFrames()` is the one reader — rows walked in list order
(`selectedItems()` promises no order; the list is kept parallel to
`Animation::frame_list` by `Animation::SetupFrame()`/`MyView::DeleteFrame()`),
falling back to the current frame when nothing is selected.

`frame_copy_buffer` is now a `QList<FrameData*>` **member of `Widget`**
(it was a file-scope global, and leaked at exit): one snapshot per copied
frame. Copying a whole block costs almost nothing in memory — a snapshot
shares its images with the live sticks, `QImage` being copy-on-write (see
"Images are shared" below) — so no cap is needed on how many frames go in.

**Paste is two different operations, told apart by how many frames were
copied**, and deliberately so: a block enters AS frames after the current
one, in its original order (`InsertFrames()`, one undo step), while a
single frame keeps its historical behaviour of MERGING its figures into the
current frame as new layers. That merge is the only way to fold one frame's
figures into another, so unifying the two would remove a feature rather
than tidy one up.

### Frame switch cost: onion cache, queued thumbnails, foreground overlays

A rendering-performance pass cut what a frame switch and a mouse move redo.

**Onion skin ghosts are cached on the `Frame`** (`onion_pixmap`, `onion_offset`,
`onion_scene_rect`, `onion_dirty`, `frame.h`). `MyView::UpdateOnionSkins()` renders a ghost
(`MyView::RenderOnionSkin(Frame*)`) only when `onion_dirty` is set or the scene rect differs from
`onion_scene_rect`, so a switch usually renders one ghost (the frame just left) instead of N.
Frames outside the shown range drop their pixmap, so the cache is bounded by the spinbox, not the
animation length. `RenderOnionSkin()` still clones through `CloneForRender()` and clears its scene
before `qDeleteAll()`.

*Invalidation rule*: every edit happens on the CURRENT frame, so `MyView::MoveToFrame()` marks
the frame it leaves, but ONLY if it was edited (see "Edit tracking" below). Code that edits a
frame that is NOT current must call `MyView::MarkFrameEdited(frame)` itself; the REPOSCALE/REPO
loops of `MyView::SizeChange()` do. Forget it and the ghost shows the old drawing. Pinned by
`OnionSkinGhostIsCachedUntilItsFrameIsLeft` and `UneditedFrameKeepsItsGhostAndThumbnails`.

*Edit tracking*: marking every frame left made a plain frame step re-render a ghost and all
thumbnails for nothing. Now `MyView::edit_serial` is a counter raised by every `undo_stack`
`indexChanged` and every `Refresh()` of a canvas stick, and `MyView::entered_serial` is recorded
at the end of `MoveToFrame()`. On leaving, `MoveToFrame()` calls `MyView::MarkFrameEdited(frame)` (raises
`Frame::content_version`, sets `onion_dirty`) only if `edit_serial != entered_serial`.
`QueueFrameIcons()` skips the thumbnails when `Frame::icons_version == content_version`, the scene
rect is unchanged, `edit_serial` did not move and no icon is null. Over-counting is safe (it only
costs a re-render); under-counting shows a stale ghost, which is why BOTH sources bump
(`indexChanged` and `Refresh()`). Undo/redo rebuilds call `MoveToFrame()` INSIDE `undo()`, and
`indexChanged` fires after it returns, so the bump lands after the restore's `MoveToFrame()` has
recorded `entered_serial` and the next departure from that frame sees it as edited.
`UpdateOnionSkins()` also keeps the CURRENT frame's ghost (it is the one shown next when stepping
forward). Measured, text-heavy frame step: 13.9 -> 5.8 ms.

*Image ghosts keep alpha*: `StickGraphicsItem::OnionGreyImg()` greys the IMAGE/FREEHAND image at
its painted size and keeps the alpha channel. The old `Format_Grayscale8` conversion had no alpha,
so transparent canvas pixels showed as opaque black. The result sits in an app-wide `QCache` (64 MiB,
key = `stick_img->cacheKey()` + painted size, mutex because the `ImageExport` worker renders too).
4 freehand 700x700 ghosts: 5.2 -> 1.0 ms. Pinned by `OnionSkinOfAFreehandCanvasKeepsItsTransparency`.

**`MoveToFrame()` no longer calls `Frame::Refresh(0)`**: that remove/re-add of every view
duplicated the attach loop just above it. It calls `StickFigure::Refresh(0)` per figure, then
`Frame::SyncLayerEffects()`. Thumbnails are not rendered inline: `MyView::QueueFrameIcons()` queues
one pass per event-loop turn on whatever frame is current then, so scrubbing renders the frame it
stops on, not every frame it passes (same pattern as `QueueLayerSync()`).

**Foreground overlays repaint only their own area.** `MyView::OverlayBounds()` is the union of
what `drawForeground()` paints outside draw mode (IK markers, lasso/band, vector and selection
boxes, displace handles, texture arrows). `MyView::UpdateOverlay()` updates previous ∪ current
bounds, and `drawForeground()` records `last_overlay_bounds`. Per-mouse-move paths use
`UpdateOverlay()`, never `viewport()->update()`: a full repaint makes every `LayerEffect`
re-render its source. A new overlay in `drawForeground()` needs its geometry in `OverlayBounds()`,
or its old pixels are never erased. `mouseMoveEvent()` calls `UpdateIkOverlay()` only when
`FrameHasIkChain()`.

## Several open animations (tabs)

Several `.sam` files can be open at once, one tab each above the canvas. The tabs are a thin
mirror: the real work is that `MyView` can swap which animation it shows.

### Design

There is still ONE `MyView`, one `QGraphicsScene`, one frame list and one layer list. They show the
ACTIVE document, and switching tabs swaps the document under them. **Rejected: one `MyView` per tab.**
It would break the hundreds of `view->` and `uiItems.h` call sites, split the tool/pen/brush state
across views, and put the clipboards in the wrong place (they must be shared, see below).

`AnimationDocument` (`myview.h`, next to `class MyView`) owns everything that used to be one global or
one member of the single animation:

| Field | Meaning |
| --- | --- |
| `animation` | the `Animation` |
| `undo` | its own `QUndoStack` (limit `MAXUNDO`) |
| `path` | the file (was the global `animation_path`) |
| `op_count` | edits since the last save (was the global `op_count`) |
| `untitled_number` | the N of "Untitled N" |
| `frame_rows` | only while parked: the frame-list rows taken out of the list widget, owned by the document |
| `view_xf`, `view_centre`, `zoom`, `has_view` | only while parked: the view navigation; `has_view` false means "never shown, `ResetView()`" |

`MyView::documents` lists them and `active_document` is the shown one. `my_animation` and `undo_stack`
(now a `QUndoStack*`) always point at the active document's. **Only `ActivateDocument()` re-points
them** (`ActivateFirst()` does it for the constructor's document, with no leave step: nothing is on
screen yet).

### Creating a document

`MyView::NewDocument()` creates the `Animation` and the stack and wires the stack's `indexChanged`
ONCE, in a lambda that captures the document. On every index change it does: `edit_serial++`, a
repaint for the vector Transform box, `doc->op_count++`, an autosave only when the document is
active, has a file and `op_count` reaches the interval, and finally `emit UndoIndexChanged(index)`.
**Widgets connect to `MyView::UndoIndexChanged`, never to a stack**, because the stack changes
under them.

### Switching: `ActivateDocument(doc)`

Three phases, in this order:

1. **LEAVE, while the outgoing document is still active**, so the undo pushes and the autosave that
   ending a session may cause reach it: `ExitDrawMode()`, `ExitVectorMode()`,
   `DeselectAllVertices()`, `FinishPolygonSession()`, `CancelIkDrawing()`, cancel a half-drawn
   stick, then `LeaveFrame()`.
   - **Not `ChangeTool()`**: it frees `image_draw_buffer` while `tool` stays `DRAWIMG`, and the next
     click dereferences null.
   - **There is no `UpdateFrameOrder()` here, and there must not be one.** A live stick's `order` and
     `Frame::num_of_items` lag a just-drawn or pasted stick until the next `StoreUndo()` (which runs
     `UpdateFrameOrder()`). A first fix called it in this phase; the root cause was fixed instead:
     - `EnterFrame()` attaches EVERY stick of `total_sticks`. It is never gated on `num_of_items`,
       which is now legacy (serialized only).
     - `ExtractFrameData()` (the gateway for undo snapshots, frame copy/paste and the file writer
       through `Frame::operator<<`) numbers each copy's `order` from its position in `total_sticks`
       and sets the copy's `num_of_items` to the list length. On top of that list it appends any figure
       stick not yet in the live `total_sticks` (a TEXT stick while its dialog runs, a half-drawn stick)
       and lists a repeated entry once; such a stick kept order 0 before. Every rebuild of `total_sticks`
       (`PopulateLiveFrame()` for paste/undo, the file reader in `framedata.cpp`) trusts `order`. Before
       this, a frame copied or saved right after drawing doubled one stick in `total_sticks` and lost
       another: the lost one vanished from the canvas and from exports, and after a save it stayed
       lost on reload. This also fixed the old known issue "Paste sticks ... rebuilds `total_sticks`
       with one stick twice and one missing".
     - Found by the tab memory bench (pasted frames showed 5801 of 6000 views) and by
       `DocumentSwitchKeepsEachAnimation`.
2. **PARK** what lives in app-wide state: take the frame rows, store `W`/`H` into
   `Animation::width`/`height`, store the view transform, centre and zoom. Then free what a hidden
   animation does not need, back to the state a file load leaves:
   - every stick view of every frame (`FramePresenter::DetachView()`; `~StickGraphicsItem` clears
     `data->view`, leaves `cached_views`, and frees its shape-layer items and handles);
   - every onion ghost (`onion_pixmap` nulled, `onion_dirty` set), and the ghost items
     (`MyView::onion_skins`) are deleted. A tab without frames (File > Open, before the load) enters no
     frame, so `UpdateOnionSkins()` would never clear the old tab's ghosts from the canvas.

   `EnterFrame()` rebuilds both for the shown frame on return (the `AttachView` branch it already
   had for just-loaded frames); other frames get their views when visited. The per-view state lost is
   only `selected` (restored by `Frame::SelectStick()`), `highlight` (never read) and
   `morph_selected` (vector/morph mode already exits on a switch). No queued callback holds a view
   pointer (`QueueLayerSync()` and `QueueFrameIcons()` re-read the frame). **Rule: never keep a
   `StickGraphicsItem*` or view-only state across a tab switch.**
3. **ENTER**: swap the pointers, read `W`/`H` back from the animation, `ApplyCanvasSize()` (`my_rect`,
   `limit_rect`, scene rect), re-add the frame rows, restore the view (or `ResetView()` for a
   document never shown), `UpdateTab(TabType())` (`tab_type` is per `Animation` but the panels are
   shared), `EnterFrame(current_frame)`, then `emit UndoIndexChanged`.

`MoveToFrame()` was split into `LeaveFrame()` + `EnterFrame(frame)` so a document can be left without
entering another frame of the SAME document. `MoveToFrame()` behaves as before.

**The globals `W`/`H`, `my_rect`/`limit_rect` and the scene rect belong to the active document.**
So save only the active document: `operator<<(Animation)` writes the `W`/`H` globals.
`Animation::SaveAnimation()` now returns `bool` (false on an open failure or a stream/file error),
and a failed save cancels a close.

### Destroying a document

`DestroyDocument(doc)` frees an INACTIVE document only (`Q_ASSERT`). Order:
1. for each frame, delete its `linked_item` (a parked row), then the frame (`~Frame` -> `~StickFigure`
   detaches and deletes the views and the layer group);
2. the `Animation` (no destructor of its own: the loop above freed the frames);
3. disconnect the stack, then delete it.

Disconnect first: `~QUndoStack` calls `clear()`, which emits `indexChanged`, and the lambda from
`NewDocument()` would write into the freed document. **Never use `Animation::DeleteFrame()` or
`ClearAnimation()` for this**: they clear the shared scene and widget lists, which belong to the
active document. `~MyView` frees every document the same way.

### What stays outside the documents

Clipboards and the library are pure data kept OUTSIDE the documents: `copy_stick_figure_buffer`,
`stick_copy_buffer`, `multi_copy_buffer`, `vector_clipboard`, `freehand_clipboard` (with
`freehand_clip_to_scene`), `Widget::frame_copy_buffer`, `stick_library_buffer`. That is exactly what
makes copy in one animation and paste in another work with no extra code. Do not move one into a
document.

### The tab bar (`MyMainWindow`)

- `animationTabBar` is a `QTabBar`, closable and NOT movable, so tab index == `documents` index. It is a
  dumb mirror, rebuilt by `SyncAnimationTabs()` after new/load/close/save and on `UndoIndexChanged`.
  Text = file name or "Untitled N", plus `*` when `op_count > 0`.
- **New** always opens a new tab. **Load** opens a new tab, except that it reuses the active tab when
  that is an untouched "Untitled" one, and switches to the existing tab when the file is already
  open. A refused load destroys the new document and returns to the previous one, so a refusal still
  changes nothing (see `RejectNewerVersion()` in `docs/ARCH_SERIALIZATION.md`).
- **Close** (the tab's x, or File > Close Animation, Ctrl+W) prompts Save/Discard/Cancel when the
  document is modified (`MaybeSaveActive()`, `SaveActiveAnimation()`). Closing the last tab closes
  the window.
- `closeEvent()` prompts for every modified document, showing each in turn; Cancel keeps everything
  open.
- Playback blocks switching and closing tabs.
- The Animation options dialog is closed on a switch: it was seeded with the old `W`/`H`.

### Memory

Every document's data stays resident, so what a hidden tab holds matters. Numbers are from a Windows
release build (`BENCH` lines of `tst_characterization`).

**Stick views.** A `StickGraphicsItem` costs 2815 B measured (the 928 B object, its
`QGraphicsItemPrivate` and two `QGraphicsEllipseItem` handles), against 784 B for the `StickData`.
Every visited frame kept its views: a 200-frame x 30-stick tab with all frames visited held about
16 MB of views. The park step frees them (phase 2 above). Parking such a tab takes 4.4 ms,
re-entering it 0.6 ms.

**Onion ghosts.** Up to `onion_skin_sb + 1` per parked tab, each up to a canvas-sized ARGB pixmap
(8 MB at 1080p). Freed on park, re-rendered on return.

**Playback previews.** Not tab-specific, but they matter more with tabs. `MySleeper` holds every
preview frame until playback ends: frames x (W*s) x (H*s) x 4 bytes, so 1.9 GiB for 240 frames of
1080p at 100% zoom. `ImageExport::PreviewBudgetScale(frames, w, h, budget)` lowers the preview scale
so the set fits `ImageExport::preview_budget` (static, 1 GiB; a test lowers it). Over the budget
playback gets blurrier; exports are unaffected. `MySleeper::StartPlaying()` does
`setScale(1/preview_scale)`, so the preview still covers the canvas. Measured: 40 frames of
1920x1080 at 100% with a 64 MiB budget gives scale 0.45 and 64 MB held instead of 316 MB.

**Already lean before this work (unchanged):** onion ghosts limited to the onion range, per-view
caches freed when a view leaves the canvas, layer groups dropped on frame leave, a single-layer
FREEHAND composite shares the layer's pixels, thumbnails 50x50, previews scaled to the view zoom.

**Rejected (gain vs risk):**
- An undo memory budget or trimming: it changes the undo depth, and `QUndoStack` cannot drop its
  oldest command after a push.
- Views only for the shown frame in the ACTIVE tab too: a hot path (every frame switch and undo
  restore).
- JPEG-compressed previews: decode jitter on the playback tick.
- Dropping the FREEHAND composites of parked tabs: the multi-layer readers would need rebuild
  triggers.
- Freeing thumbnails: about 10 KB each, and it costs frame-switch time.
- Shrinking the bounded app-wide caches (onion grey 64 MiB, brush dabs 16 MiB, text layout 16 MiB,
  `QPixmapCache`).

**Leak check status:** the Windows private-bytes tests (below) plus the Debug build under gdb for
use-after-free. The planned Linux ASan/LSan run was not done: WSL Ubuntu has no Qt installed (it
needs Qt 6.6.1 gcc_64).

### Not done

Movable tabs, Ctrl+Tab, Save All, recent files. FPS stays global. The image-offset and elongate slider
ranges follow `W`/`H` only at startup. Linux ASan/LSan leak run (no Qt in WSL).

### Tests

In `tests/tst_characterization.cpp`: `DocumentSwitchKeepsEachAnimation`, `UndoFollowsActiveDocument`,
`PasteAcrossDocuments`, and `DestroyingDocumentsFreesThem` (memory growth over 20 build/destroy
cycles, measured with `BenchPrivateBytes`; it prints the growth, measured about 0-124 KB, and its
limit went from 16 MiB to 4 MiB). The `DocumentRestore` guard puts the original document back from a
destructor, so a failing `QVERIFY` does not leave the later slots on a foreign document.

Memory and order slots:
- `BenchTabMemory`: the Phase 0 bench. Informational, and it checks that all 6000 views appear when
  every frame is visited.
- `ParkedDocumentReleasesItsViews`: a parked document has no stick views, and they are back on return.
- `TabSwitchMemoryStaysFlat`: 30 switches between two 100x20 tabs, growth under 8 MiB. It guards the
  release/rebuild cycle against leaks; it passes without the release too.
- `ParkedDocumentDropsOnionGhosts`: parks into a tab without frames; the old tab's onion pixmaps are
  null and dirty and `onion_skins` is empty.
- `PreviewBudgetScaleFitsBudget`: the pure scale computation.
- `PreviewStaysUnderItsBudget`: a real preview render with a lowered `preview_budget`.
- `FrameCopiedRightAfterDrawingKeepsEveryStick`: a frame copied right after drawing keeps every stick
  (the `ExtractFrameData()` numbering); a stick missing from `total_sticks` is copied once, on top.

Each new test was seen failing without its fix (counterproof), except `TabSwitchMemoryStaysFlat` and
the pure `PreviewBudgetScaleFitsBudget`.

