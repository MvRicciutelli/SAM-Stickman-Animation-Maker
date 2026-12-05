# Foreign Stickfigure Formats — Implementation Manifest

How SAM imports and exports Pivot Animator `.stk` and Stick Nodes
`.nodes` stickfigures, and imports Stick Nodes `.nodemc` movie clips. All conversion
code lives in `stkformat.h` / `stkformat.cpp`
(pure model layer, no scene/widget dependency); the only UI entry points are the
two file dialogs in `mymainwindow.cpp` (`on_actionload_triggered` /
`on_actionsave_triggered`; `.nodemc` continues in `MyMainWindow::ImportMovieClip()`).
Byte-level findings and mapping rationale:
STK_IMPORT_EXPORT_PLAN.md. Tests: `tests/tst_characterization.cpp` (`Stk*`/`Nodes*`/`Nodemc*`
slots, sample files under `tests/data/`; the `.nodemc` tests build synthetic clips).

```
                 IMPORT                                   EXPORT
  .stk  (Pivot 3/4/5) ──┐                       ┌── .stk (Pivot 5)         full fidelity
  .stk  (Pivot ≤2)    ──┼──► StickFigureData ───┼── .stk (Pivot 2)         Stick Nodes-importable
  .nodes (SN ≤4.3.4)  ──┘          │            └── .nodes (v403 build 72) newest dialect only
  .nodemc (movie clip) ──► several frames of StickFigureData   (import only)
                                   ▼
                     PopulateLiveStickFigure()  /  ExtractStickFigureData()
                     (the same bridges the native .stck path uses)
```

Everything converts **conservatively and defensively**: foreign features with no
local equivalent degrade to plain sticks or are skipped, each with a warning; no
parser ever guesses past an unknown layout, and every read is bounds-checked
(`ByteCursor` latches a fail flag instead of reading out of bounds).

---

## 1. File format structures

### 1.1 Pivot "modern" .stk (Pivot 3/4/5) — read + written

```
FILE ──────────────────────────────────────────────────────────────────────
│ 0x7A ('z') │ raw zlib stream (level 9, header 78 DA) ...................│
└────────────┴─────────────────────────────────────────────────────────────
                     │ inflate
                     ▼
PAYLOAD (all little-endian; f32 floats, f64 angles) ────────────────────────
┌───────────┬─────────────────┐
│ flags  u8 │ seg_count  i32  │            HEADER
├───────────┴─────────────────┴──────────────────────────────────────────┐
│ SEGMENT 1 (root: NO parent field)                                      │
│ SEGMENT 2..N (each prefixed by parent_joint u16)                       │
├─────────────────────────────────────────────────────────────────────────┤
│ section A   count_a u16 + count_a × { index u16, angle f64 }           │
│             (semantics unknown — skipped on import, 0 on export)       │
├─────────────────────────────────────────────────────────────────────────┤
│ section B   poly_count u16                                             │
│             per polyfill: vert_count u16, RGB+opacity u8×4,            │
│                           vert_count × joint u16                       │
├─────────────────────────────────────────────────────────────────────────┤
│ section C   draw order: (seg_count+poly_count) × u16 permutation       │
│             PRESENT ONLY when flags bit4 is cleared (polyfill feature) │
└─────────────────────────────────────────────────────────────────────────┘

SEGMENT record (fields conditional on flags — bit CLEARED ⇒ field present):
┌──────────────┬────────┬────────┬───────────┬──────┬────────┬─────────┬─────────┐
│ parent_joint │ length │ angle  │ thickness │ type │ static │ color   │ opacity │
│ u16 (seg≥2)  │ f32    │ f64    │ f32       │ u8   │ u8     │ u8×3    │ u8      │
│              │        │ rad,   │ 0 = invi- │ bit0 │ bit1   │ R G B   │ bit3    │
│              │        │ abs.   │ sible     │      │        │ bit2    │ 0=opaq. │
└──────────────┴────────┴────────┴───────────┴──────┴────────┴─────────┴─────────┘
type: 0 line/round caps · 6 line/square caps · 1 circle/white · 3 circle/solid
      4 circle/clear    (circle segment line = DIAMETER)
joints: 0 = origin, k = free end of segment k; parent always precedes child.
flags (u8, observed 0xBF/BE/BA/B9/AA/A8/A0): bit set = feature ABSENT.
      bits 5,7 always set, bit 6 always cleared ⇒ any deviation = reject.
```

### 1.2 Pivot legacy "v2" .stk (Pivot ≤ 2.2.5) — read + written (Stick Nodes-importable)

```
FILE (uncompressed, little-endian; size MUST equal 2 + 24×count) ───────────
┌────────────┬───────────┬───────────────────────────────────────────────┐
│ version u8 │ count u8  │ count × 24-byte SEGMENT records               │
│  = 0x01    │ (max 255) │                                               │
└────────────┴───────────┴───────────────────────────────────────────────┘

SEGMENT record (24 bytes, fixed):
offset 0        1         3        4        8        16         20     21       22
┌────────────┬─────────┬────────┬────────┬────────┬───────────┬──────┬────────┬────────┐
│ parent u8  │ id u16  │ ?? u8  │ length │ angle  │ thickness │ type │ static │ ?? u16 │
│ joint ref  │ 1-based │ always │ f32    │ f64    │ f32       │ u8   │ u8     │ always │
│ 0 = origin │ sequen- │ 0      │        │ [0,2π) │           │ 0/1  │        │ 0      │
│            │ tial    │        │        │ abs.   │           │      │        │        │
└────────────┴─────────┴────────┴────────┴────────┴───────────┴──────┴────────┴────────┘
type: 0 stick · 1 circle.  No colors, no caps, no fills, no sections.
Same joint model and angle reference as modern, just normalized to [0, 2π).
```

### 1.3 Stick Nodes .nodes — read (any version 160..434, build ≤121) + written (v403 b72 only)

The newest sample (SN 4.3.4, v434 b121, uncompressed big-endian) parses with the
unchanged b72 node layout.

```
CONTAINER DETECTION ────────────────────────────────────────────────────────
  first i32, read BIG-endian:
    160 ≤ value ≤ 434 ──► file is UNCOMPRESSED, all fields BIG-endian (old SN)
    anything else     ──► whole file is a bare zlib stream (no marker);
                          inflate, re-read header LITTLE-endian (new SN)

PAYLOAD ─────────────────────────────────────────────────────────────────────
┌─────────────┬──────────────────┬───────────┬────────────────┐
│ version i32 │ build i32        │ scale f32 │ color u8×4     │   HEADER
│             │ (only if v≥403)  │ (figure)  │ A B G R order! │
├─────────────┴──────────────────┴───────────┴────────────────┴───────────┐
│ NODE TREE — depth-first pre-order, ONE root:                            │
│                                                                          │
│   ROOT (type −1, pure origin joint) ── child_count = 3                  │
│     ├─ node ── child_count = 1                                          │
│     │    └─ node ── child_count = 0                                     │
│     ├─ node ── ...          each node record ENDS with child_count i32; │
│     └─ node ── ...          its children follow immediately, recursively│
├──────────────────────────────────────────────────────────────────────────┤
│ if v≥230:      poly_count i32 + polyfill records                        │
│ if v≥403 b>38: connector_count i32 + connector_count × (i32, i32)      │
│                (consumed when it fills the rest of the file exactly)    │
└──────────────────────────────────────────────────────────────────────────┘

NODE record — ~45 fields, most gated on (version, build); the full ordered
gate table is STK_IMPORT_EXPORT_PLAN.md §2.9. The fields the converter USES:
┌───────────┬────────────┬────────┬───────────┬─────────────┬───────────┬─────────┐
│ node_type │ draw_order │ static │ local_x/y │ thickness   │ colors    │ child_  │
│ i8        │ i32        │ u8     │ f32×2     │ i32         │ ABGR u8×4 │ count   │
│ −1 root   │ →z-order   │ →froz  │ offset    │ (int!)      │ + circle  │ i32     │
│ 0/1 line  │            │        │ from      │             │ outline   │         │
│ 2/4 circle│            │        │ parent    │             │ color     │         │
│ 3/6 trap. │            │        │ (y UP)    │             │           │         │
│ 5/7 other │            │        │           │             │           │         │
└───────────┴────────────┴────────┴───────────┴─────────────┴───────────┴─────────┘
POSE: the format carries the pose TWICE — local_x/y offsets AND a local_angle
(degrees) chain relative to the parent (+ length). Stick Nodes itself derives
geometry from the ANGLE chain; real files keep both consistent. Import reads
the offsets; export writes BOTH, consistent by construction.
```

### 1.4 Stick Nodes .nodemc movie clip — read (v400..434, build ≤121)

No public spec exists. The layout was reverse-engineered from these clips (4.1.7 v417 b35,
4.2.3 v423 b72, 4.2.7 v427 b108 Kratos, 4.3.0 v430 b115 M1-Abrams, 4.3.1 v431 b117 incl.
Attack-Titan Eren and Kit Bodega (4.3.1 v431 b117, 8 frames, 46 library figures, 1 sprite),
two 4.3.4 v434 b121); every one parses to its exact last byte.

```
FILE: 9-byte magic 01 02 03 04 05 06 07 08 09, then a gzip stream
      (inflate with zlib, windowBits 16+15)

PAYLOAD (big-endian) ────────────────────────────────────────────────────────
  version i32, build i32, title (i32 length + UTF-8)
  frame_count i32, figure_count i32, sprite_count i32, unknown i32 (0), image_count i32
  image_w i32, image_h i32, image_count × (w*h*4 RGBA)        embedded images, skipped
        (= frame THUMBNAILS, each rendered at 640x360, the 1920x1080 stage at 1/3, rows
         stored bottom-up (OpenGL); skipped on import, useful as ground truth when
         reverse-engineering. NOT always one per frame: Kit Bodega has 8 frames but 3
         images, showing frames 1, 3 and 5 (matched by projecting each frame's nodes onto
         the thumbnails. Drawn WITHOUT anti-aliasing: a line or rim under 1 thumbnail px
         (3 stage px) shows as a solid 1-2 px line or as dashes, where a 1920x1080 render
         scaled down by 3 blends it to grey instead. Such differences are not import
         errors (Spider-Man: 4-unit eye border lines, a 1.8-unit black head rim)))
  i32, i32, i32, i16                                           clip settings, skipped
  figure_count × LIBRARY FIGURE { name string, a .nodes body (version, build, scale, ABGR colour,
                                  node tree, polyfills), connector_count i32 + count × (i32,i32) }
        (each pair = connector node draw index, partner node draw index; kept in
         McFigure::connector_pairs and applied by ResolveConnectors(), see below)
  sprite_count × SPRITE { u8, name string, id i32, u8, u8, f32 anchor_x, f32 anchor_y, f32 sx, f32 sy,
                          u8, w i32, h i32, len i32 (= w*h*4), RGBA8888 pixels top-down }
        a record whose leading u8 is 1 is a sprite GROUP instead: name string, id i32,
        member_count i32, member_count × i32 member ids, no pixels. It keeps its slot in the
        sprite list (frame objects index sprites by position). Seen in
        Harmonicans-Pack-Number-1-Movieclip.nodemc, which still fails later at "frame 1,
        object 1" (unknown object layout, not investigated).
  frame_count × FRAME {
     f32 1, f32 0, f32 1, colour u32, object_count i32
     object_count × OBJECT, starting with type i32:
        0 FIGURE: lib_index i32, object_id i32,
                  96-byte header (scale f32 @0, x f32 @83, y f32 @87, figure colour ABGR @91),
                  (library node count incl. root) × 83-byte POSE record, in the library's
                  depth-first order (+20 bytes appended to a connector node's record),
                  24-byte trailer
        2 SPRITE: sprite_index i32, object_id i32, then a body of 124 bytes (v≤423), 125 (v427:
                  one trailing byte more) or 157 (v≥430 = 125 + 8 distortion f32): sx f32 @84,
                  sy f32 @88, [v≥430: 8 × f32 distortion], anchor 0.5/0.5, x f32, y f32,
                  angle f32 (degrees)
     join_count i32, join_count × JOIN { child object INDEX (position in this frame's list) i32,
                                         parent object ID i32, parent node DRAW INDEX i32,
                                         angle offset f32 }
  }

POSE record offsets: u8 @33 = use_segment_scale, f32 @34 = segment scale (per frame; in every
  sample equal to the library node's own use_segment_scale/scale), length f32 @38, thickness i32 @42, local angle f32 @46 (relative to the
  parent node's absolute angle; the root's value is the figure's absolute rotation),
  default local angle @50, default absolute angle @54, colour ABGR @58, gradient colour @62 (read per frame),
  outline colour @66, u8 @70, colour @71, 2 unknown bytes @75, curve i32 @77 (per frame; may
  differ in sign from the library node's value, e.g. on mirrored instances), i16 @81.
Geometry: abs[root] = a[root]; abs[n] = abs[parent] + a[n];
  pos[n] = pos[parent] + length·scale·(cos abs, sin abs), y UP, degrees counter-clockwise
  (Stick Nodes convention; mirrored to SAM's y-down on import, see §2.4).
Connectors (ResolveConnectors(), after the FK of each figure object): every connector node
  moves onto its partner node's position and its whole branch (the pre-order run of its
  descendants) is translated by the same delta. Pairs apply in table order, pass after pass,
  until nothing moves (cap 8 passes); a pair whose partner lies inside the connector's own
  branch is skipped. The pose records hold the UNGLUED FK position (Glock 19 clip: sight rail
  127.5 units under the slide). Inferred from one clip; the connector prefix (percent, method,
  reversed) is not read.
Curve (.nodes library field `curve` = segment_curve_radius; .nodemc pose @77): circular arc from
  the segment's start to its end whose SAGITTA = the curve value in figure units (x figure scale
  for .nodes; x object scale x clip fit factor for .nodemc), positive bulging to the LEFT of the
  segment direction in y-up coordinates. NOT a percentage of the chord. Measured on
  sticknodes.com thumbnails: Stylized-Tripod-WOTW-v2 legs, curves 79/62/21 on 775-unit chords,
  bow 78/60/17 units. A sagitta over half the chord draws more than a half circle. Shared
  helper: ArcPoints(). curve_circulization is not read.
half_arc (.nodes field 20, v>=256): a circle/ellipse with half_arc becomes a POLYGON half-disc
  centred on the segment's START (P1), radius = segment length, the half toward P2 (My-Pokeball);
  an ellipse keeps the full width across as thickness. triangle_upside_down (field 21, v>=300)
  on a half arc flips it: centred on P2, the half toward P1 (Stylized-Tripod's dome).
  Measured on sticknodes.com thumbnails.
right_triangle_direction (.nodes field 20, i16 after half_arc, v>=256): -1/+1 on a triangle (type 3)
  = a right triangle (see §2.3 type mapping); 0 = isosceles. triangle_upside_down swaps base and tip.
Segment scale (use_segment_scale + scale; .nodes library node fields, .nodemc POSE @33/@34): when set,
  THIS node's length (in .nodes its local_x/local_y offset), thickness, trapezoid widths and curve
  are multiplied by the scale. NOT inherited by children: Kratos' beard is a 30-node chain with every
  node at 0.5; inherited it would vanish, unapplied it came out twice too big. Measured on
  sticknodes.com thumbnails.
```

Verified facts: every figure-figure join of the samples lands its child's (x, y) exactly on
the parent node computed this way (157 of 157); every joined sprite sits exactly on its parent
node, with angle = parent absolute angle + join angle offset.

Sprite object size gate: v≥430 → 157 bytes (= 125 + 32), v≥424 → 125, else 124. Samples: v423 =
124, v427 (Kratos) = 125, v430/431 = 157. v424..426 unseen, assumed 125 (v424..429 other than
427 are not measured); 4.3.0 = v430 is when the distortion floats appeared.

---

## 2. Import logic

### 2.1 Entry and routing (`on_actionload_triggered`)

```
file dialog: "Stickfigure (*.stck) ; Pivot Animator figure (*.stk) ;
              Stick Nodes figure (*.nodes *.nodemc)"
        │
        ├─ *.stck ───────────────► native path (StickFigure::LoadStickFigure), unchanged
        │
        ├─ *.stk ────► ImportStk()  ─┐   conversion runs BEFORE any UI mutation:
        └─ *.nodes ──► ImportNodes()─┤   a corrupt file leaves the animation untouched
                                     ▼
                    nullptr? ──yes──► QMessageBox error, STOP
                                     │no
                                     ▼
        StoreUndo() → Widget::AddStick() → PopulateLiveStickFigure(figure, data, true, true)
                    → append sticks to Frame::total_sticks → MyView::AddHandles()
                    → one QMessageBox listing all conversion warnings (if any)

        └─ *.nodemc ─► MyMainWindow::ImportMovieClip()
              ImportNodemc() first (failure ⇒ error box, nothing changed)
              clip has several frames or layers?
                 yes ──► dialog `nodemcImportDialog` (reachable by samctl):
                   1 frames: radio `nodemcFramesRadio` (default)
                        "each clip frame in its own frame, from the current one; frames
                         appended when the animation runs out"
                      OR radio `nodemcVariationsRadio`
                        "everything in the current frame, each layer gets one variation
                         per clip frame"   (enabled only when `consistent`)
                   2 layers: checkable list `nodemcLayerList`, enabled only when `consistent`
                        (otherwise shows frame 1's layers, disabled, all are imported);
                        OK disabled with nothing checked
              single frame, or variations mode:
                 same AddImportedLayers() path as .stk/.nodes/.piv
                 (StoreUndo + one new layer per figure)
              frames mode (several frames): for clip frame k, SAM frame current+k is
                 rebuilt as pure data (ExtractFrameData() + AppendFigureToFrame() of the
                 chosen layers; a new frame starts from an empty FrameData, given an empty
                 layer if it would have none); the block is inserted in front of the frames
                 it replaces (InsertFrames) and those are deleted (DeleteFrames), all inside
                 ONE undo_stack macro ⇒ ONE undo step; then the block's first frame is shown
```

### 2.2 `ImportStk()` — both Pivot dialects

```
read file bytes
     │
     ├─ byte[0] == 0x7A ──► inflate rest ──► ParseModernStk(payload)
     │                        (fail ⇒ error)      │
     │                                            ├─ flags sanity: bits 5,7 set & 6 clear, else REJECT
     │                                            ├─ seg_count ∈ [1, 65535], else REJECT
     │                                            ├─ per segment: parent_joint ≤ index, floats finite
     │                                            │  and plausible, else REJECT
     │                                            ├─ section A: skip count_a × 10 bytes
     │                                            ├─ section B: polyfills → POLYGON sticks (see below)
     │                                            ├─ section C (flags bit4 clear): permutation → draw ranks
     │                                            │  (segments AND polyfills)
     │                                            └─ trailing bytes → warning (kept)
     │
     └─ else ───────────────► ParseV2Stk(raw)
                                  ├─ version==1, size == 2+24×count, else REJECT
                                  └─ per record: id sequential, parent < id,
                                     floats sane, else REJECT
     both produce the same intermediate:
     StkSegment { parent_joint, length, angle(abs rad), thickness, type, static, color, draw_pos }
                                     │
                                     ▼
BuildFigure():  joints by forward kinematics (angles are ABSOLUTE, no chain):
                joint[0]=(0,0);  joint[k] = joint[parent] + len·(cos θ, sin θ)
                one StickData per segment:
                  my_line = QLineF(joint[parent], joint[k])
                  parent_joint==0 & not root ⇒ parent=master, stepchild=true
                  else parent = stick[parent_joint], stepchild inherited
                  children appended to EVERY ancestor (flattened invariant)
                  type/pen/brush via mapping table; thickness 0 ⇒ Qt::NoPen
                  z = draw_position / 100.0
                static → StickData::frozen (no warning; written back on export)
                polyfills → one StickData::POLYGON stick each (MakePolygonStick()):
                  vertices = the referenced joints' positions at import time, stored
                  in the stick's normalized-local polygon_points; base line from the
                  first joint (weld point / parent) to the first distinct vertex;
                  fill = polyfill color, Qt::NoPen outline; z from section C.
                  APPROXIMATION (warned): the foreign fill deforms with every joint it
                  references, the POLYGON stick moves rigidly with its one parent.
                RecenterFigure(): translate bbox center → canvas center
```

### 2.3 `ImportNodes()`

```
read file bytes
     │
     ├─ BE i32 ∈ [160,434] ──► big-endian cursor over raw bytes
     └─ else ────────────────► inflate whole file (fail ⇒ REJECT), little-endian cursor
                                     │
                                     ▼
header: version/build gate check (v>434 or build>121 ⇒ REJECT "newer than supported"; v<160 ⇒ REJECT)
        scale sanity (finite, 0 < s ≤ 1000), figure color (ABGR)
                                     │
                                     ▼
ITERATIVE depth-first walk (explicit stack — a corrupt child_count cannot
overflow the C++ stack; total node budget 65535):
    read root (type −1, pure joint, produces NO stick)
    per node:  ReadNode() consumes every version-gated field at its exact size
               (unmapped fields are read-and-dropped, never guessed)
               position = parent_pos + scale·(local_x, −local_y)   (file is y UP, SAM y-down)
               ┌─ root's 1st child ⇒ master_stick
               ├─ root's other children ⇒ stepchildren of master (origin-attached)
               └─ others ⇒ child of parent's stick, stepchild inherited
               type mapping (0/1→LINE round/flat · 2/4→CIRCLE, filled with the segment
                             paint unless circle_is_hollow (v≥403 b≥21) · 5→CIRCLE as long
                             as the segment, as wide as thickness (img_w_scale = thickness/length,
                             NoPen; deduced from Kakyoin files, no spec), counted as approximation
                             · 3→right_triangle_direction -1/+1: POLYGON right triangle, base
                               centred on P1 as wide as the thickness, tip at P2 shifted half the
                               thickness to that side (that leg runs parallel to the segment);
                               -1 = screen-left of P1->P2 (= left in y-up). Measured on Abrams'
                               turret corners and bore evacuator. direction 0 → isosceles
                               TRAPEZOID with a zero tip
                             · triangle_upside_down: base at P2, tip at P1 (both kinds);
                               inferred, NOT verified (see Known limits)
                             · 6→TRAPEZOID/TAPER
                             7→POLYGON as a regular num_polygon_vertices-gon inscribed
                               in the circle whose diameter is the segment (assumed
                               convention, counted as approximation; <3 verts → LINE)
                             unknown→LINE+warn)
               fills without outline: 3/6 and 7 get NoPen. Their widths are the whole shape; a pen
                  stroked the outline and added the thickness around it (Abrams' barrel, widths
                  21/20, came out 69 units wide instead of 31.5)
               segment scale: ReadNode() keeps use_segment_scale/scale as NodeFields::segment_scale
                  (accepted only if finite, >0, <=1000; before it was read and dropped). It
                  multiplies THIS node's local_x/local_y, thickness, trapezoid widths and curve;
                  never inherited by children (§1.4)
               DOTS: a zero-length node is a dot whose diameter is its thickness (Abrams' road
                  wheels = 12 concentric zero-length circles). Qt strokes nothing for a
                  zero-length path, so ApplyNodeStyle() gives it a 1/63-unit hair (as
                  QPaintEngineEx::drawPoints does) along the node's direction (a .nodes dot with
                  no direction points straight down; .nodemc keeps the FK absolute angle,
                  McObject::angles). A zero-length circle (types 2/4) becomes a round-capped LINE
                  dot (outline colour if use_outline); a CIRCLE that small paints nothing.
                  A dot's gradient is LogicalMode in the LINE's own frame (+y along the line),
                  spanning +-radius: an ObjectMode gradient resolves against the hair's degenerate
                  box and paints one flat end colour (the wheel rims came out dark, not light at
                  the bottom)
               effective color = use_segment_color ? node color : figure color (alpha as-is)
               z = draw_order_index / 100.0
                                     │
                                     ▼
trailing sections parsed TOLERANTLY (any inconsistency stops the section, keeps the figure):
    polyfills (v≥230) → POLYGON sticks: anchor/vertex node draw-indices resolved to
    positions via the walk's draw-index→slot map; same MakePolygonStick() mapping as
    STK (anchor node = parent, z just behind it); unresolvable references → skip+warn
    outline = the ANCHOR node as FIRST vertex, then the listed vertices (Electric-Guitar-Explorer's
    lower wing is only the anchor). An edge between a node and its own child follows that
    child's curved-segment arc (Altiwyres-Face pupils: two-vertex fill = one arc + its chord);
    each segment shapes at most one edge (measured on sticknodes.com thumbnails; same in .nodemc)
    trapezoid rounded flags (field 25): two independent flags, either set ⇒ TAPER; an end with
    its flag clear is flat (hard_bottom = !start, hard_top = !end); curved segments carry the
    per-end caps into the MULTILINE. Explicit widths (field 22) × header figure scale
    connectors (v≥403 b>38) → consumed when count + count×(i32,i32) fills the rest of the
    file exactly; any other trailing bytes → "trailing data ignored" warning
curved LINE/TRAPEZOID/TAPER nodes → MULTILINE arcs via CurveNodeStick(), side −1 (§2.4; line already mirrored)
gradients → ObjectMode gradient via NodePaint() (measured against thumbnails, same in .nodemc):
    mode 1 (and any value other than 0/2): along the segment, gradient colour at P1 (parent
        joint), segment colour at P2 (child); reverse_gradient swaps
    mode 0: sideways, across the segment (the mirror side)
    mode 2: radial (ObjectMode QRadialGradient 0.5,0.5,0.5): segment colour at the centre,
        gradient colour at the edge; reverse swaps (Eren's shading ellipses; seen first in the
        v434 Kakyoin file on circle/ellipse nodes)
    (sticknodes-rs knows only 0 sideways / 1 normal)
summary warnings: stretchy, locks, connectors, shapes
RecenterFigure() as above
```

### 2.4 `ImportNodemc()`

```
bool StkFormat::ImportNodemc(path, canvas QRectF, NodemcClip*, warnings, error)
NodemcClip { frames: QList<QList<StickFigureData*>>  (per clip frame, its layers bottom first),
             layer_names, consistent }
NodemcLayersAsVariations(clip, layers)

read file ──► check magic, gunzip (512 MiB inflate cap)
     │
     ▼
PARSE + VALIDATE EVERYTHING FIRST: bounded counts, finite/plausible floats,
  lib/sprite index in range, sprite pixel length == w*h*4, max 8192 px side,
  version/build ≤ 434/121, payload must END EXACTLY at its last byte
  else REJECT "does not end where expected"  ← the guard against unknown variants
  (figures are built only after, so a refused file changes nothing)
     │
     ▼
FIT: the clip's frame is Stick Nodes' 1920x1080 STAGE, y up from its bottom-left corner (the
     embedded thumbnails are exactly that stage at 1/3). McBuild::Map sends the stage centre
     (960, 540) to the canvas centre, y mirrored, with factor = min(1, canvas.w/1920,
     canvas.h/1080): scaled DOWN only, never up. What lies off the stage stays off the canvas
     (still imported and editable). Content bounds do NOT take part.
     Why: Kit Bodega (v431 b117) parks its spare parts below the stage under a "(Her assets
     below here)" note; fitting the content shrank the whole clip to 0.85 and showed them. A
     thickness-0 helper node of Kratos' body reaching 1418 units off the stage had the same effect.
     Measured: every compared clip lands at offset 0,0 against its thumbnail (Abrams, Kit).
     ASSUMPTION: every sample's stage is 1920x1080; no stored stage size was found.
     (the live FitImportedFigures() is NOT used for .nodemc)
     The "contains no figures or sprites" error now comes only from the later check that no
     frame produced a layer.
     │
     ▼
PER FRAME
  GLUE: after each figure object's forward kinematics, ResolveConnectors() snaps connector
     nodes onto their partner nodes (§1.4); the "N connector(s) imported as normal sticks"
     warning stays.
  LAYERS: joins group objects into layers (one StickFigureData each, like .piv).
     bad target / second join of the same child / loop ⇒ join dropped (warning),
     the object becomes its own layer.
     layer order = first object of the group in file order
     z = (object's cumulative base in file order, first = bottom)
         + rank of the node's draw index, all / 100
       (file order = bottom, first object lowest: verified against the Obi-Wan thumbnail)
  COORDINATES: Stick Nodes is Y-UP. One mapping, McBuild::Map: x kept, y mirrored about the
     stage centre (960, 540), then scaled by the FIT factor onto the canvas centre. Sprite angles are negated (a sprite turned
     +a in Stick Nodes turns a counter-clockwise on screen); sprite pixel rows used as stored.
  CURVES: CurveNodeStick() (stkformat.cpp), called with side -1 here (already mirrored);
     .nodes calls it with side +1 (coordinates as stored). A curved LINE/TRAPEZOID/TAPER
     (node types 0, 1, 3, 6) becomes a MULTILINE through 8 interior points of the arc
     (§1.4), each with curvature 1; vertex widths run from the segment's start width to its
     end width (trapezoid start/end, triangle → 0, line = thickness); ends round for round
     segments/TAPER, sharp otherwise. Circles and polygons ignore the curve.
  TREE: root object's first stick = master; its other root children = master stepchildren.
     A joined child object's root children hang on the stick ending at the join node
     (stepchild inherited), or on the parent's own root anchor when joined at the root.
  STYLE: ApplyNodeStyle(), same as .nodes; colour = use_color ? pose colour : object figure
     colour; thickness and trapezoid widths × object scale × fit factor.
     Segment scale (McPose::scale, POSE @34, §1.4) is folded into length/thickness/curve at read
     time; trapezoid widths multiply by it in BuildMcFrame(). Own node only, not inherited.
     Zero-length nodes are dots (hair along the FK absolute angle, McObject::angles; gradient
     LogicalMode), triangles/trapezoids/polygons get NoPen, right triangles: all as §2.3.
     Library polyfills → POLYGON sticks per frame (same rigid approximation as .nodes).
  SPRITES → IMAGE sticks:
     P1 on the sprite centre (= its parent node); line pointed at angle+90° so the image
     is upright in the sprite's frame; line length = longer drawn side;
     img_w/h_scale absorb unequal sx/sy (StickGraphicsItem::CalcImgSize() convention).
     A sprite object showing several sprite images across the clip gets one STICK
     VARIATION per image (named after the sprite, sorted by sprite index), the frame's
     own image live/active (docs/ARCH_VARIATIONS.md).
     Objects joined to a sprite hang where the sprite hangs (one joint: its centre).
     Mirrored (negative scale) and skewed/distorted sprites import plain (warned).
     │
     ▼
CONSISTENCY: a frame's key = its layers' members (type, library index for figures,
  object id, parent id, join node; NOT the sprite index, which may change → stick variations).
  consistent = every frame has the same key AND frame 1 has a layer;
  then layer_names lists the layers.

NodemcLayersAsVariations(clip, layers): layer L of clip frame 1 cloned, plus one FIGURE
  variation per clip frame ("Frame 1".."Frame N", snapshot = CaptureVariation() of each
  frame's layer, first shown).
```

---

## 3. Export logic

### 3.1 Entry and routing (`on_actionsave_triggered`)

```
save dialog: "Stickfigure (*.stck) ; Pivot 5 figure (*.stk) ;
              Pivot 2 figure - Stick Nodes compatible (*.stk) ; Stick Nodes figure (*.nodes)"
        │        (the SELECTED FILTER picks the format — both Pivot dialects share .stk)
        │
        ├─ "Stickfigure"      ──► native .stck (SaveStickFigure), unchanged
        ├─ "Pivot 5"          ──► ExtractStickFigureData() ─► ExportStk(PIVOT5)
        ├─ "Pivot 2"          ──► ExtractStickFigureData() ─► ExportStk(PIVOT2)
        └─ "Stick Nodes"      ──► ExtractStickFigureData() ─► ExportNodes()
                                        │
                        failure ⇒ QMessageBox error; success + warnings ⇒ one joined info box
```

### 3.2 `ExportStk()` — shared front, two serializers

```
guards: non-empty; ≤65535 sticks (PIVOT2: ≤255, suggests Pivot 5 instead)
        │
        ▼
ResolveExportSegments()  — ONE topological pass shared by both dialects:
    emit master first (STK segment 1 IS the origin segment), then repeatedly
    the LOWEST-Z stick whose parent is already emitted
      ⇒ file order == draw order, so no section C is ever needed
    per stick: length=|my_line|, angle=atan2(dy,dx),
      attach joint: master's own stepchildren ⇒ 0 (origin), else parent's index
      geometry guard: p1 vs parent joint mismatch > 0.5px ⇒ ONE warning (STK re-welds)
      type/color per mapping table (LINE→0/6 · CIRCLE→1/3/4 · RECT→6 · TAPER→0 ·
      TRAPEZOID→6 avg width · IMAGE→0 · POLYGON→0 thickness 0, the invisible skeleton ·
      MULTILINE→a CHAIN of welded type-0 segments, one per path edge, thickness = mean
      of the edge's two vertex widths, children attach to the chain's last joint;
      corner curvature has no STK equivalent → warned; approximations counted → warning)
    then, PIVOT5 only, per POLYGON stick (the standard Pivot solid-shape idiom):
      one invisible zero-thickness carrier segment per vertex, parented at the
      skeleton's free-end joint, + one section-B polyfill (brush color, carrier
      joints in outline order); PIVOT2 has no fills ⇒ skeleton only + warning
        │
        ├────────────── PIVOT5 ──────────────┐      ┌───────────── PIVOT2 ─────────────┐
        │ WriteModernPayload():              │      │ WriteV2Payload():                │
        │   flags MINIMIZED like Pivot does  │      │   0x01, count u8                 │
        │   (clear bit0/2/4/8 only if used,  │      │   24-byte records, sequential ids│
        │    bit4 cleared iff polyfills)     │      │   angle normalized to [0,2π)     │
        │   segments, section A = 0,         │      │   type collapses to 0/1          │
        │   section B = polyfills; section C │      │   colors DROPPED → one warning   │
        │   (iff polys): file order with each│      │   uncompressed                  │
        │   fill right after its skeleton    │      └──────────────────────────────────┘
        │   'z' + zlib(level 9)              │
        └─────────────────────────────────────┘
byte-pinned by tests: a default stick reproduces Pivot's own files byte-for-byte
in BOTH dialects (StkExportMatchesPivotBytes / StkExportV2MatchesPivotBytesAndLimits)
```

### 3.3 `ExportNodes()` — newest dialect only (v403 build 72, compressed LE)

Older `.nodes` dialects are deliberately never emitted: one modern writer, no
version switches, maximum compatibility with current Stick Nodes.

```
guards: non-empty; ≤65535 sticks
        │
        ▼
1  draw_order_index = rank of each stick by (z, list position); root joint = 0
2  build the node tree:
        root (type −1, at master's P1)
          ├─ master ..................... FORCED first root child (a reader takes
          ├─ master's stepchildren        the first child as the main branch)
          └─ orphans (warn)               everyone else under its parent's node
3  per stick, resolve BOTH pose representations from one offset:
        offset      = p2 − parent_node_position   (SAM y-down)
        local_x/y   = (offset.x, −offset.y)       (cached representation, y UP)
        length      = |offset|
        global θ    = atan2(−offset.y, offset.x) in degrees (counter-clockwise, y up)
        (all via PlaceNode(): normal nodes, MULTILINE chain links, polyfill carriers)
        local_angle = θ(self) − θ(parent node)    (authoritative representation)
     ⇒ identical geometry whichever one Stick Nodes trusts
4  type mapping: LINE→0/1 by cap · CIRCLE→2 + circle_is_hollow=1 (NoBrush) / 4 (filled; fill color =
   brush, outline color = pen, use_circle_outline=1) · RECT/TRAPEZOID/TAPER→6
   with exact f32 start/end widths (+rounded-end flags for TAPER) · IMAGE→0+warn ·
   POLYGON→0 thickness 0 (invisible skeleton) + one invisible carrier node per
   vertex (child of the skeleton node) + one polyfill trailer record referencing
   them by draw index (anchor = the first vertex carrier, which takes over the polygon's draw
   index; the invisible skeleton gets a new one at the end; the other carriers are the
   attached vertices; use_polyfill_color=1, brush color) ·
   MULTILINE→a CHAIN of type-0 nodes (one per path edge, thickness = mean of the
   edge's vertex widths, curvature warned away; children attach to the last node).
   NOTE: whether Stick Nodes itself reads the polyfill trailer from compressed
   files is still on the §7.13 manual-check list (sticknodes-rs only does so in
   its uncompressed branch); our own importer round-trips it.
   thickness is an INTEGER: sub-pixel pen widths round UP to 1 (+warning)
5  WriteNodeRecord(): every v403/b72 field in exact stream order; features we
   don't have are written NEUTRAL, not zero-blind — multipliers = 1.0, so a
   reader that applies them anyway cannot zero the figure out; one i32 connector
   flag (0) per child
6  emit depth-first pre-order with an EXPLICIT stack; emitted-node count must
   equal stick count + 1 or the tree had a cycle ⇒ REJECT
7  trailer: poly_count i32 = 0, connector_count i32 = 0
8  container: bare zlib stream (no marker byte) — the modern SN container
```

---

## 4. Defensive rules (all formats)

| # | rule |
|---|------|
| 1 | Every read goes through the bounds-checked `ByteCursor`; overrun latches a fail flag checked at section boundaries — clean error, never UB. |
| 2 | Unknown layout ⇒ reject, never guess: modern-STK unknown flag bits; `.nodes` version/build above 434/121; `.nodemc` above 434/121 or a payload not ending at its last byte; non-`z`, non-v2, non-plausible containers. |
| 3 | Structural sanity: counts within budget (65535; v2 = 255 by construction), parent references only to earlier segments, v2 ids sequential, exact v2 size equation, `.nodes` child_count ≥ 0 and cumulative budget. |
| 4 | Numeric sanity: lengths/thicknesses/angles finite and within plausible magnitude, `.nodes` scale ∈ (0, 1000]. |
| 5 | No recursion over untrusted data: `.nodes` import AND export walk the tree with explicit stacks. |
| 6 | Import converts before any UI mutation; failures leave the animation untouched. `.nodemc` builds figures only after the whole payload validated. |
| 7 | Unknown-but-skippable content (STK section A, `.nodes` trailing sections, trailing bytes) is skipped with a warning, keeping the figure. |
| 8 | Export writes neutral (not zero) values into foreign-only behavior fields, and refuses inconsistent trees (unreachable/cyclic sticks) instead of writing garbage. |

## 5. Warning catalog (shown once per file, joined)

| trigger | direction |
|---|---|
| N polygon fills imported as polygon sticks (rigid, one-joint attach) | import (STK modern, .nodes) |
| N polygon fills skipped (unresolvable node references) | import (.nodes) |
| N stretchy / locked / connector nodes degraded | import (.nodes) |
| N unknown-type or shape segments approximated | import (both) |
| trailing/unrecognized data ignored (a `.nodes` connector table that fills the file's tail does not trigger it) | import (both) |
| embedded images not imported | import (.nodemc) |
| polygon fills as polygon sticks | import (.nodemc) |
| N joins unresolved, objects kept as separate layers | import (.nodemc) |
| N mirrored sprite placements unmirrored | import (.nodemc) |
| N skewed/distorted sprites undistorted | import (.nodemc) |
| stretchy / lock / connector / shape counts (once per library figure used, not per frame) | import (.nodemc) |
| images / rects / tapers / trapezoids exported as plain segments | export (.stk) |
| N polygon sticks exported as polygon fill + invisible vertex segments/nodes | export (PIVOT5, .nodes) |
| polygon fills unsupported: polygons exported as invisible segments | export (PIVOT2) |
| N multi-line sticks exported as chains of welded segments | export (all) |
| curved multi-line corners exported as sharp angles | export (all) |
| squashed circles (ellipses) exported as plain circles | export (both) |
| colors discarded / square caps lost / invisible sticks | export (PIVOT2) |
| sub-pixel widths rounded up to 1 | export (.nodes) |
| detached stick geometry re-welded | export (both) |

## 6. Verification

- Automated tests (`Stk*`, `Nodes*`) over 16 real sample files: per-feature
  import assertions, corrupt-file rejection (truncation, bombs, bad references,
  unknown variants), full export↔import round-trips (including the 91-stick
  Zed-Stickman through the `.nodes` writer, endpoint drift < 0.75 px), and two
  byte-identity pins against files Pivot itself wrote.
- `.nodes` v434: `NodesV434FileImportsWithoutTrailingWarning` (4.3.4 sample, connector table
  consumed, no trailing warning).
- `.nodes`/`.nodemc` segment scale and shapes: `NodesSegmentScaleScalesOnlyItsNode` (.nodes record
  with segment scale + .nodemc pose), `NodesRightTriangleAndDotGradient`;
  `NodesGradientSegmentImportsAsAGradient` now pins the measured direction (gradient colour at P1).
- `.nodemc`: `NodemcClipImportsPosesSpritesAndVariations`, `NodemcInconsistentAndRefusedClips`,
  `NodemcFramesImportIsOneUndoStep`, `NodemcCurvedSegmentsBecomeArcs` (curve 50 → MULTILINE
  with 8 interior vertices, 5 px sagitta on the left of the segment; a sprite turned 90° CCW
  points right), `NodemcStageMapsOntoTheCanvas` (the stage maps onto the canvas; an object
  parked at (5000, -3000) stays off it and does not shrink the clip; a 960x540 canvas puts
  the stage at 0.5). They use synthetic gzip clips built in the test (figure
  "arm" + sprites "red"/"blue", 2 frames). Real sample clips are NOT in the repo (third-party
  content).
- Measured against the per-frame thumbnails embedded in five sticknodes.com clips, the import now
  matches their bounding boxes within 1-3 thumbnail px (Abrams 494x177 vs 495x178, Kratos 461x287
  vs 461x288, Eren 68x334 vs 69x335; Kit Bodega: thumbnails 2 and 3 match frames 3 and 5 at
  123x329 vs 123x330 and 163x330 vs 164x331, offset 0,0; Yeezatron's Spider-Man (4.3.4 v434 b121,
  1 frame, 6 objects) at 47x313 vs 48x314, offset 0,1, with no import change needed: its remaining
  mismatches are anti-aliasing only, see the thumbnail note in §1.4). The clips are third-party and not in the repo.
- Manual checks that still need a real app (plan §7.13): open exports in Pivot
  Animator 5 / Stick Nodes; confirms the STK opacity direction, draw-order
  direction, and hollow-circle hypotheses documented in the plan.

### Known limits

- `.nodemc` sprite object size for v424..426 and v428..429 is assumed 125 bytes (samples: v423 =
  124, v427 = 125, v430+ = 157).
- `triangle_upside_down` on a triangle (base at P2, tip at P1) is inferred from the name and the
  half-arc rule, NOT verified: Eren's upside-down triangles are under 1.5 thumbnail px.
- Sprite flips/distortion, stretch and Stick Nodes' per-frame tweening are not imported.
- `.nodes` offsets are y UP (feet at negative y; checked on Zed-Stickman v224, a v264 and a v434
  Kakyoin file). The importer negates `local_y`; the exporter mirrors back. Files exported by
  older SAM builds are upside down in Stick Nodes.
- `.nodemc` connector gluing is inferred from one clip; connector percent/method/reversed are not read.
- `.nodes` import does not glue connectors (the table is only consumed).
- The curve rule (sagitta = curve value in figure units) and the half_arc/trapezoid/polyfill
  rules were measured on sticknodes.com thumbnails only; there is no spec.
- In variations mode a clip frame's root translation is lost (a figure variation is placed
  on the layer's master P1).
