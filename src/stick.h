#ifndef STICK_H
#define STICK_H
#include <QGraphicsItem>
#include <math.h>
#include <style.h>
#include <QPainter>
#include <QGraphicsScene>
#include <QLabel>
#include <QSet>
#include <stickdata.h>
#include <layeroptions.h>
#include <QGraphicsEffect>
#include <QHash>
#include <QTextLayout>
#include <memory>

#define STEPCHILD -1    ///< legacy marker for "attached to the parent's origin" (kept for old call sites)
#define STKTYPE 90000   ///< QGraphicsItem::type() id, lets scene code recognize stick items (see SceneRemover)
#define MAXDEPTH 99.9f  ///< upper clamp for the user-editable depth (Z) of a stick
#define MINDEPTH -99.9f ///< lower clamp for the user-editable depth (Z) of a stick

extern QLabel *dbg_lbl;
class StickFigure;
class VectorShapeLayerItem;

/**
 * @brief The view: paints a StickData, handles mouse-driven interaction, owns nothing
 *        persistent.
 *
 * REFACTOR_PLAN.md Phase 2c completes the split Phase 1a started: `StickGraphicsItem`
 * (formerly `stick`) no longer derives from `StickData` (that bridge is gone) — it
 * holds a non-owning `StickData*` (`data`) and adds only what genuinely needs a
 * `QGraphicsScene` or reflects a live UI session: endpoint handles, selection/highlight
 * state, and the geometry/angle caches used while dragging.
 * `FramePresenter::AttachView()`/`DetachView()` (framepresenter.h) are the only code
 * that constructs or destroys one for a stick actually on screen — everywhere else
 * (undo, copy/paste, the library) works with `StickData` alone and never touches this
 * class at all.
 */
class StickGraphicsItem:public QGraphicsItem
{

public:
    enum { Type = STKTYPE };
//-------- methods ----------//

    /**
     * @brief Qt item-type id so scene iteration code can tell sticks from handles/frames.
     * @return always STKTYPE.
     */
    int type() const override { return Type; }

    /**
     * @brief Wraps a StickData for display; the data is not copied or owned.
     * @param stick_data record to present; must outlive this view.
     *
     * Only constructor since Phase 2c — call sites that used to build a `stick` and
     * its data together now build (or `Clone()`) a `StickData` first, then wrap it via
     * `FramePresenter::AttachView()`.
     */
    StickGraphicsItem(StickData *stick_data);

    /**
     * @brief Frees the endpoint handles. Does NOT touch `data` — non-owning.
     */
    ~StickGraphicsItem();

    StickData *data = nullptr; ///< non-owning; the persistent record this view presents

    // GetP2() è stato eliminato nel safety sweep: nessun chiamante rimasto, e passava
    // gradi (QLineF::angle()) a cos()/sin() che si aspettano radianti

    /**
     * @brief Scene bounding box of the item.
     * @return the cached rect (br), kept "positive" by UpdateBr().
     */
    QRectF boundingRect() const ;

    QRectF br;                   ///< cached bounding rect served to the scene by boundingRect()

    /**
     * @brief Scales the current image variant to the stick's length and user scale factors.
     * @return the scaled image, ready to be painted.
     */
    QImage CalcImg();

    /**
     * @brief The size CalcImg() scales to, without scaling anything.
     * @return the painted size in scene units; empty when there is no usable image.
     */
    QSizeF CalcImgSize() const;

    /**
     * @brief CalcImg() in grey with its alpha kept, as an onion render paints it; cached app-wide.
     * @return the grey image at the painted size; null when there is no usable image.
     */
    QImage OnionGreyImg();

    /**
     * @brief FREEHAND: where a grid pixel is painted, the same chain paint() applies (grid -> painted
     *        size, img_offset, img_angle_offset, the stick's frame).
     * @return grid pixels -> scene; the identity when there is no usable image.
     */
    QTransform FreehandGridToScene() const;

    /**
     * @brief Paints the stick according to its StickData (type, pen, brush, image).
     */
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget);

    /**
     * @brief Recomputes bounding rect and angle, then schedules a scene repaint.
     * @param mode 1 while dragging (merges old+new rects to avoid ghosting), 0 otherwise.
     */
    void Refresh(int mode);

    /**
     * @brief Replaces the stick's segment.
     * @param line new segment; copied into `data->my_line`.
     */
    void SetLine(QLineF* line);

    /**
     * @brief Finalizes an interactive rotation, refreshing this stick and its children.
     */
    void EndRotation();

    /**
     * @brief Interactive rotation: points the stick towards the dragged position.
     * @param point mouse position in scene coordinates.
     */
    void Rotate(QPointF* point);

    /**
     * @brief Interactive manipulation: moves the free end, dragging children along.
     * @param point mouse position in scene coordinates.
     * @param rigid_children true (Ctrl) translates every descendant by the free end's displacement,
     *        so the chain keeps its shape; false re-anchors only the direct children's P1, which
     *        stretches and turns them.
     */
    void Manipulate(QPointF* point, bool rigid_children = false);

    

    /**
     * @brief Tells whether this stick's data is its figure's master (tree root).
     * @return true when the owning figure's master_stick is this stick's data.
     */
    bool IsMaster() const;
    // ------- POLYGON / MULTILINE vertex editing (all positions in SCENE coordinates; -
    // ------- the normalized-local storage conversion happens inside, via -------------
    // ------- StickData::PolygonTransform()). Vertex indices are VIRTUAL: for a -------
    // ------- POLYGON they index polygon_points directly; for a MULTILINE index 0 is --
    // ------- my_line.p1(), the last index is my_line.p2(), and everything between ----
    // ------- maps to polygon_points[i-1] (plus the parallel width/curvature lists). --

    /**
     * @brief The editable vertex chain in scene coordinates (no preview vertex).
     * @return POLYGON: every polygon_points entry mapped; MULTILINE: P1 + mapped
     *         interior vertices + P2; empty for any other type.
     */
    QPolygonF SceneVertices() const;

    /**
     * @brief Adds a vertex to a POLYGON/MULTILINE stick and repaints.
     * @param scene_point click position in scene coordinates.
     * @param insert_idx virtual insertion index; -1 (default) appends (POLYGON) /
     *        inserts before P2 (MULTILINE). MULTILINE endpoints cannot be displaced:
     *        the index is clamped to the interior range, and the new vertex splits the
     *        edge that ends in vertex insert_idx (StickData::vertex_parents).
     * @return true on success.
     */
    bool AddPolygonPoint(const QPointF &scene_point, int insert_idx = -1);

    /**
     * @brief MULTILINE only: extends the path — the current P2 becomes an interior
     *        vertex and the new point becomes the path's end (my_line.p2()).
     * @param scene_point the new endpoint.
     * @param cap StickData::VertexCap of the new endpoint (the old one keeps its own).
     * @return true on success.
     */
    bool AppendMultilineVertex(const QPointF &scene_point, qint32 cap = StickData::CAP_ROUND);

    /**
     * @brief MULTILINE only: adds a branch vertex hanging from an existing vertex, without
     *        touching P1/P2 (the main line extends through AppendMultilineVertex()).
     * @param from_idx virtual index of the vertex the new one hangs from; P2 is refused.
     * @param scene_point the new vertex, in scene coordinates.
     * @return the new vertex's virtual index (it stays valid across later appends), or -1.
     */
    int BranchMultilineVertex(int from_idx, const QPointF &scene_point);

    /**
     * @brief Finds the vertex nearest to a scene position.
     * @param scene_pos position to test.
     * @param min_dist_out optional out: distance to the returned vertex, scene units.
     * @return virtual vertex index, or -1 if the stick has no editable vertices.
     */
    int SelectPolygonPoint(const QPointF &scene_pos, float *min_dist_out = nullptr);

    /**
     * @brief Moves one vertex to a scene position and repaints. Moving a MULTILINE
     *        endpoint rebuilds the stick's frame (my_line/img_angle) while keeping
     *        every other vertex fixed in the scene.
     * @param index virtual vertex to move.
     * @param scene_pos new position in scene coordinates.
     * @return true on success.
     */
    bool EditPolygonPoint(int index, const QPointF &scene_pos);

    /**
     * @brief Removes one vertex and repaints. Removing a MULTILINE endpoint promotes
     *        its neighbor to being the new P1/P2 (frame rebuild, other vertices stay
     *        put). The caller enforces any minimum-count rule (e.g. MyView deletes the
     *        whole stick when a MULTILINE would drop below 2 vertices).
     * @param index virtual vertex to remove.
     * @return true on success.
     */
    bool DeletePolygonPoint(int index);

    /**
     * @brief Where a new vertex should be inserted so it lands on the nearest edge.
     *        POLYGON edges include the closing edge; MULTILINE edges are its tree's
     *        (parent, child) pairs.
     * @param scene_pos position to test.
     * @param dist_out optional out: distance from scene_pos to that edge, scene units.
     * @return virtual insertion index (see AddPolygonPoint()).
     */
    int NearestEdgeInsertIndex(const QPointF &scene_pos, float *dist_out = nullptr);

    /**
     * @brief Shows/moves the transient next-vertex preview that follows the mouse
     *        during a DRAWPOLY session; paint() renders it as one more vertex.
     * @param scene_pos current mouse position.
     * @param insert_idx where the vertex would be inserted (see NearestEdgeInsertIndex);
     *        ignored for a MULTILINE, whose preview always goes after the last vertex.
     * @param preview_parent MULTILINE only: the vertex the preview hangs from; -1 = P2.
     * @param preview_cap MULTILINE only: the StickData::VertexCap the click would give it.
     */
    void SetPolygonPreview(const QPointF &scene_pos, int insert_idx, int preview_parent = -1,
                           qint32 preview_cap = StickData::CAP_ROUND);

    /**
     * @brief Hides the next-vertex preview and repaints.
     */
    void ClearPolygonPreview();

    /**
     * @brief SceneVertices() plus the preview vertex (when active) at its insertion
     *        index — the exact chain paint() renders.
     */
    QPolygonF ScenePolygon() const;

    /**
     * @brief Re-anchors a pattern/gradient/image brush so it honours
     *        StickData::brush_follows_stick, whatever coordinate frame this stick type
     *        paints in.
     * @param source the brush as stored on the record (fill, or a pen's paint).
     * @return the same brush with its transform adjusted; @p source unchanged when there
     *         is nothing to re-anchor.
     *
     * A brush paints in the painter's CURRENT logical frame, and the stick types disagree
     * about what that is: RECT/CIRCLE/TRAPEZOID/TAPER/TEXT/IMAGE fill inside the stick's
     * own translated+rotated frame, so a texture or gradient follows the stick for free,
     * while LINE/POLYGON/MULTILINE draw straight in scene coordinates, where it does not.
     * This is why a gradient-stroked LINE looked pinned to the scene while a gradient-filled
     * RECT rotated correctly.
     *
     * Both directions are a single pre-multiplication of the brush transform by the stick's
     * local frame, or by its inverse. How much of that frame goes in depends on the brush,
     * and the difference is not cosmetic:
     * - a **texture** lives in logical coordinates, so it needs the WHOLE frame
     *   (translation included) to move and turn with the stick;
     * - a **QGradient::ObjectMode gradient** that must FOLLOW the stick is already anchored to
     *   the shape's bounding box, so it needs the ROTATION ONLY, and taken **about the centre
     *   of that box**. Composing the translation as well slides the gradient off the shape and
     *   the fill collapses to one flat colour; rotating about the box's ORIGIN instead of its
     *   centre is the same mistake in miniature — the transform of an ObjectMode gradient acts
     *   in the box's own 0..1 space, whose origin is its top-left CORNER, so a corner-pivoted
     *   rotation swings the gradient axis partly (or, at -90°, entirely) outside the shape.
     *   Both were measured, not reasoned about.
     * - a **QGradient::ObjectMode gradient that must NOT follow the stick** cannot be handled
     *   by a transform at all, in either direction: ObjectMode *means* "relative to the painted
     *   shape's bounding box", so the box travels with the stick and the gradient with it no
     *   matter what is composed. Compensating the rotation fixes the gradient's DIRECTION and
     *   leaves its POSITION riding along, which is exactly how the bug looked. Such a gradient
     *   is therefore REBUILT as a LogicalMode one anchored to the scene rect — see
     *   SceneAnchoredGradient() in stick.cpp. The returned brush is then a different brush from
     *   @p source, not merely a re-transformed one; it is the only case where that happens.
     *
     * A solid colour and Qt::NoBrush are returned untouched: they have no geometry to anchor.
     */
    QBrush AlignBrush(const QBrush &source) const;

    /**
     * @brief Where a texture brush's tile lands, mapped from the tile's own pixels to scene
     *        coordinates.
     * @param source the brush as stored on the record (fill, or a pen's paint).
     * @return the full tile-pixel -> scene mapping, i.e. the brush transform composed with
     *         whatever part of the stick's frame AlignBrush() decided the brush paints in.
     *
     * The one place that knows where a texture actually ends up on the canvas. Two callers
     * need that, for opposite reasons: SingleInstanceClip() maps the tile's rectangle FORWARD
     * to find the one instance it must keep, and MyView's texture arrow handle maps the
     * user's drag BACK to figure out which scale/angle/offset it asks for.
     */
    QTransform TextureToScene(const QBrush &source) const;

    /**
     * @brief How much a brush's own placement frame is turned relative to the SCENE, in degrees
     *        (QTransform's clockwise-positive convention).
     * @param data the stick record the brush belongs to.
     * @param follows_stick the paint's own flag (StickData::PaintRef): a VECTOR shape has its own.
     * @return the stick's frame rotation when the paint is anchored to the stick, 0 when it is
     *         anchored to the scene.
     *
     * The angle half of what TextureToScene() answers for a texture's position, and the piece a
     * GRADIENT has no TextureToScene() to ask (its numbers are in a normalized box, not in tile
     * pixels). One value serves both, because AlignBrush() ends up applying the same rotation to
     * either: the whole local frame for a texture, and its rotation about the box centre for an
     * ObjectMode gradient (ObjectGradientTurn()) — and for the types that fill in scene
     * coordinates it is the box itself that is already unturned. So anything that has to convert
     * between a brush's stored placement and the canvas — MyView::ReadArrow()/WriteArrow(), i.e.
     * the texture arrow handle — needs exactly this and nothing else.
     */
    static qreal BrushFrameAngle(const StickData *data, bool follows_stick);

    /**
     * @brief Anchors a paint to the stick or to the scene, leaving its textures where they are.
     * @param data the stick record the paint belongs to.
     * @param paint the stick's or the vector shape's paint (StickData::Paint()).
     * @param follows the new value of its brush_follows_stick.
     *
     * The flag decides which frame a texture's transform is read in, so writing it alone turns and
     * moves the pattern. Every change of the flag on an existing paint goes through here.
     */
    static void SetPaintFollows(const StickData *data, const StickData::PaintRef &paint, bool follows);

    /**
     * @brief The single tile instance a non-tiling texture fill paints, in SCENE coordinates.
     * @param source the fill brush.
     * @return the tile's rectangle mapped through TextureToScene(), or an EMPTY path when the
     *         brush tiles, isn't a texture, or has no tile — i.e. when there is nothing to clip.
     *
     * Qt has no non-repeating brush style, so StickData::texture_tiled is enforced by clipping
     * rather than by the brush: the shape is still filled with the ordinary tiling brush and
     * every repeat except the one the texture transform places is clipped away. Returns the path
     * instead of touching the painter so the caller can decide the painter state in one place
     * (and so it can be tested without one).
     */
    QPainterPath SingleInstancePath(const QBrush &source) const;

    /**
     * @brief How opaque a fill should be painted, over and above whatever alpha its own paint
     *        carries.
     * @param source the fill brush.
     * @return 1.0 for everything except a texture, whose opacity is the alpha of
     *         QBrush::color().
     *
     * A texture brush ignores its QBrush::color() when rendering — Qt documents setColor() as
     * having no effect on one — which leaves that colour's ALPHA as a field the brush already
     * has, already streams, and otherwise never uses. So the opacity sliders write there for a
     * texture exactly as they write into the colour itself for a solid fill, and there is one
     * opacity concept rather than two: **the brush colour's alpha is the paint's opacity** — for
     * a solid it IS the colour, for a texture it multiplies the tile.
     *
     * A gradient is excluded because it needs nothing here: its opacity is in its stops (see
     * ReadPaintOpacity(), stickdata.h), which Qt already honours when it renders one — fading it a
     * second time with the painter would square it.
     */
    static qreal FillOpacity(const QBrush &source);

    /**
     * @brief Paints a shape with a fill and an outline, splitting the two into separate passes
     *        when they must not share the painter's state.
     * @param painter the painter, in SCENE coordinates (the clip is stored in device space at
     *        the setClipPath() call, so the local frame installed below cannot disturb it); its
     *        pen is already the stick's and is left as it was found.
     * @param fill the fill brush, as stored on the record.
     * @param shape the shape to paint, in the frame this stick type paints in — the stick's own
     *        translated+rotated one for RECT/CIRCLE/TRAPEZOID/TAPER, scene coordinates for
     *        POLYGON. Which of the two it is comes from the type, not from an argument, so the
     *        answer cannot drift from the one AlignBrush() uses.
     *
     * A single Qt draw call paints a shape's fill and its outline together, so anything applied
     * for the fill's sake — the single-instance clip, a fill opacity — lands on the outline too:
     * the clip chops it into a fragment, the opacity fades it. Hence two passes when (and only
     * when) either is in force: the fill clipped/faded and penless, then the outline plain and
     * brushless. Every other case is one pass, exactly as before.
     *
     * A shape rather than a callable because the outline is now also something to be WALKED, not
     * only drawn: a brush border (StickData::stroke_brush) stamps a tip along this very path.
     */
    void FillAndStroke(QPainter *painter, const QBrush &fill, const QPainterPath &shape) const;

    /**
     * @brief Draws the outline of @p shape the way this stick's record asks for it: stamped with
     *        the border brush when it has one, traced by the pen otherwise.
     * @param painter the painter, in SCENE coordinates.
     * @param shape the outline, in the same frame FillAndStroke() takes it.
     * @return true when the brush border painted it, false when the caller must draw it itself.
     *
     * Called by FillAndStroke() for the shape types and directly by paint()'s LINE and MULTILINE
     * branches, which have an outline but no fill to go with it. Never stamps during an onion
     * render — a ghost frame is flat grey by definition.
     */
    bool StrokeWithBrush(QPainter *painter, const QPainterPath &shape) const;

    /// @brief Whether the paint being drawn follows the stick: paint_shape's flag, or the stick's.
    bool PaintFollowsStick() const;
    /// @brief Whether the fill being drawn tiles: paint_shape's flag, or the stick's.
    bool PaintTiled() const;
    /// @brief The stored border brush of what is being drawn: paint_shape's, or the stick's.
    const BrushStroke &PaintStrokeBrush() const;

    //-------- variables----------//
    /**
     * @brief True on the throwaway views MyView::RenderOnionSkin() draws ghost frames with:
     *        paint() switches to a gray pen and grayscale images. Per view, not static: a
     *        static was shared with the ImageExport worker thread, so an export running while
     *        the UI thread drew onion skins painted frames grey (`static thread_local` crashed
     *        the MinGW 11.2 test build). Set it before the view joins a scene.
     */
    bool onion_render = false;
    /**
     * @brief The "Frozen handles" check box: when false (the default) a frozen stick's endpoint
     *        handles are hidden. App-wide UI state, not saved; read only by SyncHandleVisibility().
     */
    static bool show_frozen_handles;
    /**
     * @brief Shows or hides both endpoint handles from data->frozen and show_frozen_handles.
     *
     * Call it after either input changes. The constructor calls it, so every new view (undo
     * restore, frame load, paste) starts right.
     */
    void SyncHandleVisibility();
    bool highlight = false;         ///< visual emphasis when the owning figure is selected
    bool selected = false;           ///< yellow endpoint markers when this is the current stick
    int rotation_spinbox_buffer = 0;   ///< last value pushed to the rotation spinbox (UI echo suppression)
    int scale_spin_box_buffer = 100;    ///< last value pushed to the scale spinbox (UI echo suppression)
    float scale_buffer = 1;           ///< stick length at drag start, reference for interactive scaling
    float width_buffer = 1;           ///< pen width at drag start, reference for interactive scaling
    float angle_buffer = 0;           ///< usato per disegnare lo stick nei Refresh
    float angle_buffer2 = 0;          ///< usato nella rotazione di tutto lo stickfigure
    QRectF img_rect;                  ///< legacy image placement rect (derived, not serialized)
    QGraphicsEllipseItem* stick_handle[2]; ///< red/green endpoint handles shown on the scene
    StickFigure* my_stick_figure = nullptr; ///< owning figure; needed by IsMaster()

    // ------- POLYGON UI-only state: never serialized, so vertex squares and the -------
    // ------- preview vertex show on the live canvas but not in onion skins, icons -----
    // ------- or exports (those all render from view-less clones) ----------------------
    QSet<int> selected_vertices;      ///< vertices picked with Ctrl(+Shift) on the select tool; drawn orange
    bool poly_preview_active = false; ///< true while the next-vertex preview follows the mouse
    int poly_preview_idx = 0;         ///< insertion position of the preview vertex
    int poly_preview_parent = -1;     ///< MULTILINE: vertex the preview hangs from; -1 = P2
    qint32 poly_preview_cap = StickData::CAP_ROUND; ///< MULTILINE: VertexCap the preview is drawn with
    QPointF poly_preview_point;       ///< preview vertex, normalized stick-local coords

    // ------- VECTOR UI-only state, same rules as the POLYGON state above ---------------
    QSet<QPair<int,int>> selected_vector_nodes; ///< (shape, node) picked with Ctrl or the lasso; drawn orange, handles shown
    int morph_selected = -1; ///< FREEHAND: the selected morph vertex (index into StickData::morph_vertices), -1 none; drawn orange
    int vector_active_shape = -1;     ///< shape being drawn by MyView's vector mode (its handles show), -1 when none
    bool vector_preview_active = false; ///< true while the next segment follows the mouse in vector mode
    QPointF vector_preview_point;     ///< the cursor end of that segment, SCENE coordinates

    /**
     * @brief The VECTOR shape paint() is filling right now, or nullptr: while set, the paint
     *        helpers (AlignBrush(), SingleInstancePath(), FillAndStroke(), StrokeWithBrush())
     *        read its anchoring, tiling and border brush instead of the stick's.
     *
     * The one seam through which every shape reuses the stick's whole fill/stroke machinery.
     */
    const VectorShape *paint_shape = nullptr;

    /// @brief TAPER outline cache for paint(): QPainterPath::simplified() is a boolean operation,
    ///        too slow to repeat on every repaint. Valid while taper_key matches the inputs.
    QPainterPath taper_path;
    /// @brief The inputs taper_path was built from: img_w_scale, img_h_scale, line length,
    ///        hard_bottom, hard_top (bools as 0/1). Empty = nothing cached.
    QVector<double> taper_key;

    /**
     * @brief The TEXT layout LayoutText() builds, reused while every input it reads is unchanged.
     * @param local_rect if not null, receives the layout's bounding rect in the text frame.
     * @return the laid-out paragraph, ready to draw in TextFrame().
     */
    const QTextLayout &CachedTextLayout(QRectF *local_rect);
    std::shared_ptr<QTextLayout> text_layout; ///< CachedTextLayout()'s layout (shared app-wide); null until first needed
    QRectF text_layout_rect;                  ///< its bounding rect in the text frame
    QString text_layout_text;                 ///< key: StickData::text it was laid out from
    QFont text_layout_font;                   ///< key: StickData::text_font
    qint32 text_layout_align = 0;             ///< key: StickData::text_align
    bool text_layout_wrap = false;            ///< key: StickData::text_word_wrap
    double text_layout_width = -1;            ///< key: the line length (the wrap width); -1 = nothing cached
    float text_layout_spacing = 0;            ///< key: StickData::text_line_spacing

    /// @brief MULTILINE outline cache for paint(): the spine and the filled bands, valid while
    ///        multiline_valid and the multiline_* keys below match the inputs.
    QPainterPath multiline_spine;
    QPainterPath multiline_bands;
    bool multiline_valid = false;
    QPolygonF multiline_chain;              ///< key: ScenePolygon(), the preview vertex included
    QList<qint32> multiline_parents;        ///< key: the vertex tree, preview included
    QList<qint32> multiline_caps;           ///< key: the joints, preview included
    QList<float> multiline_widths;          ///< key: StickData::vertex_widths
    QList<float> multiline_curvatures;      ///< key: StickData::vertex_curvatures
    double multiline_pen_width = 0;         ///< key: the width of a vertex with no width of its own
    bool multiline_preview = false;         ///< key: poly_preview_active

    /// @brief One masked VECTOR shape as MaskedShapeImage() composed it, with every input it read.
    struct MaskedShapeCache {
        QImage image;
        QList<VectorShape> shapes;          ///< the whole list: a mask is another shape of it
        QTransform to_device;
        QTransform polygon_xf;              ///< StickData::PolygonTransform()
        QTransform local_frame;             ///< StickLocalFrame(): texture and gradient anchoring
        QRect area;
        qreal dpr = 1;
        QPainter::RenderHints hints;
        bool onion = false;
        QRectF scene_rect;                  ///< AlignBrush() anchors scene-fixed gradients to it
    };
    QHash<int, MaskedShapeCache> masked_cache; ///< per shape index; freed when the view leaves its scene

    /// @brief One masked FREEHAND layer as StickData::FreehandLayerImage() composed it, keyed by
    ///        every input it read: the cacheKey(), origin and inversion of each layer along the mask
    ///        chain. An entry goes when its layer is unmasked, emptied or deleted.
    struct MaskedLayerCache {
        QImage image;
        QList<qint64> key;
    };
    QHash<int, MaskedLayerCache> masked_layer_cache; ///< per layer index; freed when the view leaves its scene

    /**
     * @brief StickData::FreehandLayerImage() for layer @p index, reused while no layer of its mask
     *        chain changed. A layer with no mask is returned as it is, with no copy.
     */
    QImage CachedFreehandLayer(int index);

    /// @brief One layer (or, at index -1, the composite) deformed by the morph rig, keyed by every input
    ///        DeformImage() reads: the source's cacheKey() and origin, the whole rig by value, the stick's binding.
    struct MorphLayerCache {
        QImage image;
        QPoint origin;               ///< where image's top-left sits on the grid
        qint64 source_key = 0;
        QPoint source_origin;
        QList<MorphVertex> rig;
        MorphBinding binding = MorphBinding::Circles;
        MorphSkin skin;              ///< the pose-independent part, reused by every pose of a drag
    };
    QHash<int, MorphLayerCache> morph_cache; ///< per layer index; freed when the view leaves its scene

    /**
     * @brief DeformImage() of @p source (placed at @p origin), reused while neither it nor the rig changed.
     * @param index the layer index the entry is kept under.
     * @param out_origin receives where the result sits on the grid.
     */
    QImage CachedMorphedLayer(int index, const QImage &source, const QPoint &origin, QPoint *out_origin);

    /// @brief True while this stick shows its rest drawing and rig: a morph setup tool (add, edit) is on it.
    bool MorphRestView() const;

    /// @brief True while a morph tool is active on this stick (live canvas, GUI thread): the rig overlay shows.
    bool MorphOverlayShown() const;

    /**
     * @brief Draws the morph rig: 1 px bones, 1 px influence outlines (size, size x weight: circles,
     *        or with the Bones binding a capsule round each bone and a circle round each root) and
     *        the vertex squares, at the rest or posed positions as the view shows them.
     * @param painter the painter, in scene coordinates.
     */
    void PaintMorphOverlay(QPainter *painter);

    /**
     * @brief The active layer of the freehand being painted: MyView's working canvas, cut by the
     *        layer's mask chain when it has one. Only while MyView::draw_target is this stick.
     */
    QImage LiveFreehandLayer(int index);

    /**
     * @brief MaskedShapeImage() for shape @p index over @p area, reused while nothing it reads changed.
     * @param index a valid index into StickData::vector_shapes.
     * @param to_device the painter's combined transform.
     * @param area the device rectangle to compose.
     * @param dpr the device pixel ratio.
     * @param hints the painter's render hints.
     * @return the composed image, drawn 1:1 at @p area's corner.
     */
    QImage CachedMaskedShape(int index, const QTransform &to_device, const QRect &area, qreal dpr,
                             QPainter::RenderHints hints);

    /**
     * @brief What paint() reads that can change without anybody calling update(): the editing
     *        state, the depth, the handle size, the scene rect, and the main paint inputs.
     */
    struct PaintState {
        bool editing = false;
        bool rotated_view = false;  ///< the canvas view is turned (ROTATEVIEW): cached edges differ by a few px
        bool root = false;
        double z = 0;
        int handle = 0;
        QRectF scene_rect;
        QTransform frame;
        QPen pen;
        QBrush brush;
        BrushStroke border;
        QString text;
        QFont font;
        QList<QPointF> points;
        QList<float> widths;
        QList<VectorShape> shapes;
        bool operator==(const PaintState &other) const
        {
            return editing == other.editing && rotated_view == other.rotated_view
                    && root == other.root && z == other.z
                    && handle == other.handle && scene_rect == other.scene_rect
                    && frame == other.frame && pen == other.pen && brush == other.brush
                    && border == other.border && text == other.text && font == other.font
                    && points == other.points && widths == other.widths && shapes == other.shapes;
        }
    };
    /// @brief The current PaintState of this view.
    PaintState CurrentPaintState() const;
    PaintState cached_paint_state; ///< the PaintState the item cache was last synced with

    /**
     * @brief Turns Qt's item cache (DeviceCoordinateCache) on for a heavy stick at rest on the
     *        canvas, off otherwise. Runs on every Refresh() and scene/parent change.
     */
    void SyncCacheMode();

    /**
     * @brief Called by MyView::paintEvent() before painting: purges the item cache of every cached
     *        view whose PaintState changed without an update(), so a cached picture never outlives
     *        what it shows.
     */
    static void CheckCachedViews();
    static QSet<StickGraphicsItem*> cached_views; ///< canvas views that paint through the item cache

    /**
     * @brief The extra scene items that paint this VECTOR stick's shapes (or FREEHAND stick's
     *        layers) having a depth of their own (StickData::vector_depth_enabled), one per
     *        distinct depth offset.
     *
     * Owned by this view and kept in the same scene as it by SyncShapeLayers(), the only code
     * that creates or destroys one. Empty for every other stick.
     */
    QList<VectorShapeLayerItem*> shape_layers;

    /**
     * @brief Brings shape_layers in line with the record: one layer per depth offset in use, each
     *        at its z and in this view's scene. Also applies the stick's own z.
     *
     * Runs whenever the view enters or leaves a scene (itemChange()) and on every Refresh(), so
     * no caller has to remember it.
     */
    void SyncShapeLayers();

    /**
     * @brief The layer that paints @p shape, or nullptr when this view paints it itself: the
     *        shape sits in the stick's own plane, per-shape depth is off, or its layer does not
     *        exist yet (it is then drawn with the stick rather than not at all).
     */
    VectorShapeLayerItem *ShapeLayer(const VectorShape &shape) const;

    /**
     * @brief The layer item that paints whatever has depth offset @p offset, or nullptr when this
     *        view paints it itself (offset 0, per-layer depth off, or no such item yet).
     */
    VectorShapeLayerItem *LayerAtOffset(double offset) const;

    /**
     * @brief Paints the visible FREEHAND layers that belong to @p layer, bottom first, each in its
     *        own rectangle of the grid (FreehandLayer::origin) and cut by its mask when it has one.
     * @param painter the painter, in scene coordinates.
     * @param layer the depth item being painted, or nullptr for the layers this view paints itself.
     */
    void PaintFreehandLayers(QPainter *painter, const VectorShapeLayerItem *layer);

    /**
     * @brief The layer in front of everything else this stick paints, or nullptr when that is
     *        the view itself. Whoever it is paints the editing overlay, so a raised shape cannot
     *        cover its own anchors.
     */
    VectorShapeLayerItem *TopShapeLayer() const;

    /**
     * @brief Paints the visible shapes that belong to @p layer, in layer order, each cut by its
     *        mask (VectorShape::mask) when it has one.
     * @param painter the painter, in scene coordinates.
     * @param layer the layer being painted, or nullptr for the shapes this view paints itself.
     */
    void PaintVectorShapes(QPainter *painter, const VectorShapeLayerItem *layer);

    /**
     * @brief Paints shape @p index of the stick with its own fill and stroke, its mask ignored.
     * @param painter the painter, in scene coordinates.
     * @param index a valid index into StickData::vector_shapes.
     */
    void PaintShape(QPainter *painter, int index);

    /**
     * @brief Shape @p index painted alone into a transparent image, then cut by its mask chain.
     * @param index a valid index into StickData::vector_shapes.
     * @param to_image scene -> image logical coordinates.
     * @param size the image's logical size.
     * @param dpr the device pixel ratio of the target the image will be drawn on.
     * @param hints the target painter's render hints.
     * @param depth how many more masks the chain may follow.
     * @return a premultiplied image of @p size logical pixels at @p dpr.
     */
    QImage MaskedShapeImage(int index, const QTransform &to_image, const QSize &size, qreal dpr,
                            QPainter::RenderHints hints, int depth);

    /**
     * @brief Draws a VECTOR stick's editing overlay: node squares, the handles of the selected
     *        nodes and of the shape being drawn, and the next-segment preview.
     * @param painter the painter, in scene coordinates.
     */
    void PaintVectorOverlay(QPainter *painter);

    /**
     * @brief Recomputes the cached bounding rect.
     * @param mode 1 merges the previous rect (anti-ghosting while dragging), 0 replaces it.
     * @return the new cached rect.
     */
    QRectF UpdateBr(int mode);

    /**
     * @brief Rotates the stick by an absolute angle around its origin (figure rotation).
     * @param angle target angle in degrees, relative to angle_buffer2.
     */
    void Rotate(float angle);

    /**
     * @brief Scales length (and proportionally the pen width) around the origin.
     * @param scale_factor multiplier relative to scale_buffer/width_buffer.
     */
    void Scale(float scale_factor);

    /**
     * @brief Distance metric used to pick the stick closest to a click.
     * @param p point to test.
     * @param l candidate stick segment.
     * @return distance between p and l's free end (P2).
     */
    float MeasureDistanceFromLine(QPointF p, QLineF l);
protected:
    /**
     * @brief Keeps shape_layers in the scene this view is in (they are separate scene items).
     */
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override;
private:
    //-------- methods----------//

    /**
     * @brief Caches the segment's current angle into angle_buffer.
     */
    void  CalcAngle();

    /**
     * @brief MULTILINE: re-anchors the local frame on new endpoints while keeping the
     *        interior vertices fixed in the scene (recomputes my_line, img_angle and
     *        re-normalizes polygon_points).
     */
    void RebuildMultilineFrame(const QPointF &new_p1, const QPointF &new_p2);

    /**
     * @brief MULTILINE: writes a whole virtual vertex list (scene coordinates) back —
     *        first/last become my_line's P1/P2, the rest the normalized interior.
     */
    void SetMultilineVertices(const QPolygonF &scene_verts);

    /**
     * @brief Draws the red/orange vertex preview squares over `verts` (shared by the
     *        POLYGON and MULTILINE paint branches).
     */
    void PaintVertexSquares(QPainter *painter, const QPolygonF &verts);

    /**
     * @brief Builds the raw bounding rect from the segment and shape/image extents.
     * @return rect before pen/handle padding is applied.
     */
    QRectF ConstructBr();
    /// @brief ConstructBr() of an image, shape or LINE before the Stick Transform moves it.
    QRectF UntransformedBr();
};

/**
 * @brief Paints the shapes of one VECTOR stick (or the layers of one FREEHAND stick) that share
 *        one depth other than the stick's own.
 *
 * A QGraphicsItem has a single z, so a shape that must show in front of (or behind) ANOTHER stick
 * cannot be painted by its own stick's item: it gets this helper, a top-level item at
 * StickData::z + depth_offset that paints through its owner (StickGraphicsItem::PaintVectorShapes()).
 * It holds no data of its own and takes no mouse input. Created, kept in the owner's scene and
 * destroyed only by StickGraphicsItem::SyncShapeLayers(); since it follows its owner into every
 * scene, icons, onion skins and exports get it without knowing it exists.
 */
class VectorShapeLayerItem : public QGraphicsItem
{
public:
    /**
     * @param owner_view the stick view whose shapes this paints; it owns this item.
     * @param offset the VectorShape::depth_offset of the shapes this paints.
     */
    VectorShapeLayerItem(StickGraphicsItem *owner_view, double offset);

    /// @brief Unregisters from the owner: a scene being cleared may destroy this before it.
    ~VectorShapeLayerItem();

    /// @return the owner's bounding rect: the shapes are inside it by construction.
    QRectF boundingRect() const override;

    /// @brief Paints the owner's shapes at this layer's depth (and the edit overlay when topmost).
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

    /// @brief To be called right before the owner's bounding rect changes (prepareGeometryChange() is protected).
    void OwnerGeometryChanging() { prepareGeometryChange(); }

    StickGraphicsItem *owner = nullptr; ///< non-owning; set to nullptr by the owner before it deletes this
    double depth_offset = 0;            ///< the VectorShape/FreehandLayer depth_offset this layer paints
};

/**
 * @brief The QGraphicsEffect that paints a layer's LayerOptions.
 *
 * Qt renders the effect's item and all its children (a LayerGroupItem holding one figure's stick
 * views) off-screen and hands the pixels to draw(), which runs them through ApplyLayerEffects().
 * See docs/ARCH_LAYER_OPTIONS.md.
 */
class LayerEffect : public QGraphicsEffect
{
public:
    /**
     * @brief Replaces the options, repainting and re-padding only when they differ.
     * @param new_options the layer's options.
     */
    void SetOptions(const LayerOptions &new_options);

    LayerOptions options; ///< what draw() paints; written only through SetOptions()
    bool live = false;    ///< on the canvas (set by StickFigure::SyncLayerGroup()): obeys MyView's "Fast move" pause and exposed region; false in a render scene
protected:
    /// @return @p rect padded by LayerOptions::Reach(), the room the shadows and glows need.
    QRectF boundingRectFor(const QRectF &rect) const override;
    /// @brief Renders the visible part of the layer, paints it through ApplyLayerEffects() in
    ///        device pixels, and reuses the last result while the source pixels, the transform
    ///        and the options are unchanged.
    void draw(QPainter *painter) override;
private:
    bool retried = false;           ///< a partial repaint already asked for a full one (draw())
    QTransform cached_world;        ///< transform cached_image was built with
    LayerOptions cached_options;    ///< options cached_image was built with
    QImage cached_image;            ///< last ApplyLayerEffects() result; null until the first draw()
    QImage cached_source_image;     ///< the source pixels cached_image was built from (compared on every full repaint)
};

/**
 * @brief Invisible container of one figure's stick views (and their shape layers) while the
 *        figure has active LayerOptions, so a LayerEffect can composite them as one layer.
 *
 * Paints nothing, has an empty shape and takes no mouse input, so picking still reaches the
 * stick views. Its z is the highest z of its sticks: the whole layer renders as one block there.
 * Live, StickFigure::SyncLayerGroup() is the only code that creates, fills or destroys one;
 * ImageExport::RenderFrame() builds its own in the render scene.
 */
class LayerGroupItem : public QGraphicsItem
{
public:
    /// @brief Creates the group with its own LayerEffect.
    LayerGroupItem();

    /// @return the children's bounding rect: the area the effect source covers.
    QRectF boundingRect() const override;
    /// @return an empty path, so scene picking never returns the group.
    QPainterPath shape() const override;
    /// @brief Paints nothing; refreshes the z (UpdateZ()) like StickGraphicsItem::paint() does.
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

    /**
     * @brief Sets the group's z to the highest z among its stick views' records.
     */
    void UpdateZ();

    LayerEffect *effect = nullptr; ///< owned by the item through setGraphicsEffect()
};

/**
 * @brief Removes every item except the canvas frame (my_rect) from a scene.
 * @param scene_to_clear scene to empty without deleting the items.
 */
void SceneRemover(QGraphicsScene *scene_to_clear);

/**
 * @brief Computes where an IMAGE stick's picture sits relative to its segment.
 * @param l stick segment.
 * @param s source image size.
 * @return placement rect centered on the segment origin.
 */
QRectF CalcImgRect(QLineF l,QSizeF s);

/**
 * @brief Centerline through @p verts with per-vertex quadratic corner smoothing (a POLYGON's outline).
 * @param verts the vertices, in the space the path is wanted in (scene for paint()).
 * @param curvatures per-vertex curvature 0..1, index i belongs to verts[i]; missing entries read as 0.
 * @param closed true for a closed polygon, false for an open chain.
 * @return the path; fewer than 3 vertices give a plain segment (or a lone point).
 */
QPainterPath CurvedPath(const QPolygonF &verts, const QList<float> &curvatures, bool closed);

/**
 * @brief The outlines of a TEXT stick's glyphs, laid out and placed exactly as paint() draws them.
 * @param d the TEXT stick.
 * @return one path per glyph, in SCENE coordinates; empty for an empty text.
 */
QList<QPainterPath> TextGlyphOutlines(const StickData *d);
#endif // STICK_H
