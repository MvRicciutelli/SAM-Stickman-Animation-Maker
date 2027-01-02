#ifndef MYVIEW_H
#define MYVIEW_H


#include <QGraphicsView>
#include <QPointF>
#include <QMouseEvent>
#include <QGraphicsItem>
#include <QLineF>
#include <QUndoStack>
#include <QSet>
#include <QTimer>
#include <functional>
#include <StickFigure.h>
#include <animation.h>

// --- Tool ids stored in `tool` and set by SetTool(); the toolbar button slots in
// --- widget.cpp map each button to one of these. mousePressEvent/mouseMoveEvent/
// --- ChangeTool() all switch() on the active id.
#define DRAW 5          ///< draw a straight segment (2 clicks: origin, then free end)
#define DRAWCIRCLE 6    ///< draw a circle-typed stick (StickData::CIRCLE)
#define ELONGATE 19     ///< drag the free end to change only a stick's length
#define DRAWIMG 7       ///< draw an image stick from image_draw_buffer (StickData::IMAGE)
#define MANIPULATE 8    ///< drag the free end, carrying the stick's children along
#define ROTATE 9        ///< rotate the whole selected figure around its master
#define SCALE 10        ///< scale the whole selected figure
#define NOTOOL 4        ///< default: click to select, drag to rotate a single stick/subtree
#define CLAMP 20        ///< like NOTOOL but rotates only the clicked stick (no children)
#define MOVESCENE 11    ///< translate every figure in the frame together
#define ROTATESCENE 12  ///< rotate every figure in the frame around the canvas centre
#define SCALESCENE 13   ///< scale every figure in the frame around the canvas centre
#define JOIN 14         ///< weld the current figure onto the one clicked next (MergeStickFigures)
#define SPLIT 15        ///< break the current figure at the selected stick (SplitStickFigures)
#define DRAWRECT 16     ///< draw a rectangle-typed stick (StickData::RECT)
#define DRAWTRAPEZOID 17 ///< draw a trapezoid-typed stick (StickData::TRAPEZOID)
#define DRAWTAPER 18    ///< draw a tapered stick (StickData::TAPER)
#define DRAWPOLY 21     ///< draw a polygon-typed stick (StickData::POLYGON): 2 clicks for the
                        ///< base line, then every click adds a vertex until Enter/Esc/double
                        ///< click/click-near-start; on an existing polygon it inserts vertices
                        ///< (19/20 would collide with ELONGATE/CLAMP)
#define DRAWMULTI 22    ///< draw a multi-line stick (StickData::MULTILINE): every click extends
                        ///< the path until Enter/double click (finalize) or Esc (cancel = the
                        ///< stick is deleted); on an existing multi-line it inserts a vertex at
                        ///< the middle of the nearest segment, drag adjusts, Alt+click deletes.
                        ///< Clicking a vertex handle (mid-session, or on a finished line
                        ///< without dragging) makes the next clicks grow a BRANCH from it;
                        ///< the P2 handle goes back to extending the main line
#define DRAWFREEHAND 24 ///< draw an invisible 2-click stick, then enter draw mode to paint a
                        ///< raster image on it (StickData::FREEHAND); id == the stick type,
                        ///< same tool-id==type convention DRAWIMG/IMAGE use
#define DRAWTEXT 25     ///< draw a text stick (StickData::TEXT): 3 steps — origin click,
                        ///< free-end click, then a prompt for the paragraph. The skeleton
                        ///< is only visible during the 2-click preview; id == the stick
                        ///< type, same convention as DRAWIMG/DRAWFREEHAND
#define DRAWVECTOR 30   ///< draw a vector stick (StickData::VECTOR): 2 clicks for the stick, then
                        ///< vector draw mode (MyView::VT_PEN) until Esc/Enter/double click/tool
                        ///< switch; id == the stick type, same convention as DRAWTEXT
#define PANVIEW 26      ///< drag to pan the VIEW: only the viewport moves, the frame is untouched
#define ROTATEVIEW 27   ///< drag to rotate the VIEW about the viewport centre (Shift: 15° steps);
                        ///< unlike ROTATESCENE no figure moves, renders/exports never see it
#define ZOOMVIEW 28     ///< drag to zoom the VIEW: right/up = in, left/down = out (Shift: 10% steps)
#define DISPLACE 29     ///< select like NOTOOL, then move/turn the current stick's drawn shape with its
                        ///< handles: edits its Stick Transform (local_xf, or global_xf when displace_global)
#define FREEZE 31       ///< click a stick to freeze it (StickData::frozen), one undo step per change
#define UNFREEZE 32     ///< click a stick to unfreeze it
#define DRAW_IK 23     ///< creates/edits inverse-kinematics chains (StickData::IK_START/
                        ///< IK_NODE/IK_TARGET_ON/IK_TARGET_OFF): first click on an eligible
                        ///< stick's start handle begins a chain, second click on a
                        ///< descendant stick commits it; clicking an existing target
                        ///< toggles it on/off, Alt+click on one deletes the whole chain
// --- Layer reorder directions passed to MoveStickFigureZ().
#define MODE_DOWN 1     ///< move the selected layer one step down (towards the back)
#define MODE_UP 0       ///< move the selected layer one step up (towards the front)
#define MODE_TOP 2      ///< send the selected layer all the way to the front
#define MODE_BOTTOM 3   ///< send the selected layer all the way to the back

// --- Structural tag carried by every undo entry; StoreUndo() records which kind of
// --- change is about to happen and RestoreFrameSnapshot() dispatches on it.
#define CMD_SIMPLE 0        ///< in-place edit, current frame stays (move/scale/rotate/add-remove stick)
#define CMD_ADDFRAME 1      ///< a frame was created (undo must delete it again)
#define CMD_DELETEFRAME 2   ///< a frame was removed (undo must recreate it)
#define CMD_MOVETOFRAME 3   ///< a frame's whole content changed, no frame added/removed

// --- Direction passed to RestoreFrameSnapshot(), telling apart the two halves of the
// --- add/delete-frame pair (an undo of an add == a redo of a delete, and vice versa).
#define MODE_REDO 0
#define MODE_UNDO 1

// --- Which graphic attribute SetGraphics() copies from my_pen/my_brush onto a stick.
// --- The two "colour" ones copy the whole QPen paint / QBrush, not just a QColor: since
// --- the Style column's type combo boxes can make either a pattern, a gradient or an
// --- image, a setColor() call would be a no-op on exactly those. The names are kept as
// --- they were to leave every call site in widget.cpp untouched.
#define ATTRIBUTE_PENCOLOR 0    ///< the stroke's whole paint (brush + the Qt::NoPen state), via CopyPenPaint()
#define ATTRIBUTE_PENWIDTH 1    ///< the stroke's thickness only
#define ATTRIBUTE_BRUSHCOLOR 2  ///< the fill's whole QBrush, by plain assignment
#define ATTRIBUTE_BRUSHSIZE 3   ///< unused; kept so the numbering of the three above never shifts

/**
 * @brief One open animation, i.e. one tab of the canvas. MyView shows exactly one of them,
 *        the active document (MyView::active_document); the others are parked.
 *
 * While a document is active the app-wide state describes it: the globals W/H, my_rect and the
 * scene rect, the rows of my_frame_widget_list, MyView::my_animation and MyView::undo_stack.
 * MyView::ActivateDocument() moves that state in and out. Parked, the canvas size waits in
 * Animation::width/height, the frame rows in frame_rows and the view navigation below.
 * The copy/paste buffers are deliberately NOT here: they stay on MyView and Widget, which is
 * what lets a paste reach another animation.
 */
struct AnimationDocument {
    Animation *animation = nullptr; ///< owned
    QUndoStack *undo = nullptr;     ///< owned; MyView::undo_stack points here while active
    QString path;                   ///< .sam file of the animation, empty until it is saved or loaded
    int op_count = 0;               ///< undo-stack changes since the last save: > 0 means unsaved work
    int untitled_number = 0;        ///< "Untitled N" while path is empty
    // ---- parked state: meaningful only while the document is NOT active ----
    QList<QListWidgetItem*> frame_rows; ///< the frame list rows, taken out of my_frame_widget_list; owned while parked
    QTransform view_xf;             ///< the view transform (zoom, rotation) when the document was left
    QPointF view_centre;            ///< scene point at the viewport centre when it was left
    float zoom = 1;                 ///< zoom_lvl when it was left
    bool has_view = false;          ///< false until the document is first left: a new one starts on ResetView()
};

/**
 * @brief The animation canvas: a QGraphicsView that owns the whole document and turns
 *        mouse/keyboard gestures into edits of the live Animation.
 *
 * MyView is the hub of the app. It owns the `Animation` (frames → figures → sticks,
 * see animation.h / frame.h / StickFigure.h / stickdata.h) and is the one place raw
 * input becomes a model change: the `mousePressEvent`/`mouseMoveEvent`/
 * `mouseReleaseEvent`/`keyPressEvent`/`wheelEvent` overrides switch on the active
 * `tool` and drive the matching StickFigure/StickData operation, wrapping each gesture
 * in a `StoreUndo()`/undo_stack entry.
 *
 * The surrounding UI talks to it from two sides: the toolbar/panels in widget.cpp
 * (`view->...`) trigger tools and edits, and the menu in mymainwindow.cpp handles
 * file/export. Only sticks actually on screen get a `StickGraphicsItem` view, attached
 * through `FramePresenter::AttachView()`; everything MyView stores for undo/copy/library
 * is pure data (`FrameData`/`StickFigureData`/`StickData`). See CLAUDE.md for the full
 * data-model and undo design.
 */
class MyView : public QGraphicsView
{
    Q_OBJECT
public:
    /**
     * @brief Builds the empty canvas: creates the Animation, the default pen/brush, the
     *        undo stack and the autosave hook.
     * @param parent parent widget (Qt ownership).
     */
    explicit MyView(QWidget *parent = nullptr);

    /**
     * @brief Tears the document down: detaches every handle, then deletes all frames,
     *        the Animation and the copy/library buffers.
     */
    ~MyView();

    unsigned int tool = NOTOOL; ///< active tool id (one of the DRAW/ROTATE/... constants)

    /**
     * @brief True while playback is running (raised by MySleeper for the whole playback):
     *        MoveToFrame() skips the interactive-only work (icons, handles, onion
     *        skins, list selection) for the duration. Formerly the free global
     *        `play_back` (widget.cpp), now owned by the class that consumes it.
     */
    bool play_back = false;

    /**
     * @brief Leaves the current tool cleanly, then activates a new one.
     * @param new_tool one of the tool-id constants above.
     *
     * Calls ChangeTool() first so a half-drawn stick or tool-specific UI is cancelled
     * before the switch. Called from the toolbar button slots in widget.cpp.
     */
    void SetTool(int new_tool);

    /**
     * @brief Back to the default view: 1:1 zoom, no rotation, no pan (canvas centred).
     *
     * View-only, like the PANVIEW/ROTATEVIEW tools: nothing in the document changes.
     * Called by the "Reset zoom" button.
     */
    void ResetView();

    /**
     * @brief The view's current rotation.
     * @return degrees, clockwise on screen (QGraphicsView::rotate()'s sense), in (-180, 180].
     */
    qreal ViewAngle() const;

    /**
     * @brief The view's current zoom.
     * @return the scale factor (1 = 1:1), whatever the rotation.
     */
    qreal ViewZoom() const;

    Animation * my_animation; ///< the ACTIVE document's root (active_document->animation): owns the frame list (animation.h)

    // ---- open animations (tabs) ----------------------------------------------------------
    QList<AnimationDocument*> documents;          ///< every open animation, in tab order; owned
    AnimationDocument *active_document = nullptr; ///< the one on screen; never null after construction

    /**
     * @brief Creates an empty animation (no frame) with its own undo stack and appends it to
     *        documents. It is NOT activated: the caller activates it and adds the first frame.
     * @return the new document, owned by this view.
     */
    AnimationDocument *NewDocument();

    /**
     * @brief Puts @p doc on screen in place of the active document. No-op when it already is.
     * @param doc a document of `documents`.
     *
     * The outgoing document is left while it is still active (draw/vector/polygon/IK sessions and
     * a half-drawn stick end on it, as on a frame change), then parked: its frame rows, canvas
     * size and view navigation. The incoming one gets the globals, the rows and the view back and
     * its current frame is entered. The active tool and the copy buffers carry over.
     */
    void ActivateDocument(AnimationDocument *doc);

    /**
     * @brief Frees an INACTIVE document: its frame rows, frames, animation and undo history, and
     *        removes it from `documents`.
     * @param doc a parked document; never the active one (activate another first).
     *
     * Deliberately not Animation::DeleteFrame()/ClearAnimation(): those clear the scene and the
     * widget lists, which belong to the active document.
     */
    void DestroyDocument(AnimationDocument *doc);

    /**
     * @brief Deletes the selected figure layer from the current frame and its list row.
     *
     * Refuses to remove the last remaining layer (a frame must keep at least one
     * figure). Also reached from keyPressEvent() when Delete is pressed on a master
     * stick, and from the JOIN tool after a merge. Selection is moved to a surviving
     * layer so a following Move-Layer works on the right row.
     */
    void DeleteStickFigure();

    /**
     * @brief The one way a variation is edited (the Variations tab): runs @p edit on figure
     *        @p figure of the current frame AS DATA, then rebuilds the frame from that data through
     *        the undo-restore path (RestoreFrameSnapshot()), as one undo step.
     *
     * Rebuilding instead of patching the live figure is what keeps every pointer honest: a
     * variation can replace a stick's type or a whole figure's sticks, and the restore path is the
     * one that already rebuilds views, handles, layer groups, total_sticks and the selection after
     * every undo. Draw mode and vector mode are left first, as ConvertStick() does.
     * @return false when @p figure is not in the current frame (nothing happens).
     */
    bool EditVariations(StickFigure *figure, const std::function<void(StickFigureData &)> &edit);

    /**
     * @brief EditVariations() on the selected stick (SingleSelectedStick()): @p edit gets that
     *        stick's data copy, which stays the current stick.
     * @return false with no single selected stick.
     */
    bool EditStickVariations(const std::function<void(StickData &)> &edit);

    /**
     * @brief The one stick "Copy sticks"/"Paste sticks" and the Variations tab act on.
     * @return the current stick, or nullptr when there is none, a multi-selection is active, or
     *         it is still being drawn (it joins stick_list only at the second click).
     */
    StickData *SingleSelectedStick() const;

    /**
     * @brief Deletes variation @p index of the selected stick; the last one deletes the stick
     *        itself, as the Delete key does (a master: its whole layer when there are others).
     */
    void DeleteStickVariation(int index);

    /**
     * @brief Deletes variation @p index of the current figure; the last one deletes the layer
     *        (DeleteStickFigure(), which keeps the frame's last layer).
     */
    void DeleteFigureVariation(int index);

    QPen    my_pen;   ///< current pen pushed onto newly drawn sticks and applied by SetGraphics()
    QBrush  my_brush; ///< current brush, same role as my_pen; both edited from widget.cpp's panels
    qint32  my_vertex_cap = StickData::CAP_ROUND; ///< StickData::VertexCap given to the vertices DRAWMULTI draws (branch vertices are always round)
    /**
     * @brief Current value of StickData::brush_follows_stick: same role as my_pen/my_brush,
     *        i.e. what a newly drawn stick inherits and what SetGraphics() applies.
     *
     * One flag for the pen and the brush together, matching the field it feeds. Driven by
     * the "Texture follows stick" check box at the top of the Style column.
     */
    bool    my_brush_follows_stick = true;
    /**
     * @brief Current value of StickData::texture_tiled: same role as my_pen/my_brush, i.e.
     *        what a newly drawn stick inherits and what SetGraphics() applies.
     *
     * Driven by the "Tile" check box of TextureOptionsDialog, the only control that edits it.
     */
    bool    my_texture_tiled = true;
    /**
     * @brief Current value of StickData::stroke_brush: same role as my_pen/my_brush, i.e. what a
     *        newly drawn stick inherits and what SetGraphics()'s ATTRIBUTE_PENCOLOR applies.
     *
     * A null `stamp` — the default — is "no brush border", so until the Border type combo's
     * "Brush" entry is used this rides along costing nothing. Driven by BrushStrokeDialog, which
     * is also where the tip is picked (from the same .abr library draw mode uses).
     */
    BrushStroke my_stroke_brush;

    // ---- texture arrow handle (fill and stroke) --------------------------------------
    // A pattern/gradient/image has three numbers that no handle showed: offset, angle
    // and scale. The arrow makes them a single gesture — the tail is the offset, the
    // direction the angle, the length the scale — and shows their current value at rest too.
    // They live here and not on StickData because they are INTERFACE state (which handles
    // to show), not drawing state: nothing that is saved or exported changes.
    bool show_fill_texture_arrow = false;   ///< draw/grab the fill's texture arrow ("Show texture handle", Fill group)
    bool show_stroke_texture_arrow = false; ///< same for the stroke's ("Show texture handle", Border group)

    /**
     * @brief The two arrow endpoints for one of the current stick's textures, in scene coords.
     * @param for_fill true for StickData::brush, false for the pen's paint.
     * @param tail out: the arrow's start — the texture's offset.
     * @param tip out: the arrow's end — direction is the texture's angle, length its scale.
     * @return false when there is no arrow to draw: no current stick, no live view, that group's
     *         check box off, or a brush with no geometry to point at (a solid colour or
     *         Qt::NoBrush). Both a texture and a gradient get one, but NOT through the same
     *         field: ReadArrow()/WriteArrow() go to QBrush::transform() for a texture and to the
     *         gradient's own geometry for a gradient, because a gradient's transform acts in its
     *         0..1 box space, where a scene-unit offset would mean that many whole bounding
     *         boxes. The numeric editors (TextureOptionsDialog, GradientDialog) stay the place
     *         for exact values; this is for aiming.
     *
     * Public because Widget's check boxes and the tests both need to ask about the arrow;
     * MyView itself uses it from drawForeground() and from the hit test.
     */
    bool TextureArrowPoints(bool for_fill, QPointF *tail, QPointF *tip) const;

    /**
     * @brief Scene point an offset of (0,0) puts the arrow's tail on: beside the stick's
     *        midpoint, pushed out along its normal by a grab radius or two, on the side the
     *        arrow points to.
     * @param stick the stick the arrow belongs to; must be non-null.
     * @param angle the texture's rotation in degrees — it decides which of the two sides.
     *
     * A display anchor, not a claim about the texture: the offset the arrow reports is always
     * exactly `tail - anchor`, so dragging it is exact whatever the anchor is. It is NOT P1 and
     * NOT the bare midpoint because the arrow is the lowest-priority thing on the canvas to
     * grab, so an anchor coinciding with any higher-priority handle would be permanently
     * shadowed by it and the offset could never be dragged at all — see TextureArrowPoints().
     */
    QPointF TextureArrowAnchor(const StickData *stick, qreal angle) const;

    /// The set the DISPLACE tool edits: global_xf when true, local_xf otherwise. Widget keeps it in
    /// step with the Stick Transform tab's Local | Global bar, so the tab shows what the tool edits.
    bool displace_global = false;
    /**
     * @brief Where the DISPLACE tool's two handles are, in scene coordinates.
     * @param centre out: the drawn shape's centre (StickData::DrawnCentre()), the move handle.
     * @param knob out: the rotation knob, a screen-constant distance from the centre along the
     *        drawn stick's direction.
     * @return false when there are no handles: another tool, draw mode, or no live current stick.
     *
     * Public for the same reason TextureArrowPoints() is: the tests aim at the handles.
     */
    bool DisplaceHandles(QPointF *centre, QPointF *knob) const;

    StickFigureData* copy_stick_figure_buffer = nullptr; ///< owned copy-paste buffer (pure data since Phase 2b)
    StickFigureData* stick_copy_buffer = nullptr; ///< owned "Copy sticks" buffer (ExtractStickBranch()): master_stick is the copied stick; nullptr until the first copy

    /**
     * @brief "Copy sticks" (Transform tab): buffers the selected stick and every stick hanging
     *        from it, replacing the previous copy. Takes no undo step: the document is unchanged.
     * @return an empty string on success, or why nothing was copied (no single stick selected);
     *         the caller shows it as a warning.
     */
    QString CopyStickBranch();

    /**
     * @brief "Paste sticks" / "Paste sticks at origin" (Transform tab): pastes a copy of the
     *        buffered branch at the selected stick, as one undo step, and selects the pasted root.
     * @param at_origin false: the copy hangs from the stick's end. true: from the stick's origin,
     *        i.e. beside it on its parent; on the master, from its origin as a stepchild chain
     *        (see GraftStickBranch()).
     * @return an empty string on success, or why nothing was pasted (nothing copied yet, or
     *         neither a single stick nor an empty layer selected); the caller shows it as a warning.
     *
     * With no stick selected and an empty current layer, both buttons paste the branch into that
     * layer as it was copied, its root becoming the master. The buffer is left as it is, so the
     * same branch can be pasted again, in any frame or figure.
     */
    QString PasteStickBranch(bool at_origin = false);

    // ---- Freehand draw mode (myview.cpp) ---------------------------------------------
    // A FREEHAND stick is an IMAGE-like raster stick painted interactively. Draw mode is
    // a modal state (independent of `tool`): while active, every mouse/key event is
    // intercepted here and the tool switch is bypassed. See EnterDrawMode()/ExitDrawMode().
    bool draw_mode = false;                 ///< true between EnterDrawMode() and ExitDrawMode()
    StickData *draw_target = nullptr;       ///< the FREEHAND stick being painted (nullptr outside draw mode)
    QImage *draw_canvas = nullptr;          ///< &draw_layer_canvas during the session (nullptr outside it); painted in place (live)
    /**
     * @brief The active layer's pixels while it is being painted: the working copy of
     *        draw_target->freehand_layers[draw_layer].image.
     *
     * Owned here, not a pointer into the layer list: that list is implicitly shared with every
     * clone (undo snapshots, onion and icon renders), so painting through a pointer into it would
     * reach the clones, and any detach would leave the pointer dangling. SyncDrawCanvas() writes it
     * back (copy-on-write, free) at every draw-local undo step; paint() shows it for the active layer.
     */
    QImage draw_layer_canvas;
    int draw_layer = 0;                     ///< index into draw_target->freehand_layers the tools paint on
    QRectF draw_region;                     ///< scene rect the canvas covers (the enter-time visible viewport)

    QPointF SceneToCanvas(const QPointF &scene) const; ///< scene coord -> raw canvas pixel (every layer shares the grid)
    QPointF CanvasToScene(const QPointF &canvas) const; ///< raw canvas pixel -> scene coord

    /// @brief Writes draw_layer_canvas back into the active layer, as the whole grid at origin 0
    ///        (copy-on-write: no pixels copied).
    void SyncDrawCanvas();
    /**
     * @brief Loads the active layer into draw_layer_canvas, expanded to the whole canvas (after the
     *        layer list or draw_layer changed). Any OTHER layer still holding a whole canvas is cut
     *        back to its own pixels first, so a session holds one full canvas, the active one.
     */
    void LoadDrawCanvas();
    /**
     * @brief Makes the draw target's record match the screen without ending the session: the
     *        working canvas back into its layer (not while a pixel float is lifted: the layer
     *        then still holds those pixels) and the composite rebuilt. No-op outside draw mode.
     *        Called before a save or a library add, which read the record.
     */
    void FlushDrawSession();
    /**
     * @brief Makes layer @p index the one the tools paint on. Not an undo step; a floating pixel
     *        selection is committed into the layer it was lifted from first. No-op outside draw mode.
     */
    void SetDrawLayer(int index);

    // ---- Freehand layers (draw-mode panel). Each edit needs draw mode (the panel enters it
    // first), is one draw-local undo step, and ends with FreehandLayersChanged. Indices are into
    // draw_target->freehand_layers (0 = bottom). ----
    /// @brief Adds a transparent layer above the active one and makes it active. @return false outside draw mode.
    bool AddFreehandLayer();
    /// @brief Deletes the layers at @p indices; the last remaining layer is never deleted. @return false when nothing was deleted.
    bool DeleteFreehandLayers(QList<int> indices);
    /// @brief Moves layer @p index by @p delta places (> 0 = towards the front). @return false when it did not move.
    bool MoveFreehandLayer(int index, int delta);
    /// @brief Shows or hides one layer. No-op when unchanged.
    void SetFreehandLayerVisible(int index, bool visible);
    /// @brief Renames one layer. No-op when unchanged.
    void RenameFreehandLayer(int index, const QString &name);
    /**
     * @brief Mirrors the layers at @p indices on screen, together about the centre of their
     *        painted pixels' joint scene bounding box.
     * @param horizontal true = left/right, false = top/bottom.
     * @return false when nothing was flipped (no valid index, or nothing painted on them).
     */
    bool FlipFreehandLayers(const QList<int> &indices, bool horizontal);
    /// @brief Copies the layers at @p indices into freehand_clipboard, placed in the scene. @return how many.
    int CopyFreehandLayers(QList<int> indices);
    /**
     * @brief Pastes freehand_clipboard as new layers on top, where they were painted (any freehand,
     *        any frame). The clipboard stays, so it can be pasted again.
     * @return an empty string on success, or why nothing was pasted.
     */
    QString PasteFreehandLayers();
    /**
     * @brief Masks layer @p index with layer @p mask (-1 = no mask).
     * @return false when nothing changed: out of range, unchanged, or a mask closing a loop.
     */
    bool SetFreehandLayerMask(int index, int mask, bool inverted);
    /// @brief Turns per-layer depth on or off (StickData::vector_depth_enabled).
    void SetFreehandDepthEnabled(bool enabled);
    /// @brief Gives the layers at @p indices the frame-wide depth @p depth (clamped to MINDEPTH..MAXDEPTH).
    void SetFreehandLayerDepth(const QList<int> &indices, double depth);
    /// @brief Puts every layer back at the stick's own depth. No undo step when none had an offset.
    void ResetFreehandLayerDepths();

    QList<FreehandLayer> freehand_clipboard; ///< filled by CopyFreehandLayers(), each layer cut to its own pixels (masks as clipboard places); survives frame changes
    QTransform freehand_clip_to_scene;       ///< source grid pixel (top-left addressing) -> scene, at copy time; a clipboard layer's pixel p is grid pixel p + origin
    // brush state — edited live by DrawModeWidget's controls (widget.cpp):
    bool draw_eraser = false;               ///< eraser sub-tool (composites DestinationOut)
    bool draw_pressure_size = true;         ///< pen-pressure-drives-size checkbox (Phase 3); ignored on mouse input
    bool draw_pressure_opacity = true;      ///< pen-pressure-drives-opacity checkbox (Phase 3); ignored on mouse input
    double draw_pressure_val = 1.0;         ///< live pen pressure 0..1 from tabletEvent; 1.0 on mouse (reset each stroke)
    int draw_brush_size = 20;               ///< stamp diameter in scene units
    int draw_brush_opacity = 100;           ///< 0..100
    int draw_brush_spacing = 25;            ///< dab pitch, % of the (pressured) stamp diameter; lower = smoother/slower stroke
    int draw_eraser_softness = 0;           ///< 0..100: eraser edge feather (0 = the tip as it is)
    QImage draw_brush_stamp;               ///< grayscale-alpha stamp mask (built-in soft round in Phase 1)
    // built-in round tip, Photoshop-style: hardness/roundness are baked into the stamp by
    // MakeRoundBrush() (so the panel rebuilds it when they change), angle and both jitters
    // are applied per dab in StampBrush() and therefore work on imported .abr tips too.
    int draw_brush_hardness = 75;           ///< % of the radius that stays fully opaque before the feathered edge
    int draw_brush_roundness = 100;         ///< % of the tip's minor axis (100 = circle, lower = flatter ellipse)
    int draw_brush_angle = 0;               ///< tip rotation, degrees
    int draw_brush_size_jitter = 0;         ///< % of random per-dab size reduction (0 = every dab at the dialled size)
    int draw_brush_angle_jitter = 0;        ///< % of random per-dab rotation (100 = anywhere in the full circle)

    /** @brief Builds a soft round grayscale-alpha stamp: the built-in brush, and the panel's
     *  preview icons. Takes hardness/roundness explicitly (rather than reading the members) so
     *  the panel can render a preset's tip without first making it the active brush.
     *  @param size stamp diameter in pixels.
     *  @param hardness 0..100, % of the radius that stays fully opaque before the feather.
     *  @param roundness 1..100, % of the tip's minor axis (100 = circle).
     *  @return ARGB32 premultiplied mask, black with the coverage in its alpha channel. */
    static QImage MakeRoundBrush(int size, int hardness, int roundness);

    bool stickfig_lasso = false;            ///< figure-selection rubber band: false=rect, true=lasso (menu checkbox)

    // ---- Pixel selection & free-transform (draw-mode only) ---------------------------
    // Four selection sub-tools (rectangle, lasso, polygon, magic wand) mark a set of canvas pixels; the
    // transform sub-tool wraps that selection in a move/scale/rotate gizmo. Entirely separate from
    // stick/frame selection and alive only while draw_mode is: any exit, a switch to
    // brush/eraser, or Ctrl+D discards it. Shift adds to / Alt subtracts from the current selection.
    /// @brief Draw-mode sub-tools, selected by SetDrawTool() (draw-mode panel buttons,
    /// widget.cpp). DT_SEL_* and DT_WAND select pixels, DT_TRANSFORM drives the gizmo; DT_BRUSH/DT_ERASER paint,
    /// DT_SMUDGE/DT_BLUR/DT_BURN/DT_DODGE/DT_SPONGE/DT_MAGNET rework the painted pixels under the brush (FilterDab()).
    enum DrawTool {
        DT_BRUSH = 0,   ///< paint dabs with the current brush (StampBrush)
        DT_ERASER,      ///< erase (brush composited DestinationOut)
        DT_SEL_RECT,    ///< rectangle pixel-selection marquee (DrawSelPress/Move/Release)
        DT_SEL_LASSO,   ///< freehand (lasso) pixel-selection marquee
        DT_TRANSFORM,   ///< move/scale/rotate the selected pixels through the gizmo
        DT_FILL,        ///< paint bucket: a click fills the selection, or the closed area under it (BucketFill)
        DT_RECT,        ///< drag a box: a rectangle in the Style fill and border is painted at release (StrokeDrawShape)
        DT_ELLIPSE,     ///< drag a box: the ellipse inside it, in the Style fill and border, is painted at release
        DT_SEL_POLY,    ///< polygonal pixel-selection: each click adds a vertex, closed by a double click,
                        ///< Enter or a click on the first vertex; Esc cancels
        DT_WAND,        ///< magic wand: a click selects the connected area of similar colour (MagicWandSelect)
        DT_SMUDGE,      ///< drag painted pixels along the stroke (the brush carries what it passes over)
        DT_BLUR,        ///< blur the pixels under the brush along the stroke
        DT_MAGNET,      ///< drag: the pixels around the press follow the drag, less the farther they lay (MagnetDrag())
        DT_BURN,        ///< darken the pixel colour under the brush along the stroke (alpha unchanged)
        DT_DODGE,       ///< lighten the pixel colour under the brush along the stroke (alpha unchanged)
        DT_SPONGE       ///< saturate or desaturate the pixel colour under the brush (alpha unchanged)
    };
    /// @brief Tone range of the Burn and Dodge tools (GIMP/Photoshop's Shadows/Midtones/Highlights).
    enum ToneRange {
        TONE_SHADOWS = 0,  ///< darkest values move most
        TONE_MIDTONES,     ///< average values move most
        TONE_HIGHLIGHTS     ///< lightest values move most
    };
    /// @brief Mode of the Sponge tool (Photoshop's Desaturate / Saturate).
    enum SpongeMode {
        SPONGE_DESATURATE = 0,  ///< move saturation toward gray
        SPONGE_SATURATE         ///< move saturation toward fully saturated
    };
    int draw_tool = DT_BRUSH;               ///< active draw-mode sub-tool (a DrawTool value)
    int draw_wand_tolerance = 32;           ///< magic wand: max per-channel difference (0..255) from the clicked pixel
    int draw_wand_smooth = 0;               ///< magic wand: smoothing width in canvas px applied to the picked area (0 = off)
    int draw_smudge_force = 50;             ///< smudge: 0..100, how much of the carried paint each dab lays down
    int draw_blur_strength = 50;            ///< blur: 0..100, how far each dab moves the pixels toward their blurred value
    int draw_magnet_strength = 50;          ///< magnet: 0..100, how much of the drag the pixel under the press follows
    int draw_burn_strength = 50;            ///< burn: 0..100 exposure (how strongly the tone curve darkens)
    int draw_dodge_strength = 50;           ///< dodge: 0..100 exposure (how strongly the tone curve lightens)
    int draw_burn_range = TONE_MIDTONES;    ///< burn: which tonal range the exposure curve targets
    int draw_dodge_range = TONE_MIDTONES;   ///< dodge: which tonal range the exposure curve targets
    int draw_sponge_flow = 50;              ///< sponge: 0..100, how much saturation each dab adds or removes
    int draw_sponge_mode = SPONGE_DESATURATE; ///< sponge: desaturate or saturate
    bool draw_shaping = false;              ///< DT_RECT/DT_ELLIPSE drag in progress: its box runs from starting_coord to coord
    QRegion draw_selection;                 ///< selected pixels in canvas space (empty = no selection)
    QRect   draw_sel_bounds;                ///< bbox of draw_selection at (re)definition, canvas px
    QRectF  draw_sel_box;                   ///< bbox of draw_selection in the upright frame (SelFrame())
    // gizmo: transform about draw_sel_box.center(), in the upright frame, applied to the selected pixels
    QPointF draw_sel_t;                     ///< gizmo translation (upright-frame px)
    double  draw_sel_r = 0;                 ///< gizmo rotation (degrees)
    double  draw_sel_sx = 1, draw_sel_sy = 1; ///< gizmo scale (about box centre)
    bool    draw_float_active = false;      ///< selected pixels lifted into draw_float and being transformed
    QImage  draw_float;                     ///< lifted pixels, origin = draw_sel_bounds.topLeft()

    /** @brief Switch the active draw-mode sub-tool; switching to brush/eraser discards
     *  (committing) any pixel selection, leaving the transform tool bakes the transform. */
    void SetDrawTool(int t);
    /** @brief Bake a floating (transformed) selection back into the canvas, then clear the
     *  selection and gizmo. Safe when nothing is selected. */
    void DiscardPixelSelection();
    /** @brief Selects every canvas pixel that is not selected now (Selection menu, draw mode
     *  only). No-op outside draw mode. */
    void InvertPixelSelection();
    /**
     * @brief Selection menu "Smooth selection": rounds the pixel selection's corners and drops
     *        its specks and slivers narrower than the width. No-op without a selection.
     * @param width smoothing reach in canvas pixels (the menu asks for it).
     */
    void SmoothPixelSelection(int width);
    /**
     * @brief Selection menu "Grow selection"/"Shrink selection": moves the pixel selection's
     *        edge outwards or inwards by a round reach. No-op without a selection.
     * @param amount reach in canvas pixels: positive grows, negative shrinks (the menu asks for it).
     */
    void GrowPixelSelection(int amount);
    /**
     * @brief Paint-bucket click: fills the pixel selection when the click is inside it, otherwise
     *        (no selection) the closed area of similar colour under the click, with the Style
     *        column's fill colour. One draw-local undo step.
     * @param scene click position in scene coordinates.
     */
    void BucketFill(const QPointF &scene);
    /**
     * @brief Magic-wand click: selects the 4-connected area of the active layer whose colour is
     *        within draw_wand_tolerance of the clicked pixel, smoothed by draw_wand_smooth.
     *        Replaces the selection, or adds to it with Shift / subtracts with Alt.
     * @param scene click position in scene coordinates.
     * @param mods the click's keyboard modifiers.
     */
    void MagicWandSelect(const QPointF &scene, Qt::KeyboardModifiers mods);
    /**
     * @brief Scanline flood from @p seed over the draw canvas (bucket and magic wand).
     * @param seed start pixel in canvas coordinates, inside the canvas.
     * @param tolerance max per-channel difference from the seed pixel's raw premultiplied value.
     * @return the reached pixels as non-overlapping one-row rects.
     */
    QVector<QRect> FloodRuns(const QPoint &seed, int tolerance) const;
    /// @brief The Style column's fill (my_brush) as one colour: the draw-mode brush and bucket paint with it.
    QColor FillColor() const;
    /**
     * @brief What the draw-mode brush and bucket paint with: a texture fill (pattern or image)
     *        placed on the draw canvas, else FillColor().
     * @param origin the canvas pixel that is (0,0) of the image being filled (a dab's top-left).
     * @return the brush to fill with, in that image's pixel coordinates.
     */
    QBrush CanvasPaint(const QPointF &origin = QPointF()) const;

    /**
     * @brief Enters draw mode on a FREEHAND stick: bakes its current appearance (local
     *        transform included, not the global ones) into a fresh square canvas grid (side = the viewport's diagonal) and starts the
     *        interactive paint session.
     * @param stick the FREEHAND stick to edit.
     * @param take_undo push a frame-undo snapshot first (true from the re-edit button;
     *        false right after creation, where DrawCmd already snapshotted).
     */
    void EnterDrawMode(StickData *stick, bool take_undo);

    /**
     * @brief Leaves draw mode: crops the canvas to the painted bounds, re-anchors the
     *        stick, and discards the draw-local undo chain. Safe to call when not in
     *        draw mode (no-op). Reached from Esc/Enter, any tool switch, or file/frame ops.
     */
    void ExitDrawMode();

    /**
     * @brief Steps the draw-session-local (image-snapshot) undo/redo chain — separate
     *        from `undo_stack`, alive only for the duration of one draw session.
     */
    void DrawStrokeUndo();
    /** @brief Redo counterpart of DrawStrokeUndo(): reapplies the next undone stroke of the draw session. */
    void DrawStrokeRedo();

    // ---- VECTOR sticks (myview.cpp, end of file) -------------------------------------
    // A VECTOR stick holds bezier shape layers (StickData::vector_shapes). Its tools are
    // modal like draw mode, but act on the CURRENT stick rather than a stored pointer:
    // VectorStick() re-derives it on every use. The panel (widget.cpp) is a thin shell
    // over the public methods below, which the tests call directly. The current shape
    // layer is Animation::vector_shape_row.
    /// @brief The vector tools, selected by SetVectorTool(); VT_PEN is vector draw mode.
    enum VectorTool {
        VT_NONE = 0,  ///< no vector tool: the canvas tool works as usual
        VT_PEN,       ///< vector draw mode: clicks place anchors (drag = smooth), click the first anchor to close
        VT_LASSO,     ///< drag a lasso to select anchors (Shift adds)
        VT_FILL,      ///< click a shape to give it the current fill (my_brush)
        VT_STROKE,    ///< click a shape to give it the current border (my_pen, my_stroke_brush)
        VT_TRANSFORM, ///< click shapes (Shift adds/removes) or anchors, lasso on empty space; a drag moves the
                      ///< selected anchors and a transformation box scales and turns them
        VT_FILL_STROKE, ///< VT_FILL and VT_STROKE in one click
        VT_RECT,      ///< drag a box: a new closed rectangle shape with the current fill and border
        VT_ELLIPSE,   ///< drag a box: a new closed ellipse shape (four smooth anchors) inside it
        VT_RECT_SELECT, ///< drag a box to select anchors (Shift adds): VG_LASSO with a rectangular trace
        VT_MAGNET,    ///< drag: the current shape's anchors around the press follow the drag, less the farther they lay
        VT_SMUDGE,    ///< drag: the current shape's anchors under the brush follow the drag (brush size, hardness, opacity)
        // the morph-rig tools work on a FREEHAND stick (MorphStick()), through the same modal plumbing
        VT_MORPH_ADD, ///< click adds a morph vertex, child of the selected one (Ctrl: a new root); rest view
        VT_MORPH_MOVE,///< drag a morph vertex to pose the rig (stick chain rule; Ctrl: that vertex alone)
        VT_MORPH_EDIT ///< drag a morph vertex's rest position (rest view: the pixels stay)
    };
    /// @brief True for the morph-rig tools, which act on a FREEHAND stick instead of a VECTOR one.
    static bool IsMorphTool(int vector_tool_id)
    {
        return vector_tool_id == VT_MORPH_ADD || vector_tool_id == VT_MORPH_MOVE || vector_tool_id == VT_MORPH_EDIT;
    }
    int vector_tool = VT_NONE;          ///< active VectorTool
    int vector_magnet_strength = 50;    ///< VT_MAGNET: 0..100, how much of the drag the anchor under the press follows
    int vector_magnet_radius = 60;      ///< VT_MAGNET: reach around the press, in screen pixels
    QList<VectorShape> vector_clipboard; ///< copied shapes, in SCENE space; a value list, replaced whole by every copy

    /// @brief The current stick if it is a finished VECTOR stick with a live view, else nullptr.
    StickData *VectorStick() const;
    /// @brief The current stick if it is a finished FREEHAND stick with a live view, else nullptr (the morph tools').
    StickData *MorphStick() const;

    // ---- Morph rig (FREEHAND, StickData::morph_vertices). The selection is an index on the stick's
    // view (StickGraphicsItem::morph_selected), re-checked on every use; edits are one undo step. ----
    int morph_weight = 100; ///< morph panel: weight of new vertices, 0..100 %; echoes the selected vertex
    int morph_size = 40;    ///< morph panel: influence radius of new vertices, grid pixels; echoes the selected vertex
    /**
     * @brief Selects morph vertex @p index of MorphStick() (-1 = none) and echoes its weight and size
     *        into morph_weight / morph_size.
     */
    void SelectMorphVertex(int index);
    /**
     * @brief Gives the selected morph vertex a weight and a size. The first change after a selection or
     *        a press takes one undo step; the following ones (spin box steps) join it.
     * @param weight 0..100 %.
     * @param size influence radius, grid pixels.
     * @return false with no selected vertex or nothing changed.
     */
    bool SetMorphVertexParams(int weight, int size);
    /**
     * @brief Gives the morph stick's rig a weighting method (Circles, Bones), as one undo step.
     * @return false without a morph stick or when it already uses @p binding.
     */
    bool SetMorphBinding(MorphBinding binding);
    /**
     * @brief Bakes the morph stick's pose into its layers: the deformed pixels become the drawing
     *        and every vertex's posed position its rest, as one undo step.
     * @details Warps every layer (hidden and mask layers too, each unmasked, so a mask moves with the
     * layers it cuts) with DeformImage() and the stick's morph binding, sets rest = pos, then
     * StickData::CropFreehandLayers() re-fits the grid to the warped pixels (they can leave the old
     * grid) and moves the rig with it. Current frame only.
     * @return false, changing nothing, without a morph stick, with an unposed rig, or when a warped
     *         layer would exceed MORPH_MAX_SIDE pixels a side.
     */
    bool ApplyMorphPose();
    /// @brief Delete key: removes the selected morph vertex and its subtree as one undo step. @return false with none selected.
    bool DeleteSelectedMorphVertex();
    /// @brief Switches the vector tool (VT_NONE without a vector stick); leaving the pen ends the shape being drawn.
    void SetVectorTool(int vector_tool_id);
    /// @brief Enters vector draw mode on the current vector stick (the panel's pen button, the 2nd click of DRAWVECTOR).
    void EnterVectorMode();
    /**
     * @brief Leaves whatever vector tool is active. Safe to call when none is (no-op); reached
     *        from Esc/Enter/double click, any tool switch, and everywhere draw mode is left
     *        (ExitDrawMode() calls it).
     */
    void ExitVectorMode();
    /// @brief Finishes the shape the pen is drawing (removed if it has a single anchor); the pen stays active.
    void EndVectorShape();
    /// @brief Clears the anchor selection of every vector stick in the current frame.
    void ClearVectorSelections();
    /// @brief Selects the anchors of the visible shapes inside @p lasso (scene), adding to the selection when @p add.
    void LassoSelectVectorNodes(const QPolygonF &lasso, bool add);
    /// @brief Delete key: removes the selected anchors (and shapes left with fewer than two) as one undo step.
    /// @return false when no anchor was selected.
    bool DeleteSelectedVectorNodes();
    /**
     * @brief Toggles the selected anchors between sharp (no handles) and curved (smooth handles
     *        along the line through the neighbours), as one undo step. A selection holding any
     *        sharp anchor becomes all curved, otherwise all sharp.
     * @return false when no anchor was selected.
     */
    bool ToggleVectorNodeCurves();
    /**
     * @brief Bucket click: gives the topmost visible shape under @p scene_pos the current fill
     *        (@p fill) and/or the current border (@p stroke: paint, width and border brush), as one undo step.
     * @return false when no shape is there.
     */
    bool BucketVectorShape(const QPointF &scene_pos, bool fill, bool stroke);
    /// @brief Moves shape @p index by @p delta places in the drawing order (> 0 = towards the front), as one undo step.
    bool MoveVectorShape(int index, int delta);
    /// @brief Deletes the shapes at @p indices, as one undo step.
    bool DeleteVectorShapes(QList<int> indices);
    /**
     * @brief Mirrors the shapes at @p indices on screen, together about the centre of their joint
     *        bounding box, as one undo step.
     * @param horizontal true = left/right, false = top/bottom.
     * @return false when there is no vector stick or no valid index.
     */
    bool FlipVectorShapes(const QList<int> &indices, bool horizontal);
    /// @brief Shows or hides one shape, as one undo step.
    void SetVectorShapeVisible(int index, bool visible);
    /// @brief Renames one shape, as one undo step.
    void RenameVectorShape(int index, const QString &name);
    /**
     * @brief Masks shape @p index of the current vector stick with shape @p mask, as one undo step.
     * @param index the shape to mask.
     * @param mask the masking shape's index, or -1 for no mask.
     * @param inverted true to show the shape only where the mask is (ignored without a mask).
     * @return false when nothing changed: no vector stick, an index out of range, the settings it
     *         already has, or a mask that would close a loop (MaskChainReaches()).
     */
    bool SetVectorShapeMask(int index, int mask, bool inverted);
    /// @brief Turns the current vector stick's per-shape depth on or off, as one undo step.
    void SetVectorDepthEnabled(bool enabled);
    /**
     * @brief Gives the shapes at @p indices the frame-wide depth @p depth, as one undo step.
     * @param depth clamped to the stick depth range (MINDEPTH..MAXDEPTH); the stick's own depth
     *        puts a shape back in the stick's plane. Only shows while per-shape depth is on.
     */
    void SetVectorShapeDepth(const QList<int> &indices, double depth);
    /// @brief Puts every shape back at the stick's own depth (the layer order decides again), as one undo step.
    void ResetVectorShapeDepths();
    /// @brief Copies the shapes at @p indices into vector_clipboard (in scene space). @return how many.
    int CopyVectorShapes(QList<int> indices);
    /**
     * @brief Pastes vector_clipboard on top of the current vector stick's shapes, where they were
     *        drawn, as one undo step. The clipboard stays, so it can be pasted again.
     * @return an empty string on success, or why nothing was pasted.
     */
    QString PasteVectorShapes();
    /// @brief Applies one SetGraphics() attribute of the current paint (my_pen/my_brush/...) to a shape.
    void ApplyStyleToShape(StickData *stick, int shape_index, int attribute) const;
    /**
     * @brief The scene box around the current vector stick's selected anchors and the curves
     *        between them; the Transform tool's box.
     * @return a null rectangle with fewer than two anchors selected, or all of them on one point.
     */
    QRectF VectorSelectionBox() const;
    /**
     * @brief The Transform tool's nine handles around VectorSelectionBox(), in SelectionHandles()'s
     *        order (0-3 corners, 4-7 sides, 8 the rotation knob), scene coordinates.
     * @return false when the tool is not VT_TRANSFORM or there is no box.
     */
    bool VectorTransformHandles(QPointF out[9]) const;
    /**
     * @brief One magnet step (VT_MAGNET): the current shape's anchors as the press found them
     *        (vec_shapes0) within vector_magnet_radius of the press (vec_press_scene) move by the drag
     *        to @p scene times vector_magnet_strength, more the closer they lay. The first step that
     *        moves an anchor takes the gesture's undo snapshot.
     * @param scene the cursor, scene coordinates.
     * @return false when no anchor moved (no vector stick, hidden shape, nothing in reach, no drag).
     */
    bool VectorMagnetStep(const QPointF &scene);
    /**
     * @brief One smudge step (VT_SMUDGE): the current shape's anchors under the brush at @p from move
     *        by the drag @p from -> @p to times draw_brush_opacity, full inside the brush's hardness
     *        core and fading to nothing at its rim (draw_brush_size is the diameter in screen pixels).
     *        The first step that moves an anchor takes the gesture's undo snapshot.
     * @return false when no anchor moved.
     */
    bool VectorSmudgeStep(const QPointF &from, const QPointF &to);

    /**
     * @brief Undo/redo entry point for every UI trigger (toolbar buttons + Ctrl+Z/Y
     *        shortcuts). In draw mode they drive the session-local stroke chain; otherwise
     *        the global frame undo_stack. Single place so both triggers stay consistent.
     */
    void Undo();
    /**
     * @brief Redo counterpart of Undo(): in draw mode reapplies the next undone stroke
     *        (DrawStrokeRedo()), otherwise redoes the next entry of `undo_stack`.
     */
    void Redo();

    /**
     * @brief Switches the on-screen frame: clears the scene/layer list, repopulates
     *        them from `frame`, refreshes onion skins and selection.
     * @param frame the frame to display; becomes current_frame.
     *
     * The single routine every frame change goes through — the frame list slot in
     * widget.cpp, undo/redo (RestoreFrameSnapshot()), file load (mymainwindow.cpp) and
     * playback all call it. Attaches a live view to any stick that doesn't have one yet
     * (a freshly loaded frame), via FramePresenter::AttachView().
     */
    void MoveToFrame(Frame *frame);

    /**
     * @brief Schedules one Frame::SyncLayerEffects() on the current frame for the next
     *        event-loop pass; further calls before it runs are absorbed.
     *
     * Called by StickGraphicsItem::itemChange() when a view lands top-level in this view's scene,
     * which is how a stick added by any path (draw, merge, split, paste) joins its figure's
     * LayerGroupItem.
     */
    void QueueLayerSync();
    bool layer_sync_queued = false; ///< a QueueLayerSync() pass is pending
    /**
     * @brief Renders the current frame's layer and frame thumbnails on the next event-loop pass.
     *
     * Used by MoveToFrame(): several frame switches before the loop runs render once.
     */
    void QueueFrameIcons();
    bool frame_icons_queued = false; ///< a QueueFrameIcons() pass is pending
    /// @brief Raised by every undo-stack change (push, undo, redo) and every Refresh() of a canvas
    ///        stick: something on the current frame may have changed. Over-counting only re-renders.
    quint64 edit_serial = 0;
    quint64 entered_serial = 0; ///< edit_serial when MoveToFrame() finished entering the current frame
    /**
     * @brief Records that @p frame changed: its onion ghost renders again, and its thumbnails the
     *        next time it is entered.
     * @param frame the edited frame.
     */
    void MarkFrameEdited(Frame *frame);

    /**
     * @brief Ends the "Fast move" pause: layer effects are composed again on the next repaint.
     *        Does nothing when they were not paused. Called at every mouse release.
     */
    void ResumeLayerEffects();
    bool fast_move_effects = false;    ///< the Style panel's "Fast move" checkbox: hide layer effects while dragging
    bool layer_effects_paused = false; ///< a drag is on with fast_move_effects set; LayerEffect::draw() paints plain
    QRegion exposed_region;            ///< viewport region of the repaint in progress (paintEvent()), read by LayerEffect::draw()
    /// @brief Records the exposed region, then paints as QGraphicsView does.
    void paintEvent(QPaintEvent *event) override;

    /**
     * @brief Rebuilds the semi-transparent "ghosts" of the previous frames.
     *
     * Clears the old onion pixmaps, then shows the N frames before the current one
     * (N = onion_skin_sb spinbox) as faded pixmaps, reusing each frame's cached ghost
     * (Frame::onion_pixmap) unless it is dirty. Skipped during playback.
     */
    void UpdateOnionSkins();
    /**
     * @brief Renders @p frame's grey ghost into its onion cache and marks it clean.
     * @param frame the frame to render; its live sticks are cloned, never wrapped.
     */
    void RenderOnionSkin(Frame *frame);
    QList<QGraphicsPixmapItem*> onion_skins; ///< pixmaps currently drawn as onion skins (owned while shown)

    /**
     * @brief Undo/redo history of the ACTIVE document (active_document->undo), replacing the
     *        hand-rolled undoBuffer/redoBuffer (REFACTOR_PLAN.md Phase 4). Every entry is a
     *        FrameUndoCommand (myview.cpp) holding before/after `FrameData` snapshots of a
     *        single frame; `MAXUNDO` is enforced via `setUndoLimit()` in NewDocument().
     *
     * The pointer follows the active document: connect to UndoIndexChanged(), never to a stack.
     */
    QUndoStack *undo_stack = nullptr;

    /**
     * @brief Restores a frame from a snapshot, dispatching on the command tag.
     * @param command_tag CMD_SIMPLE / CMD_ADDFRAME / CMD_DELETEFRAME / CMD_MOVETOFRAME —
     *        which structural change (if any) accompanied the edit being reverted/
     *        reapplied, and therefore whether a frame needs to be created/removed
     *        first (mirrors the pre-Phase-4 `undoRedo()` dispatch).
     * @param mode MODE_UNDO or MODE_REDO — which direction the CMD_ADDFRAME/
     *        CMD_DELETEFRAME pair goes (add un-does a delete and vice versa).
     * @param snapshot the frame content to restore; not modified or taken over.
     *
     * Called only by FrameUndoCommand::undo()/redo() (myview.cpp) — public because
     * that class lives outside MyView, not because other callers are expected.
     */
    void RestoreFrameSnapshot(int command_tag, int mode, FrameData *snapshot);

    /**
     * @brief Snapshots the current frame as the "before" state of a new edit and
     *        pushes it onto `undo_stack`.
     * @param command CMD_SIMPLE (default) / CMD_ADDFRAME / CMD_DELETEFRAME /
     *        CMD_MOVETOFRAME — see RestoreFrameSnapshot().
     *
     * Call BEFORE mutating, exactly like the pre-Phase-4 version — callers are
     * unchanged by this refactor. The "after" state is captured lazily, the first
     * time this edit is undone (see FrameUndoCommand in myview.cpp), since until
     * then the live frame already *is* the after-state and needs no separate copy.
     */
    void StoreUndo(int command = CMD_SIMPLE);

    /**
     * @brief Removes a frame from the animation and renumbers the ones after it.
     * @param frame frame to delete (its list row is taken first).
     *
     * The list-widget/renumber half of a frame deletion; the model half lives in
     * Animation::DeleteFrame(). Used by the delete-frame button (widget.cpp) and by
     * RestoreFrameSnapshot() when undoing an add / redoing a delete.
     */
    void DeleteFrame(Frame *frame);

    /**
     * @brief Empties the layer list, nulling the `linked_item` of every figure that owned
     *        one of its rows.
     *
     * The rows are the only QListWidgetItem a StickFigure may own, and they are destroyed
     * by the `clear()` inside: without nulling, every frame that was displayed and then
     * left kept a DANGLING linked_item, which Animation::DeleteFrame() eventually reads
     * (see the implementation for the crash it caused in a multi-frame delete). Call it
     * instead of clearing my_stick_figure_widget_list by hand.
     */
    void ClearLayerRows();

    /**
     * @brief Inserts a new empty frame at a position.
     * @param pos index where the frame is created.
     * @return the created Frame.
     *
     * Thin pass-through to Animation::SetupFrame(); kept as a member so undo restore
     * and the add-frame button share one entry point.
     */
    Frame *SetUpFrame(int pos);

    /**
     * @brief Inserts a block of frames built from snapshots, as ONE undo step.
     * @param insert_at index the first inserted frame takes (the ones from there on shift up).
     * @param snapshots one snapshot per frame, in the order they must appear; OWNERSHIP
     *        PASSES to the undo stack, which frees them when the entry is evicted. Their
     *        frame_number is rewritten to the position they end up at.
     *
     * Used by the multi-frame paste (Widget::on_pasteFrame_clicked()) and by
     * GenerateInbetweens(). Nothing is inserted inline: the FrameBatchUndoCommand this
     * pushes does it from its own redo(), so undo/redo are symmetric.
     */
    void InsertFrames(int insert_at, const QList<FrameData*> &snapshots);

    /**
     * @brief Deletes a contiguous run of frames, as ONE undo step.
     * @param first_index index of the first frame to remove.
     * @param count how many consecutive frames from there.
     * @return false — and nothing is modified — if the range is out of bounds or would
     *         leave the animation with no frame at all.
     *
     * Used by the delete-frame button when several rows are selected in the frame list.
     * Each frame is snapshotted first so undoing restores it whole.
     */
    bool DeleteFrames(int first_index, int count);

    /**
     * @brief Fills the gap between two adjacent frames with linearly interpolated ones.
     * @param start_index index in Animation::frame_list of the FIRST of the two frames;
     *        the second is always `start_index + 1` (the UI only offers the current frame
     *        paired with its previous or its next one).
     * @param count how many frames to generate (N >= 1).
     * @return an empty string on success, or the reason the two frames cannot be
     *         interpolated — the caller (Widget::on_generateInbetweenBtn_clicked()) shows
     *         it to the user. Nothing is modified when a check fails.
     *
     * Both frames must exist and must match structurally: same number of stickfigures,
     * same number of sticks in each corresponding figure, and the same StickData::stick_type
     * for each corresponding stick — without that there is no pairwise correspondence to
     * interpolate. The two frames themselves are left untouched; the generated frames are
     * inserted between them, each a copy of the CURRENT frame whose sticks are then
     * blended (pose, z, widths, solid colours, transforms, vector shapes, morph rigs:
     * InterpolateStickData(), stickdata.h) at t = i/(N+1).
     * The whole batch is ONE undo step: undoing removes all N frames, redoing rebuilds
     * them from the same snapshots.
     */
    QString GenerateInbetweens(int start_index, int count);

    /**
     * @brief The multiline panel's "Vertex cap" choice: becomes the cap of the vertices
     *        drawn from now on and, as one undo step, of the vertices Ctrl-selected on the
     *        current MULTILINE.
     * @param cap a StickData::VertexCap.
     */
    void SetVertexCap(qint32 cap);

    /**
     * @brief Turns a stick into another stick type, in place and as one undo step.
     * @param stick the live stick to convert; nothing happens if it already has @p new_type.
     * @param new_type the StickData::StickType to convert to.
     * @param image IMAGE only: the picture the new image stick shows (the caller picks it).
     * @param image_name IMAGE only: its display name in the image-variant list.
     * @param text TEXT only: the paragraph the new text stick shows (the caller asks for it).
     *
     * Kept: my_line (start and end), the IK role and chain, the tree links, pen (colour,
     * thickness, border brush) and brush. Lost, by design: whatever only the OLD type means —
     * the vertices of a POLYGON/MULTILINE, the image(s) of an IMAGE/FREEHAND, the text of a
     * TEXT, and the image-placement fields they share. The new type is then seeded the way
     * DrawCmd() seeds a freshly drawn one; a FREEHAND enters draw mode on a blank canvas.
     * A VECTOR keeps the drawing of a LINE/POLYGON (one shape), a TEXT (filled glyph outlines)
     * and a FREEHAND (traced, one shape per colour); from other types it starts empty.
     */
    void ConvertStick(StickData *stick, int new_type, const QImage &image = QImage(),
                      const QString &image_name = QString(), const QString &text = QString());

    /**
     * @brief Converts a viewport point to scene coordinates, clamped to the canvas.
     * @param my_coord in/out: the point to clamp (kept within my_rect + a 10% margin).
     * @param starting_point raw viewport position from the mouse event.
     *
     * Every mouse handler runs the cursor through this so an edit can't drag a stick
     * arbitrarily far off the page. Writes the global `coord` as a side effect.
     */
    void MapMyCoords(QPointF &my_coord, QPointF starting_point);

    /**
     * @brief Wipes the undo/redo history (QUndoStack::clear()).
     *
     * Called when a new document replaces the current one — file load and
     * New-Blank-Animation in mymainwindow.cpp — so stale frames can't be restored onto
     * a different animation.
     */
    void ClearUndo();

    /**
     * @brief Shows (once) the prompt listing the TEXT-stick fonts a load didn't find on
     *        this system and replaced with Arial, then clears the list.
     *
     * StickData::operator>> does the substitution and fills `missing_text_fonts`
     * (stickdata.h) — it has no UI to prompt from. Every load entry point calls this
     * when it's done: LoadLibrary() here, LoadAnimation()/LoadStickFigureData() from their
     * callers in mymainwindow.cpp. No-op when nothing was missing.
     */
    void ReportMissingTextFonts();

    /**
     * @brief The counterpart of ReportMissingTextFonts() for a load that was REFUSED: shows the
     *        reason in an error box (file_load_error, stickdata.h) and clears it.
     * @param file_name the file that was refused, named in the box.
     *
     * Also drops the load-time image pool and the missing-font list, which the refused read
     * filled but ReportMissingTextFonts() — skipped on this path — would have drained: left
     * behind, the pool would pin the refused file's images and a stale font list would show up
     * in the next, unrelated load's prompt. Called by every load entry point when its loader
     * says no (LoadLibrary() here; the .sam/.stck handlers in mymainwindow.cpp).
     */
    void ReportRejectedFile(const QString &file_name);

    /**
     * @brief Loads a stick-figure library file into the buffer and its list widget.
     * @param file_name .samlib file to read.
     * @param mode 0 (default) rebuilds the widget entries; non-zero loads data only
     *        (legacy path, currently unused).
     * @return true when loaded. False when the file could not be opened (silently) or was
     *         refused for being saved by a newer version (reported to the user): in both cases
     *         the open library — buffer and list — is left exactly as it was.
     *
     * A refused file is also remembered in refused_library_files so SaveLibrary() will not
     * overwrite it: "Save current library" writes the buffer to the file of the SELECTED list
     * row, and after a refusal that buffer is some other library's contents.
     */
    bool LoadLibrary(QString file_name, int mode = 0);

    /**
     * @brief Copies the current figure into the library as a data record.
     * @param name when non-empty, overrides the copied StickFigureData's name (used by
     *        the "Add to library" prompt); ignored for a multi-selection, where each
     *        figure keeps its own live name. Empty by default: keeps the live figure's name.
     * @return the live source figure, or nullptr if it has no sticks.
     */
    StickFigure *AddStickFigureToLibrary(const QString &name = QString());

    /**
     * @brief Saves ONE figure as a new, self-contained *.samlib file (a FrameData holding
     * just that figure) — independent of, and without touching, the currently-open library
     * buffer (stick_library_buffer). Used by File > Save StickFigure's "SAM Library"
     * filter, so a single figure can be handed off as a ready-to-load mini-library.
     * @param file_name destination *.samlib path.
     * @param figure live figure to export; no-op if null or empty.
     */
    void SaveStickFigureAsLibrary(const QString &file_name, StickFigure *figure);
    QList<QGraphicsPixmapItem*> preview_list; ///< rendered frames shown one-by-one during playback (MySleeper::StartPlaying()/DisplayPreview())

    /**
     * @brief Removes the selected entry from the library (widget + data buffer).
     */
    void RemoveFromLibrary();

    /**
     * @brief Applies the current pen/brush attribute to one stick or the whole figure.
     * @param all false: only the current stick; true: every stick in the current figure.
     * @param attribute which property to copy (ATTRIBUTE_PENCOLOR/PENWIDTH/BRUSHCOLOR).
     *
     * Reads my_pen/my_brush (set by the Style column's controls in widget.cpp) and pushes
     * the chosen attribute onto the model, then refreshes the affected views and icon.
     * The fill/stroke KIND — solid, pattern, gradient, image, none — travels inside those
     * two objects, so no extra parameter was needed when the type combo boxes were added.
     */
    void SetGraphics(bool all, int attribute);

    /**
     * @brief Splits the current figure at the selected stick into a new figure.
     *
     * The selected stick and its subtree become a new "_split" figure layer; the rest
     * stays. Refuses to split at the master. The model work is done by SplitStickFigures()
     * (StickFigure.cpp); this method handles the layer list, handles and z-order list.
     */
    void SplitStickFigure();

    /**
     * @brief Empties the current library (widget + buffer) and starts a fresh one.
     */
    void ClearCurrentLib();

    /**
     * @brief Re-applies the canvas size (W/H) to every frame, optionally repositioning.
     * @param option REPO (recentre only), REPOSCALE (recentre + rescale) or NOREPO.
     *
     * Called from MyMainWindow::GetAnimationParams() after the user changes the
     * animation dimensions in the options dialog.
     */
    void SizeChange(int option);

    /**
     * @brief Uniformly scales one frame's figures about the canvas centre.
     * @param F frame to scale.
     * @param scale_amount linear scale factor.
     * @param R reference rect whose centre is the scaling pivot.
     *
     * Helper for SizeChange()'s REPOSCALE path. NOTE: "Rescale animation" currently has
     * a width-only scale-factor bug (see CLAUDE.md "Known unresolved items").
     */
    void ScaleFrame(Frame *F, float scale_amount, QRectF R);

    /**
     * @brief Shows the pre-rendered frame at `idx` during playback.
     * @param idx index into preview_list; the previous frame's pixmap is removed first.
     */
    void DisplayPreview(int idx);

    /**
     * @brief Selects the stick/figure nearest the last click and syncs the layer list.
     *
     * The picking routine behind the NOTOOL/CLAMP/ELONGATE/MANIPULATE tools: asks the
     * Animation which stick is under `coord`, then mirrors that into the layer list
     * widget selection and the image list. No-op on an empty frame.
     * @param frozen_penalty see StickFigure::SelectStick(); 0 = plain nearest
     */
    void ArrowSelection(float frozen_penalty = 0);

    /**
     * @brief Moves the selected figure layer in the Z (drawing) order.
     * @param increment signed step (used for MODE_UP/MODE_DOWN).
     * @param mode MODE_UP / MODE_DOWN / MODE_TOP / MODE_BOTTOM.
     *
     * Keeps the model z-order (Frame::Stickfigure...()) and the layer list widget in
     * sync. Driven by the move-layer buttons in widget.cpp.
     */
    void MoveStickFigureZ(int increment, int mode);

    /**
     * @brief Renumbers the current frame's `order` fields and refreshes num_of_items.
     * @param f retained for call-site compatibility; ignored (always uses the current frame).
     *
     * Run by StoreUndo() (and a couple of widget.cpp edits) right before snapshotting,
     * so the saved z-order matches the on-screen stacking.
     */
    void UpdateFrameOrder(Frame *f);

    // ------- multi-selection of stickfigures (rectangle/Shift-click/layer list) -------

    /**
     * @brief True while two or more stickfigures are selected together.
     */
    bool MultiSelectionActive() const { return multi_selection.count() > 1; }

    /**
     * @brief Re-anchors the selection bounding box, pivot and transform handles onto the
     *        CURRENT figure after the active layer is switched from the list widget. Without
     *        this the scene-item decorations and the drawForeground overlay stay on the
     *        previously selected figure (only partially cleared). No-op during a multi-
     *        selection (its UI is driven separately) or a programmatic list-sync echo.
     */
    void RefreshSelectionForCurrentLayer(){
        if(multi_widget_sync || MultiSelectionActive()) return;
        UpdateSelectionDecorations(true);
    }

    QSet<QString> refused_library_files; ///< absolute paths of .samlib files LoadLibrary() refused as too new this session; SaveLibrary() will not overwrite them
    QList<StickFigure*> multi_selection; ///< the selected figures (UI state; cleared on frame change/undo restore)
    QList<StickFigureData*> multi_copy_buffer; ///< copy buffer for a multi-selection (pure data)
    bool multi_widget_sync = false; ///< raised while THIS code drives the layer list's selection, so Widget's itemSelectionChanged handler can tell echo from user input

    /**
     * @brief The transform pivot: where the handle is drawn and the origin every
     *        multi-selection transformation (rotate/scale/flip) uses. Reset to the
     *        masters' mean origin (SelectionPivotDefault()) whenever the SELECTION
     *        changes; carried along by translation drags (Space included); freely
     *        repositionable by dragging the handle.
     */
    QPointF multi_pivot;

    /**
     * @brief Replaces the multi-selection wholesale (rubber band / layer list) and
     *        refreshes highlight, handle and layer-list rows. Passing fewer than 2
     *        figures clears everything.
     */
    void SetMultiSelectionList(const QList<StickFigure*> &figures);

    /**
     * @brief Adds one figure (Shift+click); the current single selection seeds the set.
     */
    void AddToMultiSelection(StickFigure *figure);

    /**
     * @brief Removes one figure (Alt+click); dropping to 1 clears the whole selection.
     */
    void RemoveFromMultiSelection(StickFigure *figure);

    /**
     * @brief Drops the multi-selection: un-highlights, deletes the transform handle
     *        and the selection rectangle. Safe to call at any time.
     */
    void ClearMultiSelection();

    /**
     * @brief Commits the set of figures a drag rubber band currently encloses/touches to
     *        the actual selection state (called every mouseMove while band_dragging).
     * @param touched the figures the band hit this move.
     * @details Bridges the band gesture to the two selection representations: 2+ figures →
     *          multi-selection (transform box + pivot, via UpdateMultiSelectionUI); exactly
     *          1 → a normal SINGLE selection (that figure becomes CurrentStickFigure with its
     *          handle/bounding box and its layer-list row) — the missing case that made a
     *          band enclosing one figure appear to do nothing, since multi_selection with a
     *          single entry is not an "active" selection and was wiped on release; 0 → nothing
     *          selected. Keyboard-modifier click add/remove is handled separately at press.
     */
    void ApplyBandSelection(const QList<StickFigure*> &touched);

    /**
     * @brief Selects every figure of the current frame that is not selected now, and
     *        deselects the selected ones (menu Selection > Select inverse).
     */
    void SelectInverse();

    /**
     * @brief Center of the multi-selection (mean of every selected stick endpoint).
     *        Not the transform pivot: that starts at SelectionPivotDefault().
     */
    QPointF MultiSelectionCenter() const;

    /**
     * @brief The selection as row indices into current_frame->stick_figures, for the
     *        undo machinery (pointers die on restore, indices survive).
     */
    QList<int> MultiSelectionIndices() const;

    /**
     * @brief Rebuilds the multi-selection from indices after an undo/redo restore.
     */
    void SetMultiSelectionByIndices(const QList<int> &indices);

    /**
     * @brief Deletes every selected figure (keeps the last remaining layer rule).
     *        One undo snapshot for the whole batch.
     */
    void DeleteMultiSelection();

    /**
     * @brief Repaints highlight, transform handle and layer-list rows.
     * @param recenter_pivot true when the SELECTION SET changed (the pivot snaps back
     *        to the masters' mean origin, per spec); false after operations, which keep
     *        or carry the pivot themselves.
     */
    void UpdateMultiSelectionUI(bool recenter_pivot = false);

    /**
     * @brief Adds every stick's endpoint handles of a figure to the scene.
     * @param S figure whose handles become visible (master gets a green origin handle).
     */
    void AddHandles(StickFigure*S);

    /**
     * @brief Repaints the overlay region (UpdateOverlay()) so the IK chain markers
     *        (drawForeground) refresh.
     *
     * The markers are painted in drawForeground(), which runs on every viewport paint —
     * so most edits refresh them for free. This just nudges a repaint for the cases where
     * only StickData geometry changed (e.g. a FABRIK drag) without otherwise dirtying the
     * viewport. Public because the IK-properties toggle (widget.cpp) also calls it.
     */
    void UpdateIkOverlay();
    /**
     * @brief Whether the current frame has at least one IK chain marker to draw.
     * @return true when some stick is an IK_START with a target.
     */
    bool FrameHasIkChain() const;
    /**
     * @brief Scene rect of the foreground overlays drawForeground() paints outside draw mode
     *        (IK markers, selection and vector boxes, lassos, displace handles, texture arrows),
     *        plus draw mode's brush silhouette (draw_adjusting).
     * @return the padded bounds, or an empty rect when there is no overlay.
     */
    QRectF OverlayBounds() const;
    /**
     * @brief Repaints the overlay's previous and current area instead of the whole viewport.
     *
     * For the per-mouse-move paths; one-shot changes may keep a full viewport()->update().
     */
    void UpdateOverlay();
    QRectF last_overlay_bounds; ///< OverlayBounds() as of the last drawForeground()

    /**
     * @brief Removes a figure's endpoint handles from the scene (without deleting them).
     * @param S figure whose handles are hidden.
     */
    void RemoveHandles(StickFigure*S);
public slots:
    /**
     * @brief Writes the current library buffer to a file.
     * @param file_name destination path. Refused, with a warning, when it is a library this
     *        session could not load for being too new (see LoadLibrary()): the buffer is not
     *        that library's contents, and writing it would destroy the only copy.
     */
    void SaveLibrary(QString file_name);
signals:
    /**
     * @brief Fired when it's time to autosave; wired to MyMainWindow::AutoSave() in
     *        MyMainWindow::DoConnections(). Emitted from the undo_stack indexChanged
     *        hook every auto_save_interval operations.
     */
    void  AutoSaveTrigger();

    /**
     * @brief The active undo stack's index changed (push, undo, redo, clear), or another document
     *        became active. Relays QUndoStack::indexChanged of whichever stack is active, so a
     *        listener never holds a stack that a tab switch or close replaces.
     * @param index the active stack's index.
     */
    void UndoIndexChanged(int index);

    /**
     * @brief Fired when draw mode starts (true) or ends (false), however it ends
     *        (Esc/Enter, tool switch, or the panel button). widget.cpp uses it to keep
     *        the draw panel's Edit/Exit button label and state in sync.
     */
    void DrawModeChanged(bool active);

    /// @brief Fired when a drag on the canvas changes the brush size (Ctrl) or opacity (Alt), so the Brush tab follows.
    void BrushAdjusted();

    /// @brief Fired when the vector tool changes (SetVectorTool()), however it changes; the
    ///        vector panel keeps its tool buttons in sync with it.
    void VectorToolChanged(int vector_tool_id);

    /// @brief Fired after an edit of the current vector stick's shapes (or of which one is
    ///        current); the vector panel rebuilds its layer rows from it.
    void VectorShapesChanged();

    /// @brief Fired after an edit of the current freehand's morph rig, or a change of its selected
    ///        vertex; the morph option row echoes the selected vertex.
    void MorphVerticesChanged();

    /// @brief Fired after an edit of the freehand being drawn's layers (or of which one is
    ///        active), and after every draw-local undo step; the draw panel rebuilds its layer rows.
    void FreehandLayersChanged();

    /// @brief Fired when the current stick or figure may have changed (a canvas pick, a frame
    ///        change, an undo/redo restore); the Variations tab rebuilds its lists from it.
    void SelectionChanged();


    // QWidget interface
protected:
    /**
     * @brief Ends the gesture: in draw mode closes the stroke (one draw-undo step) or the
     *        pixel selection; else lets the vector tools finish theirs, or clears every
     *        drag flag (box handle, texture arrow, pivot, DISPLACE, rubber band) and
     *        finalizes the stick rotation, refreshing icons and selection decorations.
     */
    virtual void mouseReleaseEvent(QMouseEvent *event) override;
    /**
     * @brief Applies a drag to the model: in draw mode paints the stroke or drags the pixel
     *        selection, else the vector tools go first; then per active `tool` rotates,
     *        draws previews, manipulates, elongates, scales or transforms the scene, plus
     *        the selection gestures (rubber band, box handles, texture arrow, pivot,
     *        Space-drag). Right button pans and middle button zooms.
     */
    virtual void mouseMoveEvent(QMouseEvent *event) override;
    /**
     * @brief Starts a gesture: draw mode (stroke or pixel selection) and the vector tools
     *        take the click first, otherwise it branches on `tool`. Takes the StoreUndo()
     *        snapshot once and buffers the reference values later moves are measured
     *        against. Ctrl picks polygon vertices, Shift/Alt add/remove figures from the
     *        multi-selection.
     */
    virtual void mousePressEvent(QMouseEvent *event) override;
    /**
     * @brief In draw mode latches the stylus pressure into draw_pressure_val; ignores the
     *        event so Qt synthesizes the mouse event that does the painting.
     */
    virtual void tabletEvent(QTabletEvent *event) override;
    /**
     * @brief Double click: leaves vector draw mode, ends a DRAWPOLY/DRAWMULTI vertex
     *        session, or is treated as a press by the other vector gestures.
     */
    virtual void mouseDoubleClickEvent(QMouseEvent *event) override;
    /**
     * @brief Keyboard shortcuts. Draw mode: Esc/Enter exit, Ctrl+D drops the pixel selection.
     *        Else Delete removes vector anchors, Ctrl-selected vertices, the multi-selection
     *        or the selected stick; Esc cancels a half-drawn stick, session or selection;
     *        Enter ends a polygon/multiline session; Space starts dragging the selection.
     */
    virtual void keyPressEvent(QKeyEvent *event) override;
    /**
     * @brief Releasing Space ends the drag-by-master gesture and refreshes icons and
     *        selection decorations.
     */
    virtual void keyReleaseEvent(QKeyEvent *event) override;
    /**
     * @brief Draws every committed IK chain's marker (dotted line start->target + a cross
     *        on the effector) on top of everything, like the endpoint handles. In the
     *        interactive view only: export/render/icons paint a separate render scene
     *        (ImageExport, StickFigure/Frame::UpdateIcon), never this view's foreground.
     */
    virtual void drawForeground(QPainter *painter, const QRectF &rect) override;
private:
    /**
     * @brief The first half of MoveToFrame(): drops the session state of the current frame
     *        (polygon, multi-selection, IK preview) and takes its handles, layer groups, views and
     *        layer rows off the canvas. Also how ActivateDocument() leaves a document.
     */
    void LeaveFrame();
    /**
     * @brief The second half of MoveToFrame(): puts @p frame's views, handles and layer rows on
     *        the canvas, makes it current and restores its selection, onion skins and icons.
     * @param frame a frame of my_animation.
     */
    void EnterFrame(Frame *frame);
    /// @brief Adopts @p doc as the active document without any leave/enter step (constructor only).
    void ActivateFirst(AnimationDocument *doc);
    /// @brief Fits my_rect, limit_rect and the scene rect to the globals W/H.
    void ApplyCanvasSize();

    // ------- POLYGON tool state. Deliberately no StickData* is stored: the session ----
    // ------- target is always CurrentStick() (re-checked for type/view each use), so --
    // ------- an undo/frame-switch mid-session can never leave a dangling pointer ------

    bool poly_session_active = false; ///< true between the base line's completion and Enter/Esc/double-click/close-click
    bool poly_session_extends = false;///< session started on an existing polygon: clicks insert at the nearest edge instead of appending
    int poly_drag_idx = -1;           ///< vertex being dragged by the DRAWPOLY tool; -1 when none
    int poly_branch_from = -1;        ///< DRAWMULTI session: vertex the next click branches from; -1 = extend the main line at P2
    bool poly_session_resumed = false;///< DRAWMULTI session reopened on a finished line (a handle click): Esc ends it instead of deleting the stick
    bool poly_drag_needs_undo = false;///< DRAWMULTI handle pressed but not dragged yet: the undo snapshot waits for a real drag, a plain click reopens the session
    QPoint poly_press_pos;            ///< viewport position of that press, for the drag threshold
    bool poly_vertex_drag = false;    ///< true while a Ctrl-drag of the selected vertices (NOTOOL/CLAMP) is in progress

    // ------- VECTOR gesture state: indices into the current vector stick's shapes, never ----
    // ------- a pointer (see VectorStick()); every use re-checks them against the stick -------
    enum VectorGesture { VG_NONE = 0, VG_PLACE, VG_MOVE, VG_HANDLE, VG_LASSO, VG_SCALE, VG_ROTATE, VG_SHAPE, VG_MAGNET, VG_SMUDGE,
                         VG_MORPH }; ///< VG_MORPH: a morph vertex (vec_edit_node) dragged
    int vec_gesture = VG_NONE;        ///< the left-button gesture in progress: anchor placed by the pen (its drag sets the handles), anchors moved, a handle dragged, a lasso, the Transform box scaled or turned, a rectangle/ellipse dragged out, a magnet drag, a smudge drag
    int vec_drawing_shape = -1;       ///< the shape the pen is adding anchors to; -1 = the next click starts a new one
    int vec_edit_shape = -1;          ///< shape of the anchor/handle the gesture acts on
    int vec_edit_node = -1;           ///< its anchor
    int vec_edit_side = 0;            ///< VG_HANDLE: 0 = in handle, 1 = out handle
    bool vec_needs_undo = false;      ///< the gesture has not passed the drag threshold yet (no snapshot, no change)
    bool vec_close_on_release = false;///< the press closed the shape: it ends at the release
    bool vec_undo_taken = false;      ///< the press already took the gesture's undo step (the pen put an anchor on an outline): its drag takes none
    QPoint vec_press_pos;             ///< viewport position of the press, for the drag threshold
    QPointF vec_last;                 ///< scene position of the previous move, for VG_MOVE's delta
    QPolygonF vec_lasso;              ///< VG_LASSO's trace, scene coordinates
    int vec_click_shape = -1;         ///< Transform tool, VG_MOVE pressed on a shape with only some anchors selected: a release without a drag selects that whole shape; -1 otherwise
    int vec_box_handle = -1;          ///< VG_SCALE: the box handle being dragged (0-7, VectorTransformHandles() order)
    QRectF vec_box0;                  ///< VG_SCALE/VG_ROTATE: the selection box at the press, scene
    QPointF vec_press_scene;          ///< VG_SCALE/VG_ROTATE/VG_SHAPE/VG_MAGNET: scene position of the press
    QList<VectorShape> vec_shapes0;   ///< VG_SCALE/VG_ROTATE/VG_MAGNET: the shapes at the press; the WHOLE drag is re-applied to them each move, so nothing drifts

    /// @brief The vector half of mousePressEvent(); true when the press was the vector tool's.
    bool VectorMousePress(QMouseEvent *event);
    /// @brief VectorStick()/MorphStick(): the current stick if it is a finished one of @p stick_type with a live view.
    StickData *CurrentToolStick(int stick_type) const;
    bool morph_params_undo_taken = false; ///< SetMorphVertexParams() took its undo step since the last selection or press
    /// @brief The morph tools' press: picks a vertex (drag = VG_MORPH), or the add tool adds one.
    bool MorphMousePress(QMouseEvent *event);
    /// @brief VG_MORPH's drag: MoveMorphVertex() after the drag threshold (deferred StoreUndo()).
    bool MorphMouseMove(QMouseEvent *event);
    /// @brief Ends VG_MORPH.
    bool MorphMouseRelease(QMouseEvent *event);
    /// @brief The morph vertex of @p stick nearest to @p scene within the pick radius, at its rest
    ///        (@p rest) or posed position; -1 for none.
    int MorphVertexAt(StickData *stick, const QPointF &scene, bool rest);
    /// @brief The common tail of a stick edit: repaint, layer and frame thumbnails (VectorEdited(), MorphEdited()).
    void StickEdited(StickData *stick);
    /// @brief StickEdited() plus MorphVerticesChanged().
    void MorphEdited(StickData *stick);
    /// @brief A pen click: a new anchor (on a new shape if none is being drawn), or the close click.
    void VectorPenPress(StickData *stick);
    /**
     * @brief An empty shape layer for @p stick, named after its position and painted with the
     *        Style column's current fill and border (the pen, rectangle and ellipse tools).
     */
    VectorShape NewVectorShape(const StickData *stick) const;
    /**
     * @brief The first click of a pen shape, on an existing one: an end anchor of an open shape
     *        continues that shape, the outline of a selected shape gets a new anchor there.
     * @return false when the click starts a new shape as usual.
     */
    bool VectorPenStartOnShape(StickData *stick);
    /// @brief Ctrl+press: picks a handle or an anchor of @p stick under the cursor (Shift adds the
    ///        anchor to the selection, Alt takes it out). @return false on a miss.
    bool VectorEditPress(StickData *stick, Qt::KeyboardModifiers modifiers);
    /**
     * @brief A press of the Transform tool: a box handle, else an anchor or curve handle, else a
     *        shape (all its anchors), else the start of a lasso.
     */
    void VectorTransformPress(StickData *stick, Qt::KeyboardModifiers modifiers);
    /// @brief Which Transform box handle @p scene grabs: 0-7 a scale square, 8 the rotation knob, -1 none.
    int HitVectorTransformHandle(const QPointF &scene) const;
    /**
     * @brief The scene transform a VG_SCALE/VG_ROTATE drag stands for, from the press to @p scene.
     * @param constrain Shift: a corner scales both axes alike, the knob turns in 15 degree steps.
     */
    QTransform VectorGestureTransform(const QPointF &scene, bool constrain) const;
    /// @brief Maps the selected anchors of @p stick, as they were at the press (vec_shapes0), through @p scene_xf.
    void ApplyVectorTransform(StickData *stick, const QTransform &scene_xf);
    /**
     * @brief The magnet's and the smudge's shared step: each anchor of the current (visible) shape
     *        within @p radius_px screen pixels of @p centre goes where @p move sends it, the first
     *        change taking the gesture's undo snapshot (vec_needs_undo).
     * @param core 0..1: the part of the radius at full weight; the weight then falls as (1 - t^2)^2.
     * @param move (anchor scene position, weight 0..1) -> its new scene position.
     * @return false when no anchor moved.
     */
    bool MoveCurrentShapeNodes(const QPointF &centre, int radius_px, double core,
                               const std::function<QPointF(const QPointF&, double)> &move);
    /// @brief The vector half of mouseMoveEvent(); true when it handled the move.
    bool VectorMouseMove(QMouseEvent *event);
    /// @brief The vector half of mouseReleaseEvent(); true when it ended a vector gesture.
    bool VectorMouseRelease(QMouseEvent *event);
    /// @brief The vector half of keyPressEvent(); true when it consumed the key.
    bool VectorKeyPress(QKeyEvent *event);
    /// @brief Repaints @p stick, refreshes the layer/frame thumbnails and emits VectorShapesChanged().
    void VectorEdited(StickData *stick);
    /**
     * @brief SetGraphics()'s per-stick step: one attribute of the current paint onto @p stick and,
     *        for a VECTOR stick, onto its current shape (or every shape when @p all_shapes).
     */
    void ApplyStyleToStick(StickData *stick, int attribute, bool all_shapes);

    // ------- DRAW_IK tool state. Like the POLYGON session above, no StickData* is ------
    // ------- stored for the pending chain start: IkPendingStart() re-derives it from ---
    // ------- CurrentStick() each time, so an undo/frame-switch mid-gesture can't leave -
    // ------- a dangling pointer. The two preview items ARE genuinely transient scene ---
    // ------- state (there is no committed chain yet for paint() to draw from) ----------
    bool ik_drawing = false; ///< true between a chain's first click and its second (commit/reject) or Esc/tool-change (abort)
    QGraphicsLineItem *ik_preview_line = nullptr;  ///< dotted line, pending start handle to mouse
    QGraphicsPathItem *ik_preview_cross = nullptr; ///< cross following the mouse (previews the target position)

    /**
     * @brief The chain's not-yet-committed start stick during an DRAW_IK session.
     * @return CurrentStick() if ik_drawing is true, its role is IK_START and it has no
     *         target yet (still pending), else nullptr.
     */
    StickData *IkPendingStart();

    /**
     * @brief Removes the two transient preview items, if present.
     */
    void ClearIkPreviewItems();

    /**
     * @brief Aborts an in-progress chain: reverts the pending start back to IK_NONE
     *        (safe unconditionally — see the eligibility rule in FindIkStartCandidate(),
     *        which guarantees a stick can only reach IK_START through this one path) and
     *        clears the session state/preview. Esc and ChangeTool() both route here.
     */
    void CancelIkDrawing();

    /**
     * @brief "Near a stick's start handle" (P1-only proximity, not a whole-segment
     *        test) among sticks eligible to begin a NEW chain.
     * @param figure figure to search (always CurrentStickFigure() at call sites, same
     *        scoping DRAWPOLY/DRAWMULTI already use for their own first click).
     * @param scene_pos position to test.
     * @return the nearest eligible stick within the pick radius, or nullptr. Eligible
     *         means ik_role == IK_NONE (covers the spec's explicit "not IK_TARGET_ON"
     *         exclusion, and more broadly any stick already committed to another chain
     *         — reusing one would desync that chain's own role bookkeeping) and at
     *         least one child (spec: "has one or more child items").
     */
    StickData *FindIkStartCandidate(StickFigure *figure, const QPointF &scene_pos);

    /**
     * @brief "Near an existing chain's target handle" (P2-only proximity) among
     *        sticks already committed as a target, either polarity.
     * @param figure figure to search.
     * @param scene_pos position to test.
     * @return the nearest such stick within the pick radius, or nullptr.
     */
    StickData *FindIkTargetHandle(StickFigure *figure, const QPointF &scene_pos);

    /**
     * @brief The second click's validity test: a whole-segment proximity hit (the same
     *        metric FigureAtPoint() uses) that carries no IK role of its own yet and for
     *        which a valid chain start exists, anchored at the FIRST click's point and
     *        reached by an unbroken free-end-to-origin path (every link's P1 on the
     *        previous link's P2 — FABRIK's joint-sharing assumption). The start is
     *        RE-derived here (ResolveIkStartForTarget), not taken as `provisional_start`:
     *        when several sticks (e.g. two limbs) share the start anchor point, the first
     *        click cannot tell which branch the user means — the target's branch decides.
     * @param figure figure to search.
     * @param provisional_start the stick tentatively picked by the first click; only its
     *        P1 (the anchor point) and identity (as an allowed start) matter here.
     * @param scene_pos position to test.
     * @return the nearest valid target within the pick radius, or nullptr — "not valid,
     *         try again" per spec.
     */
    StickData *FindIkTargetCandidate(StickFigure *figure, StickData *provisional_start, const QPointF &scene_pos);

    /**
     * @brief Walk up from `target` and return the chain start anchored at ~`anchor_p1`,
     *        reachable by a geometrically continuous parent path (each link's P1 on its
     *        parent's P2). Resolves the branch ambiguity a shared start anchor creates
     *        (Group D follow-up): the branch that actually reaches the clicked target
     *        wins over the first click's arbitrary tie-break.
     * @param target the clicked effector.
     * @param anchor_p1 the first click's anchor (the provisional start's P1).
     * @param provisional_start allowed as a start even though the first click already
     *        marked it IK_START; every OTHER stick must be IK_NONE to qualify.
     * @return the resolved start (closest such ancestor to the target), or nullptr.
     */
    StickData *ResolveIkStartForTarget(StickData *target, const QPointF &anchor_p1, StickData *provisional_start);

    // ------- multi-selection: private state -------------------------------------------
    QGraphicsEllipseItem *multi_handle = nullptr; ///< thin light-blue transform handle drawn on the pivot (any selection, 1+ figures)
    QGraphicsRectItem *selection_bbox = nullptr;  ///< thin light-blue no-fill bounding box of the current selection (spec)
    QGraphicsRectItem *selection_band = nullptr;  ///< dotted selection rectangle; survives until the selection breaks
    bool band_dragging = false;       ///< true while the selection rectangle is being spanned
    bool multi_dragging = false;      ///< true while the whole selection is being translated by drag
    bool pivot_dragging = false;      ///< true while the transform handle/pivot is being relocated (handle drag or Ctrl+drag on empty canvas)
    bool space_dragging = false;      ///< true while the SC_DRAG_SELECTION key (Space) is held: the selection follows the cursor, dragged by its master stick(s)
    QPointF multi_center_buffer;      ///< pivot captured at gesture start (rotate/scale origin)
    // ---- transformation box (styled like the pixel-selection gizmo, applied to figures) ----
    int sel_box_gesture = 0;          ///< 0 none, 1 scale (uniform), 2 rotation: drag of a box handle
    int texture_arrow_gesture = 0;    ///< 0 none, 1 tail (offset), 2 tip (angle + scale): drag of the texture arrow
    bool texture_arrow_is_fill = true;///< which of the two arrows is being dragged
    // ---- MANIPULATE + Alt: the handle moves, the drawn shape stays (StickData::KeepDrawnShape()) ----
    bool manipulate_keep_shape = false; ///< Alt held at the last move of this drag; false when the shape below is not latched
    QTransform manipulate_frame0;       ///< the current stick's ShapeFrame() when Alt went down
    qreal manipulate_len0 = 0;          ///< its spine length when Alt went down
    // ---- DISPLACE tool: a drag on the current stick, its centre square or its knob ----
    int displace_gesture = 0;         ///< 0 none, 1 moving the drawn shape, 2 turning it about its centre
    bool displace_undo_taken = false; ///< the gesture's StoreUndo() is deferred to the first real move, so a plain click leaves no empty undo step
    StickXf displace_xf0;             ///< the edited set at press: every move re-applies the whole drag to it, so nothing drifts
    QPointF displace_press;           ///< press point, scene coordinates
    QPointF displace_centre;          ///< drawn centre at press: the turn's pivot
    /// @brief 1 on the centre handle, 2 on the knob, 0 elsewhere (DisplaceHandles()).
    int HitDisplaceHandle(const QPointF &scene) const;
    /// @brief Latches the press for a move (1) or turn (2) of the current stick's drawn shape.
    void BeginDisplace(int gesture);
    /// @brief Applies the whole drag from the press to the latched set, and refreshes what moved.
    void DragDisplace(const QPointF &scene);
    /**
     * @brief The arrow's tail, latched at press for the duration of a tip drag.
     *
     * The tail is what the tip's angle and length are measured FROM, and the anchor it sits on
     * depends on the texture's angle (TextureArrowAnchor() picks the side the arrow points to).
     * Recomputing it on every mouse move would therefore move the very origin the drag is being
     * measured against, the moment the drag crosses the stick's own direction.
     */
    QPointF texture_arrow_tail;

    /**
     * @brief Which texture arrow a scene click grabs.
     * @param scene the click position.
     * @param for_fill out: which of the two arrows was hit.
     * @param on_tip out: true for the arrow's tip (angle + scale), false for its tail (offset).
     * @return true on a hit.
     *
     * Deliberately the LOWEST-priority pick of the selection tool (spec): it reports a miss
     * whenever the click is also on a transformation-box handle or within grabbing distance
     * of any stick endpoint handle of the selection, so those two keep working exactly as
     * before wherever an arrow happens to lie over them.
     */
    bool HitTextureArrow(const QPointF &scene, bool *for_fill, bool *on_tip) const;

    /**
     * @brief Applies a texture-arrow drag to the current stick's fill or stroke brush.
     * @param scene the current cursor position.
     *
     * Rewrites one TextureXf: the tail sets the offset, the tip sets the angle and the scale
     * together (its distance from the tail IS the tile's painted size). The undo snapshot was
     * taken once, at press — this runs on every mouse move of the gesture.
     */
    void DragTextureArrow(const QPointF &scene);

    /**
     * @brief The arrow's geometry in SCENE units — the one form both brush kinds are converted
     *        to, so the drawing, the hit test and the drag are written once instead of twice.
     */
    struct ArrowXf {
        QPointF offset;      ///< displacement of the tail from TextureArrowAnchor(), scene units
        qreal   angle  = 0;  ///< direction in degrees, clockwise (QTransform's sign)
        qreal   length = 0;  ///< tail-to-tip distance in scene units, i.e. the scale
    };

    /**
     * @brief Scene length one unit of the brush's own placement measures.
     * @param brush the brush being pointed at.
     * @return the tile's longer side for a texture (so the arrow's length IS the painted size of
     *         one tile); the size of the box a gradient's 0..1 coordinates span otherwise.
     */
    qreal ArrowUnit(const QBrush &brush) const;

    /**
     * @brief Degrees the current stick's brush frame is turned from the scene's axes.
     * @return StickGraphicsItem::BrushFrameAngle() of the current stick, 0 when there is none.
     *
     * The rotational half of the same conversion ArrowUnit() does for lengths: without it a
     * stick-anchored placement, which is stored in the stick's own frame, is read as though it
     * were scene coordinates and a drag moves the paint along the stick's angle instead of along
     * the drag.
     */
    qreal ArrowFrameAngle() const;

    /**
     * @brief Reads the arrow's geometry out of whichever placement this brush kind keeps —
     *        QBrush::transform() for a texture, the gradient's own geometry for a gradient.
     */
    ArrowXf ReadArrow(const QBrush &brush) const;

    /**
     * @brief Writes the arrow's geometry back; the exact inverse of ReadArrow().
     */
    void WriteArrow(QBrush *brush, const ArrowXf &arrow) const;

    /**
     * @brief The current stick's fill or stroke brush, or an empty brush when there is none.
     * @param for_fill true for StickData::brush, false for the pen's paint.
     *
     * One accessor for the three places that need "whichever of the two brushes this control
     * acts on" — the arrow's geometry, its hit test and its drag.
     */
    QBrush CurrentTextureBrush(bool for_fill) const;

    /**
     * @brief The paint the arrows aim: the current shape's on a VECTOR stick, else the stick's.
     * @param stick TextureArrowStick(), non-null.
     */
    StickData::PaintRef ArrowPaint(StickData *stick) const;

    /**
     * @brief Scene point the arrow's offset is measured from: TextureArrowAnchor(), moved for a
     *        single tile anchored to the scene, whose offset is a position on the canvas.
     */
    QPointF ArrowBase(bool for_fill, qreal angle) const;

    /**
     * @brief Starts a drag of the texture arrow under @p scene, if there is one.
     * @return true when the press was taken (one undo step is stored).
     */
    bool TextureArrowPress(const QPointF &scene);

    /**
     * @brief The stick the texture arrows act on — the current one — or nullptr when there
     *        is no frame or nothing is selected.
     */
    StickData *TextureArrowStick() const;

    bool band_is_lasso = false;       ///< the rubber band gesture in progress is a lasso (no selection_band scene item)
    QPolygonF band_poly;              ///< lasso points (scene coordinates) accumulated during the drag

    /**
     * @brief The figures the handle/pivot/bbox act on: the multi-selection when 2+ are
     *        selected, otherwise the single current figure (if any). Empty on an empty
     *        frame or a figure with no sticks.
     */
    QList<StickFigure*> SelectedFigures() const;

    /**
     * @brief True when SelectedFigures() is non-empty (a handle/pivot is meaningful).
     */
    bool HasActiveSelection() const { return !SelectedFigures().isEmpty(); }

    /**
     * @brief True for the tools that show a selection handle/bbox (pick/transform tools);
     *        the drawing/scene-wide tools hide them.
     */
    bool ToolUsesSelection() const;

    /**
     * @brief Default pivot position: the master-stick origin (P1) of the single selected
     *        figure, or the average of the masters' origins for a multi-selection (spec).
     */
    QPointF SelectionPivotDefault() const;

    /**
     * @brief The pivot the transform tools actually use: for a single figure the
     *        persistent handle (master origin + StickFigure::pivot_offset), for a
     *        multi-selection the group pivot (multi_pivot). This is what ROTATE/SCALE
     *        turn/scale around (bug 3), not the bare master origin.
     */
    QPointF SelectionPivotCurrent() const;

    /**
     * @brief Endpoint bounding box (union of every selected stick's P1/P2) of the current
     *        selection, in scene coordinates.
     */
    QRectF SelectionBoundingBox() const;

    /**
     * @brief (Re)draws the transform handle and selection bounding box for the current
     *        selection, or removes them when nothing is selected / the tool doesn't use a
     *        selection. Optionally re-centers the pivot on SelectionPivotDefault().
     */
    void UpdateSelectionDecorations(bool recenter_pivot = false);

    /**
     * @brief Removes the handle and bounding-box items from the scene, if present.
     */
    void RemoveSelectionDecorations();

    /**
     * @brief Transformation-box handle positions in scene coords: 0-3 corners
     *        TL,TR,BR,BL; 4-7 edge mids top,right,bottom,left; 8 rotation knob above
     *        the top edge. Sits on SelectionBoundingBox().
     */
    void SelectionHandles(QPointF out[9]) const;

    /**
     * @brief Which transformation-box handle a scene point hits (within PolyPickRadius):
     *        0-7 a scale handle, 8 the rotation knob, -1 none.
     */
    int HitSelectionHandle(const QPointF &scene) const;

    /**
     * @brief Draws the shared transform-box gizmo: 8 white square scale handles (pts 0-7)
     *        and a round rotation knob (pt 8) with a stem to the top-mid handle (pt 4), in
     *        the light-blue cosmetic style used by BOTH the pixel-selection gizmo and the
     *        stickfigure transformation box.
     * @param painter the drawForeground painter (scene transform already applied).
     * @param pts 9 handle centres in SCENE coordinates (from GizmoHandles()/SelectionHandles()).
     * @param draw_outline also stroke the box quad (pts 0-3). true for the pixel gizmo (its
     *        box rotates with the gizmo, so it has no separate outline item); false for the
     *        stickfigure box, whose outline is already the selection_bbox scene item — passing
     *        true there would double-draw it. This bool is the ONLY difference between the two
     *        call sites; everything else (colour, handle size, shapes) is shared.
     */
    void DrawTransformHandles(QPainter *painter, const QPointF pts[9], bool draw_outline);

    /**
     * @brief True when the transformation box is shown and its handles are actionable —
     *        the NOTOOL selection tool with an active selection.
     */
    bool SelectionHandlesActive() const;

    /**
     * @brief Snapshot + per-figure buffers for a rotate gesture (shared by the ROTATE tool
     *        and the transformation-box rotation knob). Pivot = SelectionPivotCurrent().
     */
    void BeginSelectionRotate();

    /**
     * @brief Snapshot + per-figure buffers for a scale gesture (shared by the SCALE tool
     *        and the transformation-box scale handles). Pivot = SelectionPivotCurrent().
     */
    void BeginSelectionScale();

    /**
     * @brief Rotates SelectedFigures about multi_center_buffer by the drag increment
     *        (starting_coord -> coord); the ROTATE-tool move body, reused by the box knob.
     */
    void ApplySelectionRotate();

    /**
     * @brief Uniformly scales SelectedFigures about multi_center_buffer by the drag ratio
     *        (dist(coord)/dist(starting_coord)); the SCALE-tool move body, reused by the box.
     */
    void ApplySelectionScale();

    /**
     * @brief The figure owning a stick close enough to the position (segment distance
     *        within the pen width or the pick radius), or nullptr for empty canvas.
     */
    StickFigure *FigureAtPoint(const QPointF &scene_pos);

    /**
     * @brief The stick a DRAWPOLY/DRAWMULTI session is feeding, or nullptr.
     * @param wanted_type the StickType the active tool edits (POLYGON or MULTILINE).
     * @return CurrentStick() if it matches and has a live view, else nullptr.
     */
    StickData *PolySessionStick(qint32 wanted_type);

    /**
     * @brief Removes one stick (and its subtree) from the model, the scene and the
     *        frame's z-order list — the Delete-key path reused by DRAWMULTI's Esc-cancel,
     *        a cancelled DRAWTEXT prompt, the delete-last-vertex rule and deleting a
     *        stick's last variation.
     * @param stick stick of the current figure to remove; must be non-null.
     */
    void DeleteWholeStick(StickData *stick);

    /**
     * @brief Deletes one vertex of a POLYGON/MULTILINE (a MULTILINE vertex takes the
     *        branches growing out of it along); deletes the whole stick instead when a
     *        MULTILINE would be left with a single vertex. The caller takes the undo snapshot.
     * @return false when the whole stick was deleted.
     */
    bool DeleteVertex(StickData *stick, int vertex_idx);

    /**
     * @brief Delete key: removes every vertex Ctrl-selected in the current frame, as one
     *        undo step.
     * @return false when no vertex was selected (the key then deletes sticks as before).
     */
    bool DeleteSelectedVertices();

    /**
     * @brief Zoom-aware pick radius for vertices/edges: handle_size screen pixels
     *        converted to scene units, so "very close" feels the same at any zoom.
     * @return the radius in scene coordinates.
     */
    float PolyPickRadius();

    /**
     * @brief Makes the view pannable/rotatable about the viewport centre at any zoom.
     *
     * QGraphicsView re-centres its scene rect whenever it fits the viewport, which swallows
     * a pan and pivots a rotation on the canvas instead of the screen centre. This grows the
     * VIEW's own scene rect (never the scene's, which icons and exports read) to a few
     * viewport diagonals around the current centre, so it cannot fit at any angle.
     * Called at the press of a PANVIEW/ROTATEVIEW drag; ResetView() undoes it.
     */
    void UnlockViewNavigation();

    /**
     * @brief One ROTATEVIEW/ZOOMVIEW step, pivoting on the CANVAS centre: it stays at
     *        view_pivot_screen, the screen spot it had when the drag was pressed.
     * @param degrees rotation to add, clockwise.
     * @param factor zoom multiplier (1 = none).
     */
    void TurnAndZoomView(qreal degrees, qreal factor);

    QPoint view_drag_last;        ///< PANVIEW: cursor position at the previous move; ZOOMVIEW: at the press
    QPoint view_pivot_screen;     ///< ROTATEVIEW/ZOOMVIEW: the canvas centre's viewport position at the press
    qreal view_rotate_offset = 0; ///< ROTATEVIEW: view angle minus cursor angle (about the pivot) at the press
    qreal view_zoom_start = 1;    ///< ZOOMVIEW: ViewZoom() at the press

    /**
     * @brief Ends a DRAWPOLY point-adding session: clears the session flags and the
     *        next-vertex preview, repaints the polygon.
     */
    void FinishPolygonSession();

    /**
     * @brief Clears every polygon vertex selection in the current frame (the Ctrl
     *        multi-select of the NOTOOL/CLAMP tools).
     */
    void DeselectAllVertices();

    /**
     * @brief Finds the POLYGON/MULTILINE stick of the current frame with a vertex
     *        within the pick radius of a position.
     * @param scene_pos position to test.
     * @param vertex_idx out: (virtual) index of the found vertex.
     * @param type_filter restrict to one StickType, or -1 for both editable types.
     * @return the stick, or nullptr if no vertex is close enough.
     */
    StickData *FindPolygonVertex(const QPointF &scene_pos, int *vertex_idx, qint32 type_filter = -1);

    /**
     * @brief Finds the POLYGON/MULTILINE stick of the current frame with an edge
     *        within the pick radius of a position (used to insert vertices).
     * @param scene_pos position to test.
     * @param insert_idx out: (virtual) insertion index for a vertex on that edge.
     * @param type_filter restrict to one StickType, or -1 for both editable types.
     * @return the stick, or nullptr if no edge is close enough.
     */
    StickData *FindPolygonEdge(const QPointF &scene_pos, int *insert_idx, qint32 type_filter = -1);
    /**
     * @brief Performs one click of the 2-click drawing gesture.
     * @param point click position in scene coordinates.
     * @param mode the active DRAW* tool id (decides the resulting StickData type).
     *
     * First click starts a stick (StickFigure::StartDrawing() + AttachView()); second
     * click finishes it (EndDrawing()) and files it in the frame's z-order list.
     */
    void DrawCmd(QPointF* point, int mode);

    // ---- Freehand draw-mode internals ------------------------------------------------
    /// @brief One draw-local undo entry: the whole layer stack (copy-on-write, so the layers a
    ///        step did not touch are shared) and which layer was active. The active layer is
    ///        stored cut to its own pixels (PushDrawUndo()), not as the whole canvas.
    struct DrawUndoState {
        QList<FreehandLayer> layers;
        int layer = 0;
        bool depth_enabled = false;
    };
    QList<DrawUndoState> draw_undo; ///< per-step layer-stack snapshots (session-local undo chain)
    qint64 draw_last_push_key = 0;  ///< draw_layer_canvas.cacheKey() at the last PushDrawUndo(): unchanged = reuse that crop
    /// @brief Puts a draw_undo entry back: layers, active layer, working canvas, repaint, panel.
    void RestoreDrawState(const DrawUndoState &state);
    /**
     * @brief Shared start of every layer edit: false outside draw mode; otherwise commits a
     *        floating pixel selection and syncs the working canvas into its layer.
     */
    bool BeginLayerEdit();
    /// @brief Shared end of every layer edit: reload the canvas, push one undo step, repaint, announce.
    void EndLayerEdit();
    int draw_undo_idx = -1;       ///< current position in draw_undo (-1 = empty)
    bool draw_stroking = false;   ///< true between brush press and release
    /// @brief What a modifier+drag with a brush tool is changing (draw_adjusting); nothing is painted meanwhile.
    enum BrushAdjust {
        ADJUST_NONE = 0,
        ADJUST_SIZE,              ///< Ctrl+drag: draw_brush_size
        ADJUST_OPACITY            ///< Alt+drag: draw_brush_opacity
    };
    int draw_adjusting = ADJUST_NONE; ///< the BrushAdjust drag in progress
    int draw_adjust_press_x = 0;  ///< draw_adjusting: viewport x of the press
    int draw_adjust_start = 0;    ///< draw_adjusting: the value at the press
    QPointF draw_last_pos;        ///< last stamped scene position, for stroke interpolation
    double draw_dab_carry = 0;    ///< canvas distance walked since the last dab, carried across segments so spacing is measured along the whole stroke instead of restarting at every mouse-move
    QLineF draw_orig_line;        ///< the stick's skeleton (the 2-click line) stashed on entry, restored on exit so the freehand keeps a normal-stick origin/rotation
    QTransform draw_disp;         ///< canvas display transform, mirrors paint(): scene = draw_disp.map(pixel - canvasCenter). The canvas is painted in the stick's ROTATED frame, so the drawing is born at the stick's position/rotation and needs no re-rotation on exit
    QTransform draw_disp_inv;     ///< inverse of draw_disp, for scene -> canvas-pixel mouse mapping
    QTransform draw_branch;       ///< the global Stick Transforms acting on the canvas (the stick's own and its ancestors'), scene -> scene; draw_disp ends with it
    double draw_px_scale = 1;     ///< stick units per canvas pixel: 1 unless a global transform scales the canvas, which keeps its pixel count at the viewport's
    double draw_theta = 0;        ///< the stick's rotation (its img_angle) during the session

    /** @brief Pressure multiplier centred on 1.0 at a "normal" (half-way) pen press: the
     *  dialled-in brush size/opacity comes out exactly at draw_pressure_val==0.5, a harder
     *  press scales above it (up to 2x at full pressure) and a lighter one scales below. */
    double PressureFactor() const;
    /** @brief The loose draw_brush_* fields gathered into the BrushStroke that BrushDab() takes. */
    BrushStroke DrawBrush() const;
    DabCache draw_dab_cache;          ///< last dab built by StampBrush() (see BrushDab())
    QImage draw_feather_mask;         ///< eraser feather tip, built for draw_feather_softness
    int draw_feather_softness = -1;   ///< softness draw_feather_mask was built for (-1 = none)
    qint64 draw_feathered_from = 0;   ///< cacheKey() of the dab draw_feathered_dab was cut from
    QImage draw_feathered_dab;        ///< that dab with the eraser feather applied
    /**
     * @brief Stamps one brush dab (tinted/eraser) onto draw_canvas at a canvas-pixel point.
     * @param canvas_painter an active painter on draw_canvas, shared by the dabs of one segment.
     * @param canvas_px dab centre in canvas pixels.
     * @return the canvas-pixel rect the dab covered (empty when nothing was stamped).
     */
    QRect StampBrush(QPainter &canvas_painter, const QPointF &canvas_px);
    /**
     * @brief One dab of the smudge, blur, burn, dodge or sponge tool on draw_canvas.
     * @details Smudge and blur pull the pixels toward the carried paint or their blurred value,
     *          weighted by the dab's coverage, opacity and the tool's strength. Burn and dodge
     *          apply the GIMP-style exposure curve from the press-time snapshot through the
     *          stroke's max brush coverage (constant per stroke); alpha is preserved. Sponge
     *          lowers or raises the HSL saturation, every dab adding to the ones before.
     * @param canvas_px dab centre in canvas pixels.
     * @return the canvas-pixel rect the dab covered (empty when nothing was touched).
     */
    QRect FilterDab(const QPointF &canvas_px);
    QImage draw_smudge_carry;     ///< DT_SMUDGE: the paint the brush carries, the pixels of the last dab; null at a stroke start
    QImage draw_tone_source;      ///< DT_BURN/DT_DODGE: the active canvas at the press (constant application per stroke)
    QImage draw_tone_mask;        ///< DT_BURN/DT_DODGE: per-pixel stroke coverage (Grayscale8), max over the dabs
    QImage draw_sponge_source;    ///< DT_SPONGE: the canvas before the dabs counted in draw_sponge_keep
    QImage draw_sponge_keep;      ///< DT_SPONGE: per-pixel product of (1 - weight) over the dabs (Grayscale16, 65535 = 1)
    qint64 draw_sponge_key = 0;   ///< DT_SPONGE: the canvas cacheKey() the last dab left; another key = start over
    int draw_sponge_key_mode = SPONGE_DESATURATE; ///< DT_SPONGE: the SpongeMode draw_sponge_keep was built with
    /** @brief Stamps the brush along a scene-space segment (interpolated by brush spacing). */
    void PaintStrokeSegment(const QPointF &from_scene, const QPointF &to_scene);
    QImage draw_magnet_source;    ///< DT_MAGNET: the canvas at the press (premultiplied); null outside a magnet stroke
    QPointF draw_magnet_press;    ///< DT_MAGNET: the press, canvas pixels
    double draw_magnet_radius = 0; ///< DT_MAGNET: the reach around the press (half the brush size), canvas pixels
    QRect draw_magnet_dirty;      ///< DT_MAGNET: the canvas pixels the last MagnetDrag() rewrote
    /**
     * @brief The magnet's drag (DT_MAGNET): draw_magnet_source warped so the pixels within
     *        draw_magnet_radius of the press move by the drag to @p scene times draw_magnet_strength,
     *        less the farther they lay, then written on draw_canvas and repainted.
     * @param scene the cursor, scene coordinates.
     */
    void MagnetDrag(const QPointF &scene);
    /** @brief Truncates any redo tail and pushes a copy of the current canvas onto draw_undo. */
    void PushDrawUndo();
    /**
     * @brief Paints a rectangle, or the ellipse inside it, with the Style column's fill and border
     *        (DT_RECT/DT_ELLIPSE release). One draw-local undo step; an empty box paints nothing.
     * @param box the dragged box, scene coordinates.
     * @param ellipse true for the ellipse, false for the rectangle.
     */
    void StrokeDrawShape(const QRectF &box, bool ellipse);

    // ---- Pixel-selection internals ---------------------------------------------------
    int     draw_sel_gesture = 0; ///< 0 none, 1 new-rect, 2 new-lasso, 3 move, 4 scale, 5 rotate, 6 new-polygon (spans several clicks)
    int     draw_sel_handle = -1; ///< scale-handle index (0..7) during a scale gesture
    int     draw_sel_op = 0;      ///< pending new-selection op: 0 replace, 1 add, 2 subtract
    QPointF draw_sel_p0;          ///< gesture anchor, canvas px (rubber-band start / move-prev)
    QPolygonF draw_lasso;         ///< lasso points / committed polygon vertices, canvas px
    QPointF draw_sel_t0;          ///< gizmo translation at gesture start
    double  draw_sel_r0 = 0;      ///< gizmo rotation at gesture start
    double  draw_sel_sx0 = 1, draw_sel_sy0 = 1; ///< gizmo scale at gesture start
    double  draw_sel_ang0 = 0;    ///< pointer angle (deg) at rotate-gesture start

    /** @brief Upright frame -> canvas pixel: cancels the canvas's on-screen rotation (the stick's),
     *  so a box axis-aligned in this frame shows upright on screen. */
    QTransform SelFrame() const;
    QTransform PixelGizmo() const;         ///< current gizmo transform, canvas px -> canvas px
    void GizmoHandles(QPointF out[9]) const; ///< 8 box handles + rotation handle, canvas px (post-gizmo)
    int  HitPixelHandle(const QPointF &scene) const; ///< handle idx under a scene point, 8=rotate, -1 none
    void LiftPixelFloat();                 ///< cut selected pixels out of the canvas into draw_float
    void CommitPixelFloat();               ///< stamp draw_float (transformed) back, push a draw-undo step
    void SetPixelSelection(const QRegion &r, int op); ///< replace/add/subtract, recompute bounds+reset gizmo
    void BakePixelTransform();             ///< commit a float and move the selection to where its pixels went
    /** @brief Pixel-selection mouse-down: starts a new marquee (rect/lasso, Shift=add/Alt=subtract)
     *  or a move/scale/rotate gesture when a handle/box is grabbed. Driven by mousePressEvent. */
    void DrawSelPress(const QPointF &scene, Qt::KeyboardModifiers mods);
    /** @brief Pixel-selection mouse-drag: extends the marquee or applies the active gizmo gesture.
     *  Driven by mouseMoveEvent while draw_sel_gesture is set. */
    void DrawSelMove(const QPointF &scene);
    /** @brief Pixel-selection mouse-up: commits a freshly-drawn rect/lasso into the selection;
     *  a move/scale/rotate leaves its float active. Driven by mouseReleaseEvent. */
    void DrawSelRelease(const QPointF &scene);
    /** @brief Ends a polygonal selection (gesture 6): with @p commit and >=3 vertices the polygon
     *  becomes the selection with the pending op; otherwise it is dropped. */
    void FinishPolySelection(bool commit);

    /**
     * @brief Cleanup run when leaving a tool (called by SetTool before switching).
     *
     * Mostly cancels a half-finished draw so an unfinished stick doesn't survive a tool
     * change, and frees the image draw buffer when leaving DRAWIMG.
     */
    void ChangeTool();

    // QWidget interface


protected:
    /**
     * @brief Mouse wheel steps the current-stick selection up/down the z-order, staying
     *        within the current figure's sticks.
     */
    virtual void wheelEvent(QWheelEvent *event) override;
};

/**
 * @brief Renders @p sticks into a 50x50 white icon (the layer, library and variation thumbnails).
 * @param sticks pure-data sticks with no view of their own: each is wrapped in a throwaway view
 *        (a live stick would have its view back-pointer stolen: pass CloneForRender() copies).
 * @param source the scene rect to show; empty = the sticks' own bounds plus a margin, which is
 *        what a single stick's thumbnail wants.
 */
QIcon RenderSticksIcon(const QList<StickData*> &sticks, const QRectF &source = QRectF());

#endif // MYVIEW_H
