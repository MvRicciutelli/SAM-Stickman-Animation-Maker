### Variations: several versions of a stick or a layer

Every stick (any type) and every layer (`StickFigure`) has N named **variations**; one is shown.
IMAGE sticks used to be the only ones (a list of images behind `imgListWidget`); that system is gone.
UI: the "Variations" tab (`variationsTab`), see "UI" below.

#### The invariant (`src/variations.h`)

`template <class T> struct VariationList { QStringList names; QList<T*> snapshots; qint32 active; }`,
with `T` = `StickData` or `StickFigureData` (`StickData::variations`, `StickFigureData::variations`,
and the live `StickFigure::variations`).

- `names` empty = ONE implicit variation (the live record). No creation site sets anything up.
- Otherwise `names`/`snapshots` are parallel, `active` is valid, **the snapshot at `active` is
  `nullptr`** (the live record's own fields ARE the shown variation, so a canvas edit edits it with
  no syncing) and every other snapshot is non-null.
- Snapshots never nest a variation list.
- Non-copyable: copies go through `CopyFrom()`, which clones each snapshot.

Generic, data-only ops: `AddVariation` (copy of the shown one, appended, becomes shown),
`DuplicateVariation(i)` (copy inserted after `i`, becomes shown), `ApplyVariation(i)` (live state
captured into the active slot, snapshot `i` restored onto the live record and freed),
`RenameVariation`, `RemoveVariation(i)` (false on the last one: the caller deletes the stick/layer;
removing the shown one shows its neighbour first). Each type supplies two hooks:
`CaptureVariation(const T&)` and `RestoreVariation(T&, const T&)`. `CaptureWithoutVariations()` swaps
the list out while capturing, so a snapshot never nests.

#### Stick variation

A variation holds EVERYTHING except what places the stick in its figure/frame: `parent`/`children`,
`parent_idx`, `stepchild`, `is_linker`, IK role/idx/links, `z`, `order` (all kept on apply).
`StickData::CopyFrom()` copies the list, so `Clone()`, undo snapshots, copy/paste and the library
carry variations; `CloneForRender()` clears them on the clones.

**The line is parent-relative.** `CaptureVariation` stores `my_line` as (0,0)->(p2-p1) turned by
minus the parent's `QLineF::angle()` (absolute for the master). `RestoreVariation` keeps P1 (where
the stick hangs), sets P2 from the relative line turned by the CURRENT parent angle, recomputes
`img_angle`, and translates every descendant whose branch under the stick is not a stepchild
(stepchild chains hang from P1 and stay).

A new `StickData` field is carried by `CopyFrom()` with no extra work. A field that PLACES the stick
(like `z`, `order`, IK) must go in `RestoreVariation()`'s kept list, or applying a variation moves it.

IMAGE holds exactly ONE image in `stick_img_list`, set through `StickData::SetSingleImage(image,
name)` (`DrawCmd`, `ConvertStick`, the tab's Add). `MigrateImageVariants()` turns the several images
of a pre-v15 file into variations (the displayed image stays live and active, the others become
snapshots named after their files). It needs the tree (relative lines), so
`StickFigureData::operator>>` calls it for every stick after rebuilding the tree.

#### Figure variation

A variation is a whole stick tree. Capture = `Clone()` without name and layer options, translated
so the master's P1 is (0,0), `z` made relative to the lowest stick's `z`. Restore = the clone placed
on the live master's P1 and lowest `z`; sticks/master/current are swapped in and the old sticks
freed. The layer name and layer options are the layer's, shared by all variations.
`ExtractStickFigureData()`/`PopulateLiveStickFigure()`/`Clone()` copy the list; the library
(`.samlib`, a `FrameData` of `StickFigureData`) and `.stck` follow automatically.

`EditFigureInFrame(FrameData&, figure_index, edit)` (`framedata.cpp`) removes the figure's sticks
from `total_sticks` BEFORE the edit can free them, reinserts them after the edit where the first old
one was, and renumbers every stick's `order` (`PopulateLiveFrame()` places sticks by `order`) and
`num_of_items`.

#### The single edit path

`MyView::EditVariations(StickFigure*, std::function<void(StickFigureData&)>)` is the ONLY way a
variation is edited: it exits draw/vector mode, `StoreUndo()`, `ExtractFrameData(current)`,
`EditFigureInFrame()` on the data, then `RestoreFrameSnapshot(CMD_SIMPLE, MODE_REDO, snapshot)`
rebuilds the frame through the undo-restore path. That path already resets poly/vector/IK/
multi-selection state and rebuilds views, handles, layer groups, `total_sticks` and selection. One
undo step. **Never mutate variations on the live figure**: the edit can free sticks whose views,
handles or selection pointers are alive, and a pure-data edit plus a rebuild cannot leave one
dangling. `MyView::EditStickVariations(fn)` does it for `SingleSelectedStick()` (public).

`DeleteStickVariation(i)`/`DeleteFigureVariation(i)`: the last variation deletes the stick like the
Delete key (a master with other layers: its whole layer) or the layer through `DeleteStickFigure()`
(the frame's last layer is refused before any undo snapshot).

#### Serialization

- Stick: record v14 -> 15, trailer after the type blocks, for every type. Figure: format 2 -> 3,
  trailer after `layer_options`.
- Stream (`WriteVariations`/`ReadVariations`): `qint32` count (0 = implicit), `qint32` active, then
  per entry `QString` name, `bool` has-snapshot, the snapshot's own record. The reader `Sanitize()`s
  (untrusted file) and drops a truncated list, keeping the live record.
- IMAGE still streams its image list (count 1): no format change there.
- Details of versions and trailers: `docs/ARCH_SERIALIZATION.md`.

#### UI

New tab "Variations" (`variationsTab`) in `toolsTabWidget`, after Libraries; `Animation::UpdateTab()`
keeps it like `library_tab` (global `variations_tab`, `uiItems.h`). A vertical `QSplitter` with two
group boxes: "Selected stick" (`stickVariationList`, `addStickVariationBtn`,
`applyStickVariationBtn`, `deleteStickVariationBtn`, `duplicateStickVariationBtn`) and "Selected
stickfigure" (`figureVariationList`, `add/apply/delete/duplicateFigureVariationBtn`). Each section
also has a rename row: a name field (`stickVariationNameEdit`/`figureVariationNameEdit`, filled with
the selected row's name on selection change) and a Rename button (`renameStickVariationBtn`/
`renameFigureVariationBtn`; empty names refused). Duplicate copies the SELECTED row, inserts it after
and shows it. Rows show a 50x50 preview and the name; the shown one is bold and current. Right-click
a row: Apply, Duplicate, Rename..., Delete; every action routes through the button slots (Rename asks
for the name, puts it in the field, then renames). Double-clicking a row applies it
(`on_stickVariationList_itemDoubleClicked`/`on_figureVariationList_itemDoubleClicked`). Add on an
IMAGE stick asks for a picture file (Cancel = plain copy).

`Widget::RefreshVariationPanel()` runs only while the tab is visible: on tab change,
`undo_stack.indexChanged`, layer row change and the `MyView::SelectionChanged()` signal (emitted by
`ArrowSelection()` and at the end of `MoveToFrame()`). Previews come from `RenderSticksIcon(sticks,
rect)` (`myview.h`, formerly the static `RenderLibraryIcon`; library entries use it too): a figure at
the canvas rect, a stick fitted to its own bounds. Each preview renders a throwaway copy of the
figure with that variation applied.

#### Scope per frame

Each frame's stick/figure owns its own list; new frames inherit copies. Add/Apply/etc. touch only
the current frame.

#### Split, merge, weld

- Chop (one stick into two): both halves inherit the stick's variations (independent copies, through
  `CloneStick`/`CopyFrom`).
- Weld: the surviving (first) stick keeps its variations; the welded one's are gone.
- Split StickFigures: both layers inherit the layer's variations (`SplitStickFigures()` copies them
  to the branch; each snapshot is the whole tree as it was, placed on the branch's own master when
  applied).
- Merge StickFigures: the host layer keeps its own layer variations, the merged-in layer's are
  dropped; the merged sticks keep their own stick variations.

#### Tests (`tests/tst_characterization.cpp`)

`StickVariationsRoundTripEveryType`, `FigureVariationsRoundTripAndLibrary`,
`LegacyMultiImageStickLoadsAsVariations`, `ApplyStickVariationMovesItsBranch`,
`ApplyFigureVariationInFrameKeepsOrder`, `VariationListSemantics`, `CloneDoesNotShareVariations`,
`EditVariationsIsOneUndoStep`, `SplitInheritsAndMergeKeepsHostVariations`. The old image-list slots were renamed `DeleteLiveImageStick` and
`UndoAddFrameFreesImageStick`.

#### Known limits

- No cross-frame propagation: applying a variation changes the current frame only.
- `ponytail:` previews render one figure copy per row per refresh; fine for a handful of rows,
  cache by content if lists grow.
- A figure variation with more than 100 sticks could reach the next layer's `z` band (`z` is
  `base_z + i/100`).
