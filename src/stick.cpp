#include "stick.h"
#include <QGraphicsItem>
#include <QPainterPath>
#include <QTextLayout>
#include <QGlyphRun>
#include <QRawFont>
#include <QVector>
#include <QCache>
#include <QCoreApplication>
#include <QMutex>
#include <QThread>
#include <QListWidget>
#include <QTimer>
#include <QtMath>
#include <StickFigure.h>
#include <myview.h> // MyView::QueueLayerSync()
bool StickGraphicsItem::show_frozen_handles = false;
// `offscreen_render` era write-only da quando il marcatore IK si dipinge in
// MyView::drawForeground() (mai nelle render scene): rimosso
extern QGraphicsRectItem* my_rect;
extern int handle_size;
extern MyView *V;
// nota flag sweep: qui c'erano anche `extern QPixmap * image_draw_buffer` (mai usato in
// questo file, e per giunta dichiarato QPixmap* mentre la definizione reale è QImage* —
// una violazione ODR pronta a esplodere), `extern bool render_flag` e `extern bool
// play_back` (mai letti in questo file): rimossi.
/**
 * @details Since Phase 2c: wraps an existing StickData (non-owning) and wires the
 * back-pointer (`stick_data->view = this`) so tree-walk code holding a `StickData*`
 * can reach this view without a separate lookup table. Endpoint handles are created
 * here but attached to the scene by the caller (FramePresenter::AttachView() or the
 * drawing/paste/library code it's called from).
 */
StickGraphicsItem::StickGraphicsItem(StickData *stick_data)
{
    this->setFlag(QGraphicsItem::ItemIsSelectable,true);
    data = stick_data;
    data->view = this;
    highlight = true;
    stick_handle[0] = new QGraphicsEllipseItem();
    stick_handle[1] = new QGraphicsEllipseItem();
    stick_handle[0]->setZValue(100);stick_handle[1]->setZValue(100);
    stick_handle[0]->setBrush(QBrush(Qt::red));
    stick_handle[1]->setBrush(QBrush(Qt::red));
    SyncHandleVisibility();
    br = UpdateBr(0);
}

/**
 * @details A hidden handle is skipped by MyView::drawForeground()'s selection redraw too (it
 * checks isVisible()), so this is the only switch. Picking does not use the handles: a frozen
 * stick stays selectable with its handles hidden.
 */
void StickGraphicsItem::SyncHandleVisibility()
{
    const bool show = !data->frozen || show_frozen_handles;
    stick_handle[0]->setVisible(show);
    stick_handle[1]->setVisible(show);
}
/**
 * @details Frees only what this object owns: the endpoint handles. `data` is
 * non-owning (never deleted here) — whoever owns the StickData's container frees it
 * separately. Clears the back-pointer so a stray `data->view` can't outlive this
 * object; a destroy-before-detach bug becomes a null dereference instead of a
 * use-after-free, easier to notice.
 */
StickGraphicsItem::~StickGraphicsItem(){
    // the shape layers are this view's: cut their way back first, so their destructor does not
    // edit the list being walked
    for(VectorShapeLayerItem *layer : shape_layers){
        layer->owner = nullptr;
        delete layer;
    }
    if(cacheMode() != NoCache)
        cached_views.remove(this);
    if(data && data->view == this)
        data->view = nullptr;
    delete stick_handle[0] ;
    delete stick_handle[1] ;
}
/// @details Centerline with per-vertex quadratic corner smoothing: a vertex with
/// curvature c trades its sharp angle for a quadratic curve entering/leaving at
/// c·½·(shorter adjacent edge). Shared by the POLYGON (closed) render and usable for
/// open chains; curvature index i belongs to verts[i], missing entries read as 0. ConvertStick()
/// reads it too, so a POLYGON turned VECTOR keeps exactly the outline it had.
QPainterPath CurvedPath(const QPolygonF &verts, const QList<float> &curvatures, bool closed)
{
    QPainterPath path;
    int n = verts.size();
    if(n == 0) return path;
    if(n < 3){
        path.moveTo(verts[0]);
        if(n == 2) path.lineTo(verts[1]);
        return path;
    }
    auto corner = [&](int i, QPointF &a, QPointF &b) -> bool {
        QPointF prev = verts[(i-1+n)%n], next = verts[(i+1)%n];
        QLineF in(prev, verts[i]), out(verts[i], next);
        float c = qBound(0.0f, curvatures.value(i, 0.0f), 1.0f);
        float r = c * 0.5f * qMin(in.length(), out.length());
        if(c <= 0.001f || r < 0.5f){ a = verts[i]; b = verts[i]; return false; }
        a = in.pointAt(1.0 - r/in.length());
        b = out.pointAt(r/out.length());
        return true;
    };
    QPointF a, b;
    if(closed){
        bool rounded = corner(0, a, b);
        path.moveTo(rounded ? b : verts[0]); // parti DOPO l'eventuale smusso del vertice 0
        for(int i = 1; i < n; i++){
            rounded = corner(i, a, b);
            path.lineTo(a);
            if(rounded) path.quadTo(verts[i], b);
        }
        rounded = corner(0, a, b);
        path.lineTo(a);
        if(rounded) path.quadTo(verts[0], b);
        path.closeSubpath();
    }
    else{
        path.moveTo(verts[0]);
        for(int i = 1; i < n-1; i++){
            bool rounded = corner(i, a, b);
            path.lineTo(a);
            if(rounded) path.quadTo(verts[i], b);
        }
        path.lineTo(verts[n-1]);
    }
    return path;
}

/// @details Local frame of a TEXT stick: the stick's ShapeFrame() (origin on p1, Stick Transform
/// included), with the x axis turned ALONG the stick (hence the +90: img_angle == 0 means the
/// stick points down the scene's +y, see StickFigure.cpp's -atan2(dx,dy) convention), then the
/// internal h/v offset, then the vertical stretch (the one text property QFont has no
/// equivalent for — the horizontal one is QFont::setStretch()). Scaling last keeps the offset
/// itself unstretched. Shared by paint() and ConstructBr() so the drawn text and its bounding
/// rect can't drift apart.
static QTransform TextFrame(const StickData *d)
{
    QTransform t = d->ShapeFrame();
    t.rotate(d->img_angle_offset + 90);
    t.translate(d->img_offset.x(), d->img_offset.y());
    t.scale(1.0, qMax(1, d->text_v_stretch) / 100.0);
    return t;
}
/// @details Lays the paragraph out in that local frame, wrapping at the stick's length
/// (so the text block follows the stick's scale for free) and spacing the lines by
/// text_line_spacing. QTextLayout only breaks on QChar::LineSeparator, so the '\n' the
/// user types are translated here.
/// @return the block's bounding rect in local coordinates.
///
/// ponytail: the WRAP WIDTH follows the stick's length, the FONT SIZE doesn't — scaling a
/// figure re-flows the paragraph instead of growing the glyphs. Make the point size a
/// multiple of my_line.length() if type that scales with the figure is ever wanted.
static QRectF LayoutText(const StickData *d, QTextLayout &layout)
{
    QString paragraph = d->text;
    paragraph.replace('\n', QChar::LineSeparator);
    QTextOption option(Qt::Alignment(d->text_align));
    option.setWrapMode(d->text_word_wrap ? QTextOption::WrapAtWordBoundaryOrAnywhere
                                         : QTextOption::NoWrap);
    layout.setText(paragraph);
    layout.setFont(d->text_font);
    layout.setTextOption(option);
    qreal width = qMax(1.0, d->my_line.length());
    qreal spacing = qMax(0.1f, d->text_line_spacing);
    qreal y = 0;
    layout.beginLayout();
    forever {
        QTextLine line = layout.createLine();
        if(!line.isValid())
            break;
        line.setLineWidth(width);
        line.setPosition(QPointF(0, y));
        y += line.height() * spacing;
    }
    layout.endLayout();
    return layout.boundingRect();
}

/// @details Same LayoutText() and TextFrame() as paint(), so the outlines sit where the text was
/// drawn. Used by MyView::ConvertStick() (TEXT -> VECTOR).
///
/// Algorithm: the paragraph is laid out with LayoutText() (wrapping, alignment and line spacing as
/// on screen), then QTextLayout::glyphRuns() is walked. A run is a stretch of glyphs in one font;
/// for each glyph the outline comes from QRawFont::pathForGlyph() (unhinted, in the run's font at
/// its pixel size). It is translated to the glyph's position in the layout and mapped through
/// TextFrame() (the stick's frame, its offset and the vertical stretch) into scene coordinates.
/// There is one path per glyph, so the conversion gives one layer per letter. Glyphs with an empty
/// outline (spaces) are skipped, and empty text returns an empty list.
///
/// ponytail: glyphs only; a font's underline/strike-out is not in the glyph runs and is dropped.
QList<QPainterPath> TextGlyphOutlines(const StickData *d)
{
    QList<QPainterPath> glyphs;
    if(d->text.isEmpty())
        return glyphs;
    QTextLayout layout;
    LayoutText(d, layout); // the return value (bounding rect) is not needed, only the laid-out glyphs
    const QTransform to_scene = TextFrame(d); // layout (local) space -> scene
    for(const QGlyphRun &run : layout.glyphRuns()){
        const QRawFont font = run.rawFont();
        const auto indexes = run.glyphIndexes();
        const auto positions = run.positions();
        for(int i = 0; i < indexes.size(); i++){
            // outline at the origin; positions[i] is where the layout put this glyph
            const QPainterPath glyph = font.pathForGlyph(indexes[i]);
            if(!glyph.isEmpty())
                glyphs << to_scene.map(glyph.translated(positions[i]));
        }
    }
    return glyphs;
}

/// @details True for every type whose paint() branch enters the stick's translated+rotated
/// frame before filling; false for the three that draw straight in scene coordinates. Shared
/// by AlignBrush() and TextureToScene() so the two can never disagree about it.
static bool PainterIsLocalFor(const StickData *d)
{
    return !(d->stick_type == StickData::LINE
          || d->stick_type == StickData::POLYGON
          || d->stick_type == StickData::MULTILINE
          || d->stick_type == StickData::VECTOR);
}

/// @details The stick's own frame, exactly as the type branches of paint() install it on the
/// painter (StickData::ShapeFrame(), or TextFrame() for a text stick), so the two matrices are
/// the same by construction rather than by a coincidence a later edit could break. This is the
/// frame anything living in LOGICAL coordinates needs — a texture, and a LogicalMode gradient.
/// It includes the Stick Transform, so a paint that follows the stick follows that too.
static QTransform StickLocalFrame(const StickData *d)
{
    if(d->stick_type == StickData::TEXT)
        return TextFrame(d);
    return d->ShapeFrame();
}

/// @details The rotation of the frame above, on its own — the one number both ObjectGradientTurn()
/// and StickGraphicsItem::BrushFrameAngle() need, kept here so the TEXT case (whose frame is
/// TextFrame()'s, not a plain img_angle) cannot drift between them.
///
/// ponytail: the frame may also SCALE or MIRROR (text_v_stretch, the Stick Transforms' scale and
/// flips), which one angle cannot express. Only the arrow handle reads it, so on such a stick the
/// texture arrow is measured against the plain turned stick; the route, if it matters, is to
/// decompose StickLocalFrame() instead of rebuilding its angle.
static qreal StickFrameAngle(const StickData *d)
{
    // read off the frame itself — the local, global and inherited rotations are all in it, and a
    // LINE's angle doesn't come from img_angle: its first row is where the frame sends local +x
    const QTransform frame = StickLocalFrame(d);
    return qAtan2(frame.m12(), frame.m11()) * 180.0 / M_PI;
}

/// @details The rotation an ObjectMode gradient needs to TURN WITH the stick, and nothing more.
/// It is already anchored to the shape's bounding box, so it has the position and is missing
/// only the orientation. The pivot is the CENTRE of the box, (0.5, 0.5), because the transform
/// of an ObjectMode gradient acts in the box's own 0..1 space whose origin is its top-left
/// CORNER: rotating there swings the gradient axis out of the shape (at -90° entirely out, and
/// the fill renders as one flat colour). Both facts measured, not reasoned about.
///
/// ponytail: the bounding box stays axis-aligned, so rotating the stick stretches the gradient
/// a little as well as turning it. If it ever matters, the route is the same one
/// SceneAnchoredGradient() takes below — a LogicalMode gradient, built from the stick's own
/// endpoints instead of from the scene rect.
static QTransform ObjectGradientTurn(const StickData *d)
{
    QTransform turn;
    turn.translate(0.5, 0.5);
    turn.rotate(StickFrameAngle(d));
    turn.translate(-0.5, -0.5);
    return turn;
}

/// @details Re-expresses an ObjectMode gradient as a LogicalMode one anchored to a fixed
/// rectangle of the SCENE, which is the only way to stop it following the stick: ObjectMode is
/// *defined* relative to the painted shape's bounding box, so no brush transform can detach it —
/// the box moves with the stick and the gradient goes along, however the transform is composed.
/// Compensating the rotation (ObjectGradientTurn()) fixes the gradient's DIRECTION and nothing
/// else, which is why an unanchored gradient still visibly travelled with the stick.
///
/// The gradient's numbers are left exactly as they were and it is the transform that maps their
/// 0..1 space onto @p box, so the result is the same gradient it always was — non-uniform radial
/// stretch included — merely pinned somewhere else.
/// @param source the ObjectMode gradient brush.
/// @param box the scene rectangle the 0..1 coordinates now span (the canvas).
/// @param cancel_frame transform that undoes the painter's own frame, so scene coordinates come
///        out where they should: the inverse of the stick's local frame for the types that paint
///        inside it, the identity for the types already painting in scene coordinates.
static QBrush SceneAnchoredGradient(const QBrush &source, const QRectF &box,
                                    const QTransform &cancel_frame)
{
    QGradient pinned = *source.gradient();
    pinned.setCoordinateMode(QGradient::LogicalMode);
    QTransform unit_to_scene;
    unit_to_scene.translate(box.left(), box.top());
    unit_to_scene.scale(box.width() > 0 ? box.width() : 1.0,
                        box.height() > 0 ? box.height() : 1.0);
    QBrush out(pinned);
    out.setTransform(source.transform() * unit_to_scene * cancel_frame);
    return out;
}

/// @details The three paint settings a VECTOR shape carries for itself: while paint() fills a
/// shape, paint_shape points at it and these answer for it; otherwise they are the stick's.
bool StickGraphicsItem::PaintFollowsStick() const
{
    return paint_shape != nullptr ? paint_shape->brush_follows_stick : data->brush_follows_stick;
}

bool StickGraphicsItem::PaintTiled() const
{
    return paint_shape != nullptr ? paint_shape->texture_tiled : data->texture_tiled;
}

const BrushStroke &StickGraphicsItem::PaintStrokeBrush() const
{
    return paint_shape != nullptr ? paint_shape->stroke_brush : data->stroke_brush;
}

/**
 * @details See the header for why this exists at all and for the texture-vs-gradient split.
 */
QBrush StickGraphicsItem::AlignBrush(const QBrush &source) const
{
    // una tinta unita (o il vuoto) non ha una geometria da ancorare
    if(source.style() == Qt::SolidPattern || source.style() == Qt::NoBrush)
        return source;
    const bool painter_is_local = PainterIsLocalFor(data);
    const QGradient *gradient = source.gradient();

    if(gradient != nullptr && gradient->coordinateMode() == QGradient::ObjectMode
            && !PaintFollowsStick()){
        // un ObjectMode non si sgancia dalla forma ritoccandone il transform: È definito
        // rispetto al bounding box della forma. Va riespresso, e ancorato alla scena.
        // Un item senza scena non viene mai dipinto, quindi lì il rettangolo è indifferente.
        const QRectF box = scene() != nullptr ? scene()->sceneRect() : QRectF(0, 0, 1, 1);
        return SceneAnchoredGradient(source, box,
                                     painter_is_local ? StickLocalFrame(data).inverted()
                                                      : QTransform());
    }
    if(PaintFollowsStick() == painter_is_local)
        return source; // il brush è già nel frame che serve: niente da fare

    const QTransform local = (gradient != nullptr
                              && gradient->coordinateMode() == QGradient::ObjectMode)
                           ? ObjectGradientTurn(data) : StickLocalFrame(data);
    QBrush aligned(source);
    // il transform del brush si applica PRIMA di quello del painter, quindi comporre a
    // destra con il frame locale (o con la sua inversa) è ciò che aggiunge o annulla la
    // rotazione/traslazione dello stick
    aligned.setTransform(painter_is_local ? source.transform() * local.inverted()
                                          : source.transform() * local);
    return aligned;
}

/// @details Composes the two halves of the answer: the brush's own transform (the user's
/// scale/angle/offset) and the part of the stick's frame the brush ends up painting in. The
/// second half is the stick frame exactly when the texture is anchored to the stick — for a
/// scene-anchored one, AlignBrush() has already cancelled it out, so scene coordinates ARE the
/// brush's frame. Gradients are excluded: their transform is in a normalized box, not in tile
/// pixels, so there is no tile rectangle to map.
QTransform StickGraphicsItem::TextureToScene(const QBrush &source) const
{
    if(source.style() != Qt::TexturePattern)
        return QTransform();
    if(!PaintFollowsStick())
        return source.transform();
    return source.transform() * StickLocalFrame(data);
}

/// @details See the header. Zero for a scene-anchored paint is not a special case so much as the
/// same statement: AlignBrush() cancels the stick's frame out of a scene-anchored texture, and
/// rebuilds a scene-anchored gradient against the (unrotated) scene rect, so in both the brush's
/// placement is already read in scene axes.
qreal StickGraphicsItem::BrushFrameAngle(const StickData *data, bool follows_stick)
{
    return follows_stick ? StickFrameAngle(data) : 0.0;
}

/// @details TextureToScene() is the brush transform times the stick's frame when the paint follows
/// the stick, and the brush transform alone when it doesn't: moving the frame in or out of the
/// brush transform keeps that product. A repeating texture then takes the tile nearest the origin,
/// which looks the same and keeps the offset small: the arrow handle stands that far from the stick.
/// Gradients are left alone: their box itself changes (shape or canvas), so nothing can keep them.
void StickGraphicsItem::SetPaintFollows(const StickData *data, const StickData::PaintRef &paint, bool follows)
{
    if(*paint.brush_follows_stick == follows)
        return;
    *paint.brush_follows_stick = follows;
    const QTransform frame = StickLocalFrame(data);
    const QTransform change = follows ? frame.inverted() : frame;
    auto keep_place = [&change](QBrush brush, bool tiled){
        if(brush.style() != Qt::TexturePattern || brush.textureImage().isNull())
            return brush;
        QTransform xf = brush.transform() * change;
        if(tiled){
            const QSize tile = brush.textureImage().size();
            const QPointF origin = xf.inverted().map(QPointF(0, 0)); // in tile pixels
            xf = QTransform::fromTranslate(tile.width() * qRound(origin.x() / tile.width()),
                                           tile.height() * qRound(origin.y() / tile.height())) * xf;
        }
        brush.setTransform(xf);
        return brush;
    };
    *paint.brush = keep_place(*paint.brush, *paint.texture_tiled);
    paint.pen->setBrush(keep_place(paint.pen->brush(), true)); // a stroke always repeats
}

/// @details The tile's own rectangle mapped to the scene, which is precisely the one instance the
/// user's offset/angle/scale places.
QPainterPath StickGraphicsItem::SingleInstancePath(const QBrush &source) const
{
    QPainterPath instance;
    if(PaintTiled() || source.style() != Qt::TexturePattern)
        return instance;
    const QImage tile = source.textureImage();
    if(tile.isNull())
        return instance;
    instance.addPolygon(TextureToScene(source).map(QRectF(QPointF(0, 0), tile.size())));
    instance.closeSubpath();
    return instance;
}

/// @details See the header for why a texture brush's own colour is where the opacity lives.
qreal StickGraphicsItem::FillOpacity(const QBrush &source)
{
    if(source.style() != Qt::TexturePattern)
        return 1.0;
    return qBound(0.0, source.color().alphaF(), 1.0);
}

/// @brief The pen as painted: a zero width means "no border".
/// @details Qt draws a width-0 pen as a 1 px cosmetic line, so a border thickness of 0 would still
/// show a hairline. Only the style changes: colour and brush stay, since TEXT and MULTILINE read
/// them from the painter's pen.
static QPen PaintedPen(QPen pen)
{
    if(pen.widthF() <= 0)
        pen.setStyle(Qt::NoPen);
    return pen;
}

/// @details See the header. The frame is installed here rather than by each type branch, from the
/// same PainterIsLocalFor()/StickLocalFrame() pair AlignBrush() reads, so the shape and the paint
/// it is filled with can never end up in two different frames.
void StickGraphicsItem::FillAndStroke(QPainter *painter, const QBrush &fill,
                                      const QPainterPath &shape) const
{
    const bool local = PainterIsLocalFor(data);
    auto draw = [&]{
        if(!local){
            painter->drawPath(shape);
            return;
        }
        painter->save();
        painter->setTransform(StickLocalFrame(data), true);
        painter->drawPath(shape);
        painter->restore();
    };
    painter->setBrush(AlignBrush(fill));
    const QPainterPath instance = SingleInstancePath(fill);
    const qreal opacity = FillOpacity(fill);
    // un contorno a pennello non è tracciato dalla penna: il riempimento va comunque disegnato
    // senza penna, e il profilo timbrato dopo
    const bool brush_border = !PaintStrokeBrush().stamp.isNull() && data->StrokesAPath();
    if(instance.isEmpty() && opacity >= 1.0 && !brush_border){
        draw();                  // il caso normale: un solo passaggio, come è sempre stato
        return;
    }
    const QPen outline = painter->pen();
    painter->save();
    if(!instance.isEmpty())
        painter->setClipPath(instance, Qt::IntersectClip);
    painter->setOpacity(opacity);
    painter->setPen(Qt::NoPen);
    draw();                      // 1) il riempimento, ritagliato e/o sbiadito
    painter->restore();          // via clip, opacità e penna: torna com'era
    painter->setBrush(Qt::NoBrush);
    painter->setPen(outline);
    if(StrokeWithBrush(painter, shape))
        return;
    draw();                      // 2) il contorno, che nulla di tutto ciò deve toccare
}

/// @details The one place a border decides between the pen and the brush tip, so the branches of
/// paint() that have no fill can share it. The path is lifted into scene coordinates before being
/// walked because a dab is an IMAGE: painted inside the stick's rotated frame it would come out
/// turned with the stick and stretched by any scale in the frame, which is not what a brush tip's
/// own angle and size mean.
///
/// An ONION RENDER goes through here too, in flat grey — exactly the treatment paint() gives the
/// pen. Letting the pen draw the ghost instead (which is what excluding onion_render did) put a
/// solid grey outline on every ghost frame of a stick whose real border is stamped, i.e. a solid
/// border showing BEHIND the brush on the canvas.
bool StickGraphicsItem::StrokeWithBrush(QPainter *painter, const QPainterPath &shape) const
{
    if(PaintStrokeBrush().stamp.isNull() || !data->StrokesAPath())
        return false;
    const QPen &pen = paint_shape != nullptr ? paint_shape->pen : data->pen;
    if(pen.style() == Qt::NoPen || pen.widthF() <= 0)
        return true; // nessun contorno richiesto: nulla da timbrare, ma nemmeno da tracciare
    BrushStroke brush = StrokeBrushFor(PaintStrokeBrush(), pen);
    if(onion_render)
        brush.color = Qt::gray;
    StampAlongPath(painter, PainterIsLocalFor(data) ? StickLocalFrame(data).map(shape) : shape,
                   brush);
    return true;
}

/// The onion ghost's grey: one in-place pass on premultiplied pixels, alpha kept (see OnionGreyImg()).
static QImage GreyKeepingAlpha(const QImage &image)
{
    QImage grey = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for(int y = 0; y < grey.height(); y++){
        QRgb *line = reinterpret_cast<QRgb*>(grey.scanLine(y));
        for(int x = 0; x < grey.width(); x++){
            const int g = qGray(line[x]);
            line[x] = qRgba(g, g, g, qAlpha(line[x]));
        }
    }
    return grey;
}

/// One editing-overlay square (polygon/multiline vertices, vector anchors, morph vertices): half a
/// handle wide, in scene units, no outline.
static void PaintAnchorSquare(QPainter *painter, const QPointF &at, const QColor &colour)
{
    const float s = handle_size * 0.5f;
    painter->setPen(Qt::NoPen);
    painter->setBrush(colour);
    painter->drawRect(QRectF(at.x() - s/2, at.y() - s/2, s, s));
}

/// Drops the entries of a per-index image cache (masked_cache, masked_layer_cache, morph_cache) whose index is
/// @p count or more: their shape or layer was deleted, and nothing else would ever free them while
/// the view stays in its scene.
template <typename Cache>
static void DropCacheEntriesFrom(Cache &cache, int count)
{
    if(cache.isEmpty())
        return;
    for(auto it = cache.begin(); it != cache.end();){
        if(it.key() >= count)
            it = cache.erase(it);
        else
            ++it;
    }
}

/// @details One shape at a time, in list order (the last on top). Shared by paint() (layer ==
/// nullptr) and VectorShapeLayerItem::paint(), so a shape looks the same whichever item draws it.
/// A masked shape needs pixels to cut, so it is composed offscreen (MaskedShapeImage()) at the
/// painter's own device resolution, over the part of the device this stick can paint, and the
/// result is drawn back 1:1. ponytail: one or more viewport-sized images per masked shape on every
/// paint; cache them on the view if a crowded frame drags.
void StickGraphicsItem::PaintVectorShapes(QPainter *painter, const VectorShapeLayerItem *layer)
{
    DropCacheEntriesFrom(masked_cache, data->vector_shapes.size());
    for(int i = 0; i < data->vector_shapes.size(); i++){
        const VectorShape &shape = data->vector_shapes[i];
        if(!shape.visible || shape.nodes.size() < 2 || ShapeLayer(shape) != layer)
            continue;
        if(shape.mask < 0){
            masked_cache.remove(i); // no longer masked: its composed image is not needed any more
            PaintShape(painter, i);
            continue;
        }
        const QTransform to_device = painter->combinedTransform();
        const QRect area = to_device.mapRect(boundingRect()).toAlignedRect() & painter->viewport();
        if(area.isEmpty())
            continue;
        const QImage composed = CachedMaskedShape(i, to_device, area, painter->device()->devicePixelRatio(),
                                                  painter->renderHints());
        painter->save();
        painter->resetTransform(); // device coordinates; the clip is kept, it lives there
        painter->drawImage(area.topLeft(), composed);
        painter->restore();
    }
}

/// @details paint_shape makes AlignBrush()/FillAndStroke()/StrokeWithBrush() answer for the shape.
void StickGraphicsItem::PaintShape(QPainter *painter, int index)
{
    const VectorShape &shape = data->vector_shapes[index];
    paint_shape = &shape;
    QPen shape_pen(shape.pen);
    if(onion_render)
        shape_pen.setColor(Qt::gray); // like the stick's own pen: flat grey
    else
        shape_pen.setBrush(AlignBrush(shape.pen.brush()));
    painter->setPen(PaintedPen(shape_pen));
    FillAndStroke(painter, shape.brush, VectorPath(shape, data->PolygonTransform()));
    paint_shape = nullptr;
}

/// @details The mask's image is cut by ITS mask before it cuts this one, which is how masks
/// compound. DestinationOut scales this shape's alpha by (1 - mask alpha), DestinationIn
/// (inverted) by the mask alpha, pixel by pixel. A hidden mask is painted here all the same: it
/// is hidden, not switched off. @p depth bounds the recursion even over a loop no edit can make.
QImage StickGraphicsItem::MaskedShapeImage(int index, const QTransform &to_image, const QSize &size,
                                           qreal dpr, QPainter::RenderHints hints, int depth)
{
    QImage image(size * dpr, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.setRenderHints(hints);
        p.setTransform(to_image);
        PaintShape(&p, index);
    }
    const VectorShape &shape = data->vector_shapes[index];
    if(shape.mask >= 0 && shape.mask < data->vector_shapes.size() && depth > 0)
        CutByMask(image, MaskedShapeImage(shape.mask, to_image, size, dpr, hints, depth - 1), shape.mask_inverted);
    return image;
}

/// @details Matched on the stored offset itself, never on a computed depth: the two sides of the
/// comparison are then the same number by construction, whatever happens to the stick's z.
VectorShapeLayerItem *StickGraphicsItem::ShapeLayer(const VectorShape &shape) const
{
    return LayerAtOffset(shape.depth_offset);
}

/// @details Matched on the stored offset itself, as ShapeLayer() explains.
VectorShapeLayerItem *StickGraphicsItem::LayerAtOffset(double offset) const
{
    if(!data->vector_depth_enabled || offset == 0)
        return nullptr;
    for(VectorShapeLayerItem *layer : shape_layers)
        if(layer->depth_offset == offset)
            return layer;
    return nullptr;
}

/// @details The chain of the image branch of paint(): the grid is scaled to the painted size
/// (CalcImgSize()) and centred, then placed by img_offset, img_angle_offset and the stick's frame
/// (spine + Stick Transform). One source for the layers, the morph skin, its overlay and the tools.
QTransform StickGraphicsItem::FreehandGridToScene() const
{
    const QSizeF size = CalcImgSize();
    const QSize grid = data->FreehandGrid();
    if(size.isEmpty() || grid.isEmpty())
        return QTransform();
    return QTransform::fromScale(size.width() / grid.width(), size.height() / grid.height())
            * QTransform::fromTranslate(-size.width() / 2, -size.height() / 2)
            * QTransform::fromTranslate(data->img_offset.x(), data->img_offset.y())
            * QTransform().rotate(data->img_angle_offset)
            * StickLocalFrame(data);
}

/// @details Each layer is drawn in its own rectangle of the grid (origin + size) through
/// FreehandGridToScene(). A posed morph rig draws every layer through the skin (masks composed
/// first), except while the stick is being painted (draw mode paints the rest drawing) or shows its
/// rest view. Shared by paint() (layer == nullptr) and VectorShapeLayerItem.
void StickGraphicsItem::PaintFreehandLayers(QPainter *painter, const VectorShapeLayerItem *layer)
{
    if(CalcImgSize().isEmpty() || data->FreehandGrid().isEmpty())
        return;
    const QList<FreehandLayer> &layers = data->freehand_layers; // const: no detach from undo snapshots
    DropCacheEntriesFrom(masked_layer_cache, layers.size());
    painter->save();
    painter->setTransform(FreehandGridToScene(), true);
    // while this stick is being painted, its active layer lives in the view's working canvas
    // (MyView::draw_layer_canvas, the whole grid), which the layer list only receives at each undo
    // step. Only the GUI thread asks: the ImageExport worker paints clones, never the draw target,
    // and must not read draw state the GUI thread is writing
    const bool drawing = V != nullptr && QThread::currentThread() == V->thread() && V->draw_mode
            && V->draw_target == data && V->draw_canvas != nullptr;
    const bool skin = !drawing && MorphPosed(data->morph_vertices) && !MorphRestView();
    if(skin)
        DropCacheEntriesFrom(morph_cache, layers.size());
    else
        morph_cache.clear(); // nothing to deform: the skinned images are not needed any more
    for(int i = 0; i < layers.size(); i++){
        const FreehandLayer &fl = layers[i];
        if(!fl.visible || LayerAtOffset(fl.depth_offset) != layer)
            continue;
        if(drawing && i == V->draw_layer){
            painter->drawImage(QRectF(QPointF(0, 0), data->FreehandGrid()), LiveFreehandLayer(i));
            continue;
        }
        if(fl.image.isNull())
            continue;
        if(skin){
            QPoint at;
            const QImage skinned = CachedMorphedLayer(i, CachedFreehandLayer(i), fl.origin, &at);
            painter->drawImage(QRectF(at, skinned.size()), skinned);
            continue;
        }
        painter->drawImage(QRectF(fl.origin, fl.image.size()), CachedFreehandLayer(i));
    }
    painter->restore();
}

/// @details The rig is compared whole, by value (MorphVertex::operator==): any vertex moving,
/// re-parented, re-weighted or resized re-skins, and so does a change of the stick's binding. The
/// source's cacheKey() follows every pixel edit.
QImage StickGraphicsItem::CachedMorphedLayer(int index, const QImage &source, const QPoint &origin,
                                             QPoint *out_origin)
{
    MorphLayerCache &entry = morph_cache[index]; // a new entry, or the last pose's with its skin
    if(!entry.image.isNull() && entry.source_key == source.cacheKey() && entry.source_origin == origin
            && entry.rig == data->morph_vertices && entry.binding == data->morph_binding){
        *out_origin = entry.origin;
        return entry.image;
    }
    entry.image = DeformImage(source, origin, data->morph_vertices, out_origin, &entry.skin, data->morph_binding);
    entry.origin = *out_origin;
    entry.source_key = source.cacheKey();
    entry.source_origin = origin;
    entry.rig = data->morph_vertices;
    entry.binding = data->morph_binding;
    return entry.image;
}

/// @details Only the live canvas on the GUI thread: clones (icons, onion skins, exports) are never
/// MorphStick(), and the ImageExport worker must not read the tool state.
bool StickGraphicsItem::MorphRestView() const
{
    return V != nullptr && QThread::currentThread() == V->thread()
            && (V->vector_tool == MyView::VT_MORPH_ADD || V->vector_tool == MyView::VT_MORPH_EDIT)
            && V->MorphStick() == data;
}

bool StickGraphicsItem::MorphOverlayShown() const
{
    return V != nullptr && !onion_render && QThread::currentThread() == V->thread()
            && MyView::IsMorphTool(V->vector_tool) && V->MorphStick() == data;
}

/// @details Live UI only (MorphOverlayShown()). Bones and circles are drawn in grid space with a
/// cosmetic pen, so they turn and scale with the drawing yet stay 1 px; the squares are drawn in
/// scene units like the vector anchors. Roots are green like a master's origin, the selected vertex
/// orange.
void StickGraphicsItem::PaintMorphOverlay(QPainter *painter)
{
    const QList<MorphVertex> &rig = data->morph_vertices;
    if(rig.isEmpty() || !MorphOverlayShown())
        return;
    const bool rest = MorphRestView();
    auto at = [rest](const MorphVertex &v){ return rest ? v.rest : v.pos; };
    const QTransform to_scene = FreehandGridToScene();
    painter->save();
    painter->setTransform(to_scene, true);
    QPen pen(QColor(0, 120, 255), 1);
    pen.setCosmetic(true);
    QPen inner(pen);
    inner.setStyle(Qt::DashLine);
    painter->setBrush(Qt::NoBrush);
    // Bones binding: a bone reaches round its whole segment, so its outlines are capsules
    const bool capsules = data->morph_binding == MorphBinding::Bones;
    auto outline = [&](const MorphVertex &v, double radius){
        if(!capsules || v.parent < 0 || at(rig[v.parent]) == at(v)){
            painter->drawEllipse(at(v), radius, radius);
            return;
        }
        QPainterPath bone(at(rig[v.parent]));
        bone.lineTo(at(v));
        QPainterPathStroker stroker;
        stroker.setWidth(2 * radius);
        stroker.setCapStyle(Qt::RoundCap);
        painter->drawPath(stroker.createStroke(bone).simplified());
    };
    for(const MorphVertex &v : rig){
        painter->setPen(pen);
        if(v.parent >= 0)
            painter->drawLine(at(rig[v.parent]), at(v));
        outline(v, v.size);
        painter->setPen(inner);
        outline(v, v.size * v.weight);
    }
    painter->restore();
    painter->save();
    for(int i = 0; i < rig.size(); i++)
        PaintAnchorSquare(painter, to_scene.map(at(rig[i])),
                          i == morph_selected ? QColor(0xff, 0xa5, 0x00)
                                                 : rig[i].parent < 0 ? QColor(Qt::green) : QColor(Qt::red));
    painter->restore();
}

/// @details The live canvas (the whole grid, origin 0), cut by the mask chain when the layer has
/// one. ponytail: a masked active layer is recomposed on every repaint of a stroke, and a layer
/// masked BY the active one shows the mask as of the last undo step until the stroke ends.
QImage StickGraphicsItem::LiveFreehandLayer(int index)
{
    const QList<FreehandLayer> &layers = data->freehand_layers;
    const FreehandLayer &fl = layers[index];
    if(fl.mask < 0 || fl.mask >= layers.size())
        return *V->draw_canvas;
    QImage image = V->draw_canvas->convertToFormat(QImage::Format_ARGB32_Premultiplied);
    CutByMask(image, CachedFreehandLayer(fl.mask), fl.mask_inverted, layers[fl.mask].origin);
    return image;
}

/// @details The key walks the chain the way FreehandLayerImage() does, so any edit of a layer it
/// reads (pixels: cacheKey(); its place on the grid; inversion; which layer masks it) misses. An
/// unmasked or empty layer is returned as it is and drops its entry. ponytail: one image per masked
/// layer per view, the layer's own size; a stroke on a masked layer recomposes it on every repaint.
QImage StickGraphicsItem::CachedFreehandLayer(int index)
{
    const QList<FreehandLayer> &layers = data->freehand_layers;
    if(layers[index].mask < 0 || layers[index].image.isNull()){
        masked_layer_cache.remove(index);
        return layers[index].image;
    }
    QList<qint64> key;
    for(int i = index, steps = 0; i >= 0 && i < layers.size() && steps <= layers.size(); i = layers[i].mask, steps++)
        key << i << layers[i].image.cacheKey() << (layers[i].mask_inverted ? 1 : 0)
            << layers[i].origin.x() << layers[i].origin.y();
    const auto found = masked_layer_cache.constFind(index);
    if(found != masked_layer_cache.cend() && found->key == key)
        return found->image;
    const QImage image = data->FreehandLayerImage(index);
    masked_layer_cache.insert(index, { image, key });
    return image;
}

VectorShapeLayerItem *StickGraphicsItem::TopShapeLayer() const
{
    VectorShapeLayerItem *top = nullptr;
    for(VectorShapeLayerItem *layer : shape_layers)
        if(layer->depth_offset > (top != nullptr ? top->depth_offset : 0.0))
            top = layer;
    return top;
}

/// @details The stick's z is applied here as well as in paint(): a layer's depth only means
/// something against the z of the OTHER sticks, and in a throwaway render scene (icons, onion
/// skins, exports) those are painted exactly once, so paint() would set them too late.
/// A layer is re-added whenever its scene differs from the view's, which is what makes it follow
/// the view through Frame::Refresh(), MoveToFrame() and every render scene.
void StickGraphicsItem::SyncShapeLayers()
{
    setZValue(data->z);
    QList<double> wanted;
    if(data->stick_type == StickData::VECTOR && data->vector_depth_enabled){
        for(const VectorShape &shape : data->vector_shapes)
            if(shape.depth_offset != 0 && !wanted.contains(shape.depth_offset))
                wanted << shape.depth_offset;
    }
    if(data->stick_type == StickData::FREEHAND && data->vector_depth_enabled){
        for(const FreehandLayer &layer : data->freehand_layers)
            if(layer.depth_offset != 0 && !wanted.contains(layer.depth_offset))
                wanted << layer.depth_offset;
    }
    for(int i = shape_layers.size() - 1; i >= 0; i--){
        if(wanted.removeOne(shape_layers[i]->depth_offset))
            continue; // still in use, and no longer missing
        VectorShapeLayerItem *unused = shape_layers.takeAt(i);
        unused->owner = nullptr;
        delete unused;
    }
    for(double offset : wanted)
        shape_layers << new VectorShapeLayerItem(this, offset);
    for(VectorShapeLayerItem *layer : shape_layers){
        layer->setZValue(data->z + layer->depth_offset);
        if(layer->scene() == scene() && layer->parentItem() == parentItem())
            continue;
        // inside a LayerGroupItem the layers are the view's siblings, so the effect paints them too
        if(parentItem() != nullptr){
            layer->setParentItem(parentItem());
            continue;
        }
        if(layer->parentItem() != nullptr)
            layer->setParentItem(nullptr); // left in the old group's scene, fixed just below
        if(layer->scene() == scene())
            continue;
        if(layer->scene() != nullptr)
            layer->scene()->removeItem(layer);
        if(scene() != nullptr)
            scene()->addItem(layer);
    }
}

/// @details A view arriving top-level in the canvas scene may belong to a figure with active
/// LayerOptions (a drawn, merged, split or pasted stick): MyView::QueueLayerSync() puts it in its
/// LayerGroupItem on the next event-loop pass, without every attach path having to remember.
QVariant StickGraphicsItem::itemChange(GraphicsItemChange change, const QVariant &value)
{
    if(change == ItemSceneHasChanged || change == ItemParentHasChanged){
        SyncShapeLayers();
        SyncCacheMode();
    }
    if(change == ItemSceneHasChanged && scene() == nullptr){
        // off the canvas (a frame left): views of visited frames live on, their caches need not
        masked_cache.clear();
        masked_layer_cache.clear();
        morph_cache.clear();
        text_layout.reset();
        multiline_valid = false;
        multiline_spine = multiline_bands = QPainterPath();
    }
    if(change == ItemSceneHasChanged && parentItem() == nullptr && scene() != nullptr
            && V != nullptr && scene() == V->scene())
        V->QueueLayerSync();
    return QGraphicsItem::itemChange(change, value);
}

VectorShapeLayerItem::VectorShapeLayerItem(StickGraphicsItem *owner_view, double offset)
{
    owner = owner_view;
    depth_offset = offset;
    setAcceptedMouseButtons(Qt::NoButton); // paint only: a click goes to whatever is underneath
}

VectorShapeLayerItem::~VectorShapeLayerItem()
{
    if(owner != nullptr)
        owner->shape_layers.removeOne(this);
}

QRectF VectorShapeLayerItem::boundingRect() const
{
    return owner != nullptr ? owner->boundingRect() : QRectF();
}

/// @details The z is refreshed here like StickGraphicsItem::paint() does for the stick, so a
/// depth change that reaches the record without a Refresh() (StickFigure::UpdateZ()) still lands.
void VectorShapeLayerItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    Q_UNUSED(option);
    Q_UNUSED(widget);
    if(owner == nullptr)
        return;
    setZValue(owner->data->z + depth_offset);
    if(owner->data->stick_type == StickData::FREEHAND){
        owner->PaintFreehandLayers(painter, this);
        if(owner->TopShapeLayer() == this)
            owner->PaintMorphOverlay(painter);
        return;
    }
    owner->PaintVectorShapes(painter, this);
    if(owner->TopShapeLayer() == this)
        owner->PaintVectorOverlay(painter);
}

void LayerEffect::SetOptions(const LayerOptions &new_options)
{
    if(new_options == options)
        return; // a sync that finds nothing new must not repaint
    options = new_options;
    updateBoundingRect();
    update();
}

QRectF LayerEffect::boundingRectFor(const QRectF &rect) const
{
    const double reach = options.Reach() + 2; // +2: room for antialiasing and blur rounding
    return rect.adjusted(-reach, -reach, reach, reach);
}

/// @brief Whether two transforms are equal within rounding: a scrolled view rebuilds the same
/// transform from other numbers, and one stray last bit must not throw the cache away.
static bool SameTransform(const QTransform &a, const QTransform &b)
{
    return qAbs(a.m11() - b.m11()) < 1e-6 && qAbs(a.m12() - b.m12()) < 1e-6
            && qAbs(a.m21() - b.m21()) < 1e-6 && qAbs(a.m22() - b.m22()) < 1e-6
            && qAbs(a.dx() - b.dx()) < 1e-6 && qAbs(a.dy() - b.dy()) < 1e-6;
}

/// @details The layer is rendered here, into an image covering only the part of it that is on
/// the paint device (plus the effects' reach), and drawn back with an identity world transform.
/// QGraphicsEffect::sourcePixmap() is deliberately not used: it renders the WHOLE layer at the
/// view's zoom, visible or not (a layer zoomed x6 was 25 megapixels, 290 ms per change), and
/// pads it by Reach() in device pixels, which cut the effects off when zoomed in.
/// The transform handed to the effects maps scene to the image's own pixels: shifted by the
/// image's corner (the pixelate grid stays anchored to the scene) and scaled by the
/// devicePixelRatio, since the image's pixels are physical.
/// The result is reused while the source PIXELS, the transform and the options are unchanged:
/// many code paths call update() on a stick without changing how it looks (hover, selection
/// bookkeeping), so the freshly rendered source is compared pixel by pixel (QImage::operator==,
/// a memcmp per row, ~1 ms for a canvas-sized layer against several ms to recompose). Scrolling
/// shifts the world transform and the image's corner alike, so effect_world, and the cache,
/// survive it while the whole layer is in view.
/// On the canvas Qt skips the children outside the exposed region (drawSource() passes it on),
/// so a repaint that exposes only part of the layer cannot render a complete source. A change
/// of the layer always exposes all of it (Qt marks an item with an effect for a full update),
/// so such a repaint is someone else's and the cached image is still right; when there is none
/// to reuse (the view scrolled over a layer larger than the viewport) the layer is drawn plain
/// once and a full repaint is requested.
void LayerEffect::draw(QPainter *painter)
{
    if(live && V != nullptr && V->layer_effects_paused){
        drawSource(painter); // "Fast move": no effects until the drag ends
        return;
    }
    const QTransform world = painter->worldTransform();
    const double zoom = qSqrt(qAbs(world.determinant()));
    const int pad = qCeil((options.Reach() + 2) * zoom);
    const QRect device(0, 0, painter->device()->width(), painter->device()->height());
    const QRect rect = world.mapRect(boundingRect()).toAlignedRect() & device.adjusted(-pad, -pad, pad, pad);
    if(rect.isEmpty())
        return;
    const qreal dpr = painter->device()->devicePixelRatioF();
    const QSize pixels = (QSizeF(rect.size()) * dpr).toSize();
    const QTransform to_image = world * QTransform::fromTranslate(-rect.x(), -rect.y());
    const QTransform effect_world = to_image * QTransform::fromScale(dpr, dpr);
    const bool same_setup = cached_image.size() == pixels && SameTransform(effect_world, cached_world)
            && options == cached_options;
    const bool exposed = !live || V == nullptr
            || QRegion(rect & device).subtracted(V->exposed_region).isEmpty();
    if(!exposed && !same_setup && !retried){
        retried = true; // once: a second partial repaint in a row composes what it can
        drawSource(painter);
        QTimer::singleShot(0, this, [this]{ update(); });
        return;
    }
    if(exposed || !same_setup){
        retried = false;
        QImage source(pixels, QImage::Format_ARGB32_Premultiplied);
        source.setDevicePixelRatio(dpr);
        source.fill(Qt::transparent);
        {
            QPainter source_painter(&source);
            source_painter.setRenderHints(painter->renderHints());
            source_painter.setWorldTransform(to_image);
            drawSource(&source_painter);
        }
        if(!same_setup || source != cached_source_image){
            cached_image = ApplyLayerEffects(source, options, effect_world);
            cached_source_image = source;
            cached_world = effect_world;
            cached_options = options;
        }
    }
    painter->setWorldTransform(QTransform());
    painter->drawImage(rect.topLeft(), cached_image);
    painter->setWorldTransform(world);
}

LayerGroupItem::LayerGroupItem()
{
    setAcceptedMouseButtons(Qt::NoButton);
    effect = new LayerEffect();
    setGraphicsEffect(effect);
}

QRectF LayerGroupItem::boundingRect() const
{
    return childrenBoundingRect();
}

QPainterPath LayerGroupItem::shape() const
{
    return QPainterPath();
}

void LayerGroupItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    Q_UNUSED(painter);
    Q_UNUSED(option);
    Q_UNUSED(widget);
    UpdateZ(); // a depth edit that reached a stick without a sync still moves the block
}

/// @details Only the stick views count: a shape layer sits at its stick's z plus an offset, which
/// would let a shape's depth move the whole layer.
void LayerGroupItem::UpdateZ()
{
    bool found = false;
    double top = 0;
    for(QGraphicsItem *child : childItems()){
        if(child->type() != STKTYPE)
            continue;
        const double z = static_cast<StickGraphicsItem*>(child)->data->z;
        top = found ? qMax(top, z) : z;
        found = true;
    }
    if(found && zValue() != top)
        setZValue(top);
}

void StickGraphicsItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    Q_UNUSED(option);
    Q_UNUSED(widget);
    this->setZValue(data->z);
    if(!onion_render){
        QPen aligned_pen(data->pen);
        aligned_pen.setBrush(AlignBrush(data->pen.brush()));
        painter->setPen(PaintedPen(aligned_pen));
    }
    else{
        QPen onionSkinPen(data->pen);
        // setColor sostituisce il brush con una tinta unita: l'onion skin è grigio piatto
        // anche per una penna a gradiente, e non c'è nulla da riancorare
        onionSkinPen.setColor(Qt::gray);
        painter->setPen(PaintedPen(onionSkinPen));
    }
    if(data->IsImageType() && data->stick_img){ // stick_img nullo solo da file corrotto: non c'è nulla da dipingere
        // ogni immagine la facciamo partire dal punto 0,0
        // la ruotiamo
        // la trasliamo al punto di p1
        // il punto p1 deve essere sempre il topleft corner
        // l'immagine sorgente va disegnata direttamente nel rettangolo di destinazione: il
        // painter la ricampiona una volta sola, dove prima ogni repaint faceva un scaled()
        // e poi una conversione in QPixmap, entrambi grandi quanto l'immagine dipinta
        const QSizeF size = CalcImgSize();
        // a FREEHAND paints its layers one by one (hidden ones skipped, masks, own depths); the
        // onion ghost stays its composite, greyed once and cached
        if(!size.isEmpty() && data->stick_type == StickData::FREEHAND
                && !data->freehand_layers.isEmpty() && !onion_render){
            PaintFreehandLayers(painter, nullptr);
            if(TopShapeLayer() == nullptr)
                PaintMorphOverlay(painter);
        }
        else if(!size.isEmpty() && onion_render && data->stick_type == StickData::FREEHAND
                && MorphPosed(data->morph_vertices)){
            // the ghost shows the pose: the composite skinned, greyed at grid resolution
            QPoint at;
            const QImage skinned = DeformImage(*data->stick_img, QPoint(), data->morph_vertices, &at, nullptr,
                                               data->morph_binding);
            painter->save();
            painter->setTransform(FreehandGridToScene(), true);
            painter->drawImage(QRectF(at, skinned.size()), GreyKeepingAlpha(skinned));
            painter->restore();
        }
        else if(!size.isEmpty()){
            QRectF target(QPointF(-size.width()/2,-size.height()/2), size);
            painter->save();
            painter->setTransform(StickLocalFrame(data), true); // spina + Stick Transform
            painter->rotate(data->img_angle_offset);            // + il posizionamento interno
            painter->translate(data->img_offset);
            if(onion_render)
                painter->drawImage(target, OnionGreyImg());
            else
                painter->drawImage(target, *data->stick_img);
            painter->restore();
        }

    }
    else if(data->stick_type == StickData::RECT || data->stick_type == StickData::CIRCLE){

        // la forma in coordinate locali: la translate/rotate dello stick la mette FillAndStroke()
        QPainterPath shape;
        if(data->stick_type == StickData::RECT){
            QPointF c(-data->img_w_scale/2,0);
            shape.addRect(c.x(),c.y(),data->img_w_scale,data->my_line.length());
        }
        else{
            QPointF c(-data->img_w_scale*data->my_line.length()/2,0);
            shape.addEllipse(c.x(),c.y(),data->my_line.length()*data->img_w_scale,data->my_line.length());
        }
        FillAndStroke(painter, data->brush, shape);

    }
    else if(data->stick_type == StickData::TRAPEZOID || data->stick_type == StickData::TAPER){
        QPointF points[] = { QPointF(-data->img_w_scale/2,0),QPointF(data->img_w_scale/2,0),QPointF(data->img_h_scale/2,data->my_line.length()), QPointF(-data->img_h_scale/2,data->my_line.length())};

        QVector <QPointF>pVect = {points[0],points[1],points[2],points[3]};
        QPolygonF poly(pVect);
        QPainterPath shape;
        const QVector<double> key = { double(data->img_w_scale), double(data->img_h_scale), double(data->my_line.length()), data->hard_bottom ? 1.0 : 0.0, data->hard_top ? 1.0 : 0.0 };
        if(data->stick_type == StickData::TAPER && key == taper_key){
            shape = taper_path; // cache hit: simplified() is too slow to repeat on every paint
        }
        else if(data->stick_type == StickData::TAPER){

            QPainterPath totalPath;
            totalPath.setFillRule(Qt::WindingFill);
            QRectF pie1(QPointF(-data->img_w_scale/2,-data->img_w_scale/2),QSize(data->img_w_scale,data->img_w_scale));
            if(!data->hard_bottom){
                QPainterPath piePath;
                piePath.moveTo(points[0]);
                piePath.arcTo(pie1,0,180);
                piePath.closeSubpath();
                totalPath.addPath(piePath);
            }
            totalPath.addPolygon(poly);
            QRectF pie2(QPointF(-data->img_h_scale/2,data->my_line.length()-data->img_h_scale/2),QSize(data->img_h_scale,data->img_h_scale));
            if(!data->hard_top){
                QPainterPath piePath;
                piePath.moveTo(points[2]);
                piePath.arcTo(pie2,0,-180);
                piePath.closeSubpath();
                totalPath.addPath(piePath);
            }
            taper_path = totalPath.simplified();
            taper_key = key;
            shape = taper_path;
        }
        else{
            shape.addPolygon(poly);
            shape.closeSubpath(); // drawPolygon() chiude da sé, addPolygon() no
        }
        FillAndStroke(painter, data->brush, shape);

    }
    else if(data->stick_type == StickData::POLYGON){
        // i vertici sono in coordinate locali normalizzate: ScenePolygon() li mappa in
        // scena (inclusa l'anteprima del prossimo vertice durante il disegno)
        QPolygonF poly = ScenePolygon();
        if(poly.size() == 2){
            QPainterPath segment;
            segment.moveTo(poly[0]);
            segment.lineTo(poly[1]);
            if(!StrokeWithBrush(painter, segment))
                painter->drawLine(poly[0], poly[1]);
        }
        else if(poly.size() >= 3){
            // curvatura per vertice: gli spigoli con curvatura > 0 diventano curve
            // quadratiche (QPainterPath); l'indice va rimappato saltando l'anteprima
            QList<float> curvatures;
            for(int i = 0; i < poly.size(); i++){
                int data_idx = (poly_preview_active && i == poly_preview_idx) ? -1
                             : (poly_preview_active && i > poly_preview_idx) ? i-1 : i;
                curvatures.append(data->vertex_curvatures.value(data_idx, 0.0f));
            }
            FillAndStroke(painter, data->brush, CurvedPath(poly, curvatures, true));
        }
        PaintVertexSquares(painter, poly);
    }
    else if(data->stick_type == StickData::VECTOR){
        // the shapes in the stick's own plane; one with a depth of its own is painted by its
        // VectorShapeLayerItem, at that depth
        PaintVectorShapes(painter, nullptr);
        bool any_visible = false;
        for(const VectorShape &shape : data->vector_shapes)
            any_visible = any_visible || (shape.visible && shape.nodes.size() >= 2);
        // the skeleton shows only while there is nothing else to see: it is the 2-click preview
        if(!any_visible){
            const QLineF drawn = data->DrawnLine();
            painter->setPen(onion_render ? QPen(Qt::gray, data->pen.widthF()) : data->pen);
            painter->setBrush(Qt::NoBrush);
            painter->drawLine(drawn);
        }
        if(TopShapeLayer() == nullptr)
            PaintVectorOverlay(painter);
    }
    else if(data->stick_type == StickData::MULTILINE){
        QPolygonF chain = ScenePolygon(); // P1 + interni + P2 (+ anteprima in coda)
        if(chain.size() >= 2){
            const int n = chain.size();
            // l'anteprima del prossimo vertice è in coda alla chain ma non ha una voce nelle
            // liste larghezza/curvatura: QList::value con indice -1 restituisce il default,
            // quindi l'anteprima eredita la penna
            const int preview_at = poly_preview_active ? n - 1 : -1;
            auto width_at = [this, preview_at](int idx) -> float {
                return data->vertex_widths.value(idx == preview_at ? -1 : idx, data->pen.widthF());
            };
            auto curvature_at = [this, preview_at](int idx) -> float {
                return qBound(0.0f, data->vertex_curvatures.value(idx == preview_at ? -1 : idx, 0.0f), 1.0f);
            };
            // albero dei vertici (vertex_parents): l'anteprima pende da poly_preview_parent
            QList<qint32> parent = data->MultilineParents();
            if(poly_preview_active)
                parent << qBound(0, poly_preview_parent, n - 2);
            const int p2 = poly_preview_active ? n - 2 : n - 1;
            // giunto/estremità di ogni vertice (StickData::VertexCap); l'anteprima ha il suo
            QList<qint32> caps = data->MultilineCaps();
            if(poly_preview_active)
                caps << poly_preview_cap;
            // the outline below is rebuilt only when one of its inputs changed (multiline_* keys)
            const bool cached = multiline_valid && multiline_preview == poly_preview_active
                    && multiline_pen_width == data->pen.widthF() && multiline_chain == chain
                    && multiline_parents == parent && multiline_caps == caps
                    && multiline_widths == data->vertex_widths
                    && multiline_curvatures == data->vertex_curvatures;
            if(!cached){
                QList<QList<int>> kids(n);
                for(int i = 1; i < n; i++)
                    kids[parent[i]] << i;
                // l'albero si disegna a polilinee: next[v] è il figlio che prosegue quella di v —
                // sulla linea principale (gli antenati di P2) quello verso P2, altrove il primo.
                // Ogni altro figlio apre un ramo che comincia dal vertice da cui pende
                QVector<int> next(n, -1);
                for(int v = 0; v < n; v++)
                    if(!kids[v].isEmpty())
                        next[v] = kids[v].first();
                for(int v = p2; v > 0; v = parent[v])
                    next[parent[v]] = v;
                QList<QList<int>> lines;
                QList<int> starts{0}, junctions{-1};
                for(int k = 0; k < starts.size(); k++){
                    QList<int> line;
                    if(junctions[k] >= 0)
                        line << junctions[k];
                    for(int v = starts[k]; v >= 0; v = next[v]){
                        line << v;
                        for(int c : kids[v]){
                            if(c != next[v]){
                                starts << c;
                                junctions << v;
                            }
                        }
                    }
                    lines << line;
                }
                // 1) densifica la linea centrale di una polilinea (campiona una quadratica agli
                //    angoli con curvatura > 0), portandosi dietro larghezza e giunto per punto (i
                //    campioni di uno smusso sono già curvi: spigolo vivo)
                auto densify = [&](const QList<int> &line, QList<QPointF> &center, QList<float> &widths,
                                   QList<qint32> &joins){
                    QList<QPointF> pts;
                    QList<float> w, curv;
                    for(int v : line){
                        pts << chain[v];
                        w << width_at(v);
                        curv << curvature_at(v);
                    }
                    center.append(pts[0]);
                    widths.append(w[0]);
                    joins.append(caps[line.first()]);
                    for(int i = 1; i < pts.size() - 1; i++){
                        float c = curv[i];
                        QLineF in(pts[i-1], pts[i]);
                        QLineF out(pts[i], pts[i+1]);
                        float r = c * 0.5f * qMin(in.length(), out.length());
                        if(c <= 0.001f || r < 0.5f){
                            center.append(pts[i]);
                            widths.append(w[i]);
                            joins.append(caps[line[i]]);
                            continue;
                        }
                        // smusso: entra a distanza r prima del vertice, esce r dopo; quadratica
                        // con il vertice come punto di controllo
                        QPointF a = in.pointAt(1.0 - r / in.length());
                        QPointF b = out.pointAt(r / out.length());
                        for(int s = 0; s <= 6; s++){
                            qreal u = s / 6.0;
                            QPointF q = (1-u)*(1-u)*a + 2*(1-u)*u*pts[i] + u*u*b;
                            center.append(q);
                            widths.append(w[i]);
                            joins.append(StickData::CAP_SHARP);
                        }
                    }
                    center.append(pts.last());
                    widths.append(w.last());
                    joins.append(caps[line.last()]);
                };
                // 2) contorno: per ogni punto densificato sposta a destra/sinistra lungo la
                //    bisettrice dell'angolo, poi riempi. La bisettrice viene dai versori dei due
                //    segmenti: la corda prev->next (usata un tempo) è pesata dalle lunghezze, e a
                //    una svolta oltre 90° con il segmento successivo più lungo punta all'INDIETRO —
                //    la normale si ribaltava e la banda si attorcigliava su sé stessa.
                auto unit = [](QPointF from, QPointF to) -> QPointF {
                    qreal len = QLineF(from, to).length();
                    return len < 1e-6 ? QPointF(0,0) : (to - from) / len;
                };
                auto perp = [](QPointF u) { return QPointF(-u.y(), u.x()); }; // normale sinistra
                auto band = [&unit, &perp](const QList<QPointF> &center, const QList<float> &widths,
                                           const QList<qint32> &joins) -> QPolygonF {
                    QPolygonF left, right;
                    for(int k = 0; k < center.size(); k++){
                        QPointF c = center[k];
                        qreal h = widths[k]/2.0;
                        QPointF u_in  = k > 0 ? unit(center[k-1], c) : QPointF(0,0);
                        QPointF u_out = k < center.size()-1 ? unit(c, center[k+1]) : QPointF(0,0);
                        QPointF t = u_in + u_out;
                        qreal t_len = QLineF(QPointF(0,0), t).length();
                        if(t_len < 1e-6) // inversione secca a 180° (o punti coincidenti)
                            t = !u_in.isNull() ? u_in : (!u_out.isNull() ? u_out : QPointF(1,0));
                        else
                            t /= t_len;
                        QPointF n = perp(t);
                        // coseno di metà svolta: 1 agli estremi e sui tratti dritti
                        qreal cos_half = u_in.isNull() ? 1.0 : QPointF::dotProduct(n, perp(u_in));
                        // giunto tondo o smussato: lo spigolo è sempre il bevel qui sotto (il tondo
                        // ci aggiunge un disco); agli estremi (cos_half = 1) non c'è spigolo
                        bool interior = !u_in.isNull() && !u_out.isNull();
                        bool sharp = joins[k] == StickData::CAP_SHARP || !interior;
                        if(sharp && cos_half >= 0.25){
                            // spigolo vivo (miter): per restare a metà larghezza da ENTRAMBI i segmenti
                            // il punto va a h / cos(metà svolta), non a h, che strozzava gli angoli
                            left  << c + n * (h / cos_half);
                            right << c - n * (h / cos_half);
                            continue;
                        }
                        // svolta più stretta del miterLimit di default di QPen (2 larghezze): come fa
                        // QPainterPathStroker, smusso (bevel) sul lato esterno e lato interno che passa
                        // per il vertice — la sovrapposizione che ne nasce la riempie il WindingFill.
                        // Un miter accorciato a un punto solo, invece, piegava entrambi i bordi verso
                        // la punta e assottigliava i due segmenti
                        QPointF n_in = perp(u_in), n_out = perp(u_out);
                        qreal s = QPointF::dotProduct(n, u_out - u_in) > 0 ? 1.0 : -1.0; // lato interno
                        QPolygonF &inner = s > 0 ? left : right;
                        QPolygonF &outer = s > 0 ? right : left;
                        inner << c + s*n_in*h << c << c + s*n_out*h;
                        outer << c - s*n_in*h << c - s*n_out*h;
                    }
                    QPolygonF outline = left;
                    for(int k = right.size()-1; k >= 0; k--)
                        outline << right[k];
                    return outline;
                };
                // il contorno di una spezzata È il suo riempimento: prendi tutto il brush della
                // penna, non solo il colore, così una penna a pattern/gradiente si vede anche
                // qui. Resta ingrigito durante l'onion render, perché QPen::setColor() (sopra)
                // sostituisce il brush con uno tinta unita grigia.
                // il contorno a pennello timbra la LINEA CENTRALE: la larghezza per vertice non
                // sopravvive (un dab ha una taglia sola), il che è esattamente ciò che scegliere un
                // pennello al posto della penna significa
                QList<QList<QPointF>> centers;
                QList<QList<float>> center_widths;
                QList<QList<qint32>> center_joins;
                QPainterPath spine;
                for(const QList<int> &line : lines){
                    QList<QPointF> center;
                    QList<float> widths;
                    QList<qint32> joins;
                    densify(line, center, widths, joins);
                    spine.moveTo(center.first());
                    for(int i = 1; i < center.size(); i++)
                        spine.lineTo(center[i]);
                    centers << center;
                    center_widths << widths;
                    center_joins << joins;
                }
                {
                    // tutte le bande in UN path riempito una volta sola: hanno tutte lo stesso verso
                    // (lato sinistro all'andata, destro al ritorno), quindi con il WindingFill le
                    // sovrapposizioni si sommano invece di annullarsi e una linea semitrasparente
                    // non si scurisce agli attacchi dei rami. WindingFill anche perché negli angoli
                    // stretti il lato interno si sovrappone a sé stesso, e con l'OddEvenFill la
                    // sovrapposizione restava un buco
                    QPainterPath bands;
                    bands.setFillRule(Qt::WindingFill);
                    for(int k = 0; k < lines.size(); k++){
                        const QList<QPointF> &center = centers[k];
                        const QList<float> &widths = center_widths[k];
                        const QList<qint32> &joins = center_joins[k];
                        bands.addPolygon(band(center, widths, joins));
                        bands.closeSubpath();
                        // ogni vertice CAP_ROUND — angolo, estremità o attacco di un ramo — è un disco
                        // della sua larghezza. Un ramo parte piatto DAL vertice, e il disco (di
                        // default ce l'ha ogni vertice di un ramo) ne è il giunto: raccordarlo a
                        // spigolo vivo con il lato entrante allungava quel lato oltre il vertice, e
                        // dove la linea madre non prosegue dritta sporgeva una spina. I dischi vanno
                        // nello stesso path con lo stesso verso delle bande: addEllipse() gira in
                        // senso orario, le bande al contrario, e nel WindingFill i due si
                        // annullerebbero in un buco. Nello stesso path non raddoppiano nemmeno
                        // l'alpha dove coprono la banda, come facevano i cap disegnati a parte
                        for(int i = 0; i < center.size(); i++){
                            if(joins[i] != StickData::CAP_ROUND)
                                continue;
                            QPainterPath disc;
                            disc.addEllipse(center[i], widths[i]/2.0, widths[i]/2.0);
                            bands.addPath(disc.toReversed());
                        }
                    }
                    multiline_bands = bands;
                }
                multiline_spine = spine;
                multiline_chain = chain;
                multiline_parents = parent;
                multiline_caps = caps;
                multiline_widths = data->vertex_widths;
                multiline_curvatures = data->vertex_curvatures;
                multiline_pen_width = data->pen.widthF();
                multiline_preview = poly_preview_active;
                multiline_valid = true;
            }
            if(!StrokeWithBrush(painter, multiline_spine)){
                QBrush stroke = painter->pen().brush();
                painter->setPen(Qt::NoPen);
                painter->setBrush(stroke);
                painter->drawPath(multiline_bands);
            }
            painter->setPen(PaintedPen(data->pen));
            painter->setBrush(Qt::NoBrush);
        }
        PaintVertexSquares(painter, chain);
    }
    else if(data->stick_type == StickData::TEXT){
        // testo vuoto = scheletro nudo: è l'anteprima dei due click di disegno (e la sola
        // presa visibile se l'utente svuota il testo di uno stick già creato)
        if(data->text.isEmpty()){
            painter->drawLine(data->my_line.x1(),data->my_line.y1(),data->my_line.x2(),data->my_line.y2());
        }
        else{
            const QTextLayout &layout = CachedTextLayout(nullptr);
            painter->save();
            painter->setTransform(TextFrame(data), true);
            // il colore del testo È il colore dello stick; penna solida esplicita perché
            // uno stick con penna NoPen (o l'onion render, già ingrigito sopra) non deve
            // rendere il testo invisibile
            painter->setPen(QPen(painter->pen().color()));
            layout.draw(painter, QPointF(0, 0));
            painter->restore();
        }
    }
    else if(data->stick_type == StickData::LINE){
        // disegnata in coordinate di scena, quindi la Stick Transform si applica alla geometria
        const QLineF drawn = data->DrawnLine();
        QPainterPath segment;
        segment.moveTo(drawn.p1());
        segment.lineTo(drawn.p2());
        if(!StrokeWithBrush(painter, segment))
            painter->drawLine(drawn);
    }

    // il marcatore della catena IK (linea tratteggiata + croce sul target) non è più
    // dipinto qui: era vincolato allo z di questo item (~0) e finiva sotto le maniglie
    // (z 100/101). Ora lo disegna MyView::drawForeground(), sopra tutto e solo nella view
    // interattiva (mai negli export) — vedi myview.cpp

    stick_handle[0]->setRect(data->my_line.p1().x()-handle_size/2,data->my_line.p1().y()-handle_size/2,handle_size,handle_size);
    stick_handle[1]->setRect(data->my_line.p2().x()-handle_size/2,data->my_line.p2().y()-handle_size/2,handle_size,handle_size);
    // origine del master sempre verde: il master è l'unico stick senza genitore, quindi il
    // colore si ricava qui a ogni paint invece di dipendere da chi ha ritoccato la maniglia
    // per ultimo (merge/split/cambio master). setBrush/setZValue non fanno nulla se invariati
    bool is_root = (data->parent == nullptr);
    stick_handle[0]->setBrush(QBrush(is_root ? Qt::green : Qt::red));
    stick_handle[0]->setZValue(is_root ? 101 : 100);
    if(this->selected){
        QColor c(Qt::yellow);
        c.setAlphaF(0.75);
        painter->setPen(QPen(c,8));

        painter->drawEllipse(data->my_line.p2().x()-handle_size*0.4,data->my_line.p2().y()-handle_size*0.4,handle_size*0.8,handle_size*0.8);
        painter->drawEllipse(data->my_line.p1().x()-handle_size*0.4,data->my_line.p1().y()-handle_size*0.4,handle_size*0.8,handle_size*0.8);
        painter->drawLine(data->my_line.x1(),data->my_line.y1(),data->my_line.x2(),data->my_line.y2());

    }
}
/// @details Vertex preview squares shared by the POLYGON and MULTILINE paint branches:
/// live-UI only (never in onion skins, icons or exports, which render from clones
/// without selection), red, orange for the vertices Ctrl(+Shift)-selected on the
/// select tool; visible also on a non-current stick that holds part of the
/// multi-selection.
void StickGraphicsItem::PaintVertexSquares(QPainter *painter, const QPolygonF &verts)
{
    if((!selected && selected_vertices.isEmpty()) || onion_render)
        return;
    for(int i = 0; i < verts.size(); i++){
        bool is_preview = poly_preview_active && i == poly_preview_idx;
        int data_idx = (poly_preview_active && i > poly_preview_idx) ? i-1 : i;
        bool vertex_selected = !is_preview && selected_vertices.contains(data_idx);
        PaintAnchorSquare(painter, verts[i], vertex_selected ? QColor(0xff,0xa5,0x00) : QColor(Qt::red));
    }
    painter->setPen(PaintedPen(data->pen));
    painter->setBrush(Qt::NoBrush);
}

/// @details Live-UI only, like PaintVertexSquares(): never in an onion render, and invisible in
/// icons and exports because those render view-less clones that are never selected. Handles show
/// for the selected nodes and for every node of the shape being drawn; the pen is cosmetic so the
/// overlay keeps its size at any zoom.
void StickGraphicsItem::PaintVectorOverlay(QPainter *painter)
{
    if(onion_render || (!selected && selected_vector_nodes.isEmpty()))
        return;
    const QTransform t = data->PolygonTransform();
    painter->save();
    QPen handle_pen(QColor(0, 120, 255), 1);
    handle_pen.setCosmetic(true);
    const float s = handle_size * 0.5f;
    const float r = handle_size * 0.2f;
    // the next segment while drawing: from the last node, along its out handle, to the cursor
    if(vector_preview_active && vector_active_shape >= 0
            && vector_active_shape < data->vector_shapes.size()
            && !data->vector_shapes[vector_active_shape].nodes.isEmpty()){
        const VectorNode &last = data->vector_shapes[vector_active_shape].nodes.last();
        QPainterPath next;
        next.moveTo(t.map(last.pos));
        if(last.out_handle.isNull())
            next.lineTo(vector_preview_point);
        else
            next.cubicTo(t.map(last.pos + last.out_handle), vector_preview_point, vector_preview_point);
        QPen preview(handle_pen);
        preview.setStyle(Qt::DashLine);
        painter->setPen(preview);
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(next);
    }
    for(int i = 0; i < data->vector_shapes.size(); i++){
        const VectorShape &shape = data->vector_shapes[i];
        if(!shape.visible)
            continue;
        for(int j = 0; j < shape.nodes.size(); j++){
            const VectorNode &node = shape.nodes[j];
            const QPointF at = t.map(node.pos);
            const bool picked = selected_vector_nodes.contains(qMakePair(i, j));
            if(picked || i == vector_active_shape){
                painter->setPen(handle_pen);
                painter->setBrush(Qt::white);
                for(const QPointF &h : {node.in_handle, node.out_handle}){
                    if(h.isNull())
                        continue;
                    const QPointF tip = t.map(node.pos + h);
                    painter->drawLine(at, tip);
                    painter->drawEllipse(tip, r, r);
                }
            }
            PaintAnchorSquare(painter, at, picked ? QColor(0xff, 0xa5, 0x00) : QColor(Qt::red));
        }
    }
    painter->restore();
}

// bounding rectangle deve essere sempre "positivo"
QRectF StickGraphicsItem::boundingRect() const
{
    return this->br;
}

QRectF CalcImgRect(QLineF l,QSizeF s){
    float f = l.length()/s.width();
    QRectF out = QRectF(QPointF//                                Upper left corner of rect =
                   (l.p1().x()-abs(l.length())*0.5, //           line center X shifted by minus half line length
                    l.p1().y()-abs(s.height()*f)*0.5), //        line center Y shifted by minus half line length (pushing top left)
                   QPointF(l.p1().x()+abs(l.length())*0.5, //    bottom right corner =
                        l.p1().y()+abs(s.height()*f)*0.5));//    line center shifted by adding half line length (pushing bottom right)
    return out;

}

/// @details Split out of CalcImg() so the callers that only need the SIZE — ConstructBr() on
/// every Refresh(), i.e. every mouse move of a drag, and paint() — no longer resample the
/// whole image to get it.
QSizeF StickGraphicsItem::CalcImgSize() const
{
    // stick_img nullo, o non nullo ma VUOTO: entrambi possibili solo per un record IMAGE
    // ricostruito da un file corrotto o troncato. Il secondo caso va escluso quanto il primo,
    // perché sotto width()/height() valgono 0 e il rapporto fra i due sarebbe un NaN
    if(!data->stick_img || data->stick_img->isNull())
        return QSizeF();
    if(data->stick_img->width()>data->stick_img->height())
        return QSizeF(data->my_line.length()*data->img_w_scale, data->stick_img->height()*data->my_line.length()/data->stick_img->width()*data->img_h_scale);
    return QSizeF(data->my_line.length()*data->stick_img->width()*data->img_w_scale/data->stick_img->height(), data->my_line.length()*data->img_h_scale);
}

QImage StickGraphicsItem::CalcImg(){
    const QSizeF offsetted = CalcImgSize();
    if(offsetted.isNull())
        return QImage();
    return  data->stick_img->scaled(offsetted.width(),offsetted.height());
}

namespace {
/// The source pixels (QImage::cacheKey(), shared by a Clone()'s copy-on-write image and raised
/// by every edit) and the painted size: together, everything OnionGreyImg() reads.
struct OnionGreyKey {
    qint64 image;
    QSize size;
    bool operator==(const OnionGreyKey &other) const { return image == other.image && size == other.size; }
};
size_t qHash(const OnionGreyKey &key, size_t seed = 0)
{
    return qHashMulti(seed, key.image, key.size.width(), key.size.height());
}
}

/// @details Grey AFTER scaling, so the pass costs the painted size, not the source. Not
/// Format_Grayscale8: it has no alpha, so a FREEHAND canvas's transparent pixels came out opaque
/// black. On premultiplied pixels qGray() of the channels already is the premultiplied grey, so
/// one in-place pass keeps the alpha with no unpremultiply.
///
/// Cached because RenderOnionSkin() draws throwaway clones (no view outlives one render) and
/// MoveToFrame() re-renders every frame it leaves, edited or not, so an unchanged canvas was
/// scaled and greyed again on every frame step. The key never matches an edited image, so a
/// stale entry is only memory until QCache evicts it. The mutex is defensive: only the onion
/// render views (GUI thread, per-view onion_render) reach it, never the ImageExport worker's.
/// ponytail: 64 MiB LRU, app-wide; size it from the onion skin count if ghosts thrash.
QImage StickGraphicsItem::OnionGreyImg()
{
    static QMutex mutex;
    static QCache<OnionGreyKey, QImage> cache(64 * 1024); // cost in KiB
    const QSizeF painted = CalcImgSize();
    if(painted.isEmpty())
        return QImage();
    const OnionGreyKey key{data->stick_img->cacheKey(), QSize(int(painted.width()), int(painted.height()))};
    {
        QMutexLocker lock(&mutex);
        if(const QImage *hit = cache.object(key))
            return *hit;
    }
    const QImage grey = GreyKeepingAlpha(CalcImg());
    QMutexLocker lock(&mutex);
    cache.insert(key, new QImage(grey), qMax<qsizetype>(1, grey.sizeInBytes() / 1024));
    return grey;
}

namespace {
/// Every field LayoutText() reads, the wrap width included.
struct TextLayoutKey {
    QString text;
    QFont font;
    qint32 align;
    bool wrap;
    double width;
    float spacing;
    bool operator==(const TextLayoutKey &other) const
    {
        return text == other.text && font == other.font && align == other.align && wrap == other.wrap
                && width == other.width && spacing == other.spacing;
    }
};
size_t qHash(const TextLayoutKey &key, size_t seed = 0)
{
    return qHashMulti(seed, key.text, key.font, key.align, key.wrap, key.width, key.spacing);
}
/// A laid-out paragraph and its bounding rect, shared by every view showing the same text.
struct SharedTextLayout {
    std::shared_ptr<QTextLayout> layout;
    QRectF rect;
};
}

/// @details Shaping a paragraph is the slow part of a TEXT stick, and it ran on every paint() and
/// on every ConstructBr(), i.e. on every mouse move of a drag, and again for the onion ghost and
/// both thumbnails, whose throwaway views draw clones with the very same text. So the layout is
/// looked up by content, app-wide, after the view's own key: a hit is the same layout LayoutText()
/// would build. The frame the text is drawn in (TextFrame()) is applied by the callers, so moving
/// or turning the stick keeps it. A QTextLayout shapes lazily while drawing, so it is shared only on
/// the GUI thread; the ImageExport worker lays out its own.
/// ponytail: 16 MiB LRU (estimated 40 bytes a character), app-wide.
const QTextLayout &StickGraphicsItem::CachedTextLayout(QRectF *local_rect)
{
    const double width = data->my_line.length();
    if(!text_layout || text_layout_width != width || text_layout_text != data->text
            || text_layout_font != data->text_font || text_layout_align != data->text_align
            || text_layout_wrap != data->text_word_wrap || text_layout_spacing != data->text_line_spacing){
        static QCache<TextLayoutKey, SharedTextLayout> shared(16 * 1024); // cost in KiB
        const bool gui_thread = QThread::currentThread() == QCoreApplication::instance()->thread();
        const TextLayoutKey key{ data->text, data->text_font, data->text_align, data->text_word_wrap,
                                 width, data->text_line_spacing };
        const SharedTextLayout *hit = gui_thread ? shared.object(key) : nullptr;
        if(hit != nullptr){
            text_layout = hit->layout;
            text_layout_rect = hit->rect;
        }
        else{
            text_layout = std::make_shared<QTextLayout>();
            text_layout_rect = LayoutText(data, *text_layout);
            if(gui_thread)
                shared.insert(key, new SharedTextLayout{ text_layout, text_layout_rect },
                              qMax<qsizetype>(1, data->text.size() * 40 / 1024));
        }
        text_layout_width = width;
        text_layout_text = data->text;
        text_layout_font = data->text_font;
        text_layout_align = data->text_align;
        text_layout_wrap = data->text_word_wrap;
        text_layout_spacing = data->text_line_spacing;
    }
    if(local_rect != nullptr)
        *local_rect = text_layout_rect;
    return *text_layout;
}

/// @details The composed image depends on the shapes, the stick's frames, the device transform and
/// area, and the scene rect (scene-anchored gradients): all compared, the shapes by value, so no edit
/// path can leave a stale image behind. Only images up to 4 Mpx are kept (16 MiB a shape), and
/// itemChange() drops them all when the view leaves its scene, since views of visited frames live on.
QImage StickGraphicsItem::CachedMaskedShape(int index, const QTransform &to_device, const QRect &area,
                                            qreal dpr, QPainter::RenderHints hints)
{
    const QTransform polygon_xf = data->PolygonTransform();
    const QTransform local_frame = StickLocalFrame(data);
    const QRectF scene_rect = scene() != nullptr ? scene()->sceneRect() : QRectF();
    const auto found = masked_cache.constFind(index);
    if(found != masked_cache.cend()){
        const MaskedShapeCache &cached = *found;
        if(cached.area == area && cached.dpr == dpr && cached.hints == hints && cached.onion == onion_render
                && cached.to_device == to_device && cached.polygon_xf == polygon_xf
                && cached.local_frame == local_frame && cached.scene_rect == scene_rect
                && cached.shapes == data->vector_shapes)
            return cached.image;
    }
    const QImage image = MaskedShapeImage(index, to_device * QTransform::fromTranslate(-area.left(), -area.top()),
                                          area.size(), dpr, hints, data->vector_shapes.size());
    if(qint64(area.width()) * area.height() * dpr * dpr <= 4 * 1024 * 1024)
        masked_cache.insert(index, { image, data->vector_shapes, to_device, polygon_xf, local_frame,
                                     area, dpr, hints, onion_render, scene_rect });
    else
        masked_cache.remove(index);
    return image;
}

QSet<StickGraphicsItem*> StickGraphicsItem::cached_views;

StickGraphicsItem::PaintState StickGraphicsItem::CurrentPaintState() const
{
    PaintState state;
    state.editing = selected || !selected_vertices.isEmpty() || !selected_vector_nodes.isEmpty()
            || poly_preview_active || vector_preview_active || vector_active_shape >= 0;
    state.rotated_view = V != nullptr && (V->transform().m12() != 0 || V->transform().m21() != 0);
    state.root = data->parent == nullptr;
    state.z = data->z;
    state.handle = handle_size;
    state.scene_rect = scene() != nullptr ? scene()->sceneRect() : QRectF();
    state.frame = data->ShapeFrame();
    state.pen = data->pen;
    state.brush = data->brush;
    state.border = data->stroke_brush;
    state.text = data->text;
    state.font = data->text_font;
    state.points = data->polygon_points;
    state.widths = data->vertex_widths;
    state.shapes = data->vector_shapes;
    return state;
}

/// @details Measured on a crowded canvas: a full repaint went from 15.5 to 3.1 ms and a stick
/// dragged across the others from 10.6 to 0.25 ms per step, because a cached stick is blitted
/// instead of painted. Device coordinates (not ItemCoordinateCache, which rescales a pixmap): any
/// zoom or rotation of the view renders the item again, sharp. Only the types whose paint() is
/// expensive (text, multiline, vector, brush border), and only while the stick is not being
/// edited: an edited stick changes on every move and its overlays (vertex squares, handles,
/// previews) are drawn by paint(). A view inside a LayerGroupItem is left alone, its LayerEffect
/// caches the whole layer, and the throwaway render scenes (onion, icons, export) never qualify.
/// Qt keeps the pixmaps in QPixmapCache (limit raised in MyView's constructor), which evicts the
/// least recently used.
void StickGraphicsItem::SyncCacheMode()
{
    const bool on_canvas = V != nullptr && scene() != nullptr && scene() == V->scene()
            && parentItem() == nullptr;
    const bool heavy = data->stick_type == StickData::TEXT || data->stick_type == StickData::MULTILINE
            || data->stick_type == StickData::VECTOR || !data->stroke_brush.stamp.isNull();
    const PaintState state = on_canvas && heavy ? CurrentPaintState() : PaintState();
    // a turned view rasterizes a cached edge a few pixels differently: no cache while it is turned
    const bool wanted = on_canvas && heavy && !state.editing && !state.rotated_view;
    if(!wanted){
        if(cacheMode() != NoCache){
            setCacheMode(NoCache);
            cached_views.remove(this);
        }
        return;
    }
    if(cacheMode() != DeviceCoordinateCache){
        setCacheMode(DeviceCoordinateCache);
        cached_views.insert(this);
    }
    cached_paint_state = state;
}

/// @details The item cache is only invalidated by update(), but paint() also reads state that
/// many call sites change without one (the selection flag, the depth, the handle size): before,
/// such a change showed on the next repaint of that area; a cached item would keep its old
/// picture. Comparing the PaintState first restores that. Turning the cache off and on drops the
/// pixmap at once, so this very paint draws the item afresh.
void StickGraphicsItem::CheckCachedViews()
{
    const QSet<StickGraphicsItem*> views = cached_views; // SyncCacheMode() may edit the set
    for(StickGraphicsItem *view : views){
        if(view->CurrentPaintState() == view->cached_paint_state)
            continue;
        view->setCacheMode(NoCache);
        cached_views.remove(view);
        view->SyncCacheMode();
        view->update();
    }
}

/**
 * @brief StickGraphicsItem::ConstructBr builds the boudning rect (without taking into account scaling factors)
 * @return
 */
QRectF StickGraphicsItem::ConstructBr()
{
    if(data->stick_type == StickData::TEXT){
        // il blocco di testo può uscire ampiamente dal cerchio della linea base (righe
        // lunghe, offset, corpo grande): unisci l'ingombro reale del testo, mappato nel
        // frame in cui è dipinto, con quello della spina
        QRectF local;
        CachedTextLayout(&local);
        QRectF r = QRectF(data->my_line.p1(), data->my_line.p2()).normalized()
                 | TextFrame(data).mapRect(local);
        float m = data->pen.widthF() + handle_size;
        return r.adjusted(-m, -m, m, m);
    }
    if(data->stick_type == StickData::VECTOR){
        // the shapes (control points included), the anchors' handles and the next-segment
        // preview, plus the spine; a margin for the thickest pen and the anchor squares
        const QTransform t = data->PolygonTransform();
        QPolygonF points;
        points << data->my_line.p1() << data->my_line.p2();
        float m = data->pen.widthF() + handle_size;
        for(const VectorShape &shape : data->vector_shapes){
            for(const VectorNode &node : shape.nodes)
                points << t.map(node.pos) << t.map(node.pos + node.in_handle)
                       << t.map(node.pos + node.out_handle);
            m = qMax(m, float(shape.pen.widthF()) + handle_size);
        }
        if(vector_preview_active)
            points << vector_preview_point;
        return points.boundingRect().adjusted(-m, -m, m, m);
    }
    if(data->stick_type == StickData::POLYGON || data->stick_type == StickData::MULTILINE){
        // i vertici possono estendersi ben oltre il cerchio della linea base: unisci i
        // due estenti e lascia un margine per penna (o larghezza massima dei vertici)
        // e quadratini dei vertici
        QRectF line_rect(data->my_line.p1(), data->my_line.p2());
        QRectF r = line_rect.normalized() | ScenePolygon().boundingRect();
        float m = data->pen.widthF() + handle_size;
        for(float w : data->vertex_widths)
            m = qMax(m, 2*w + handle_size); // lo spigolo vivo arriva fino a 2 larghezze (tetto del miter in paint())
        return r.adjusted(-m, -m, m, m);
    }
    // gli altri tipi: l'ingombro della forma senza Stick Transform, unito alla sua immagine
    // attraverso la trasformazione (la spina, con maniglie ed evidenziazione, resta dov'è).
    // TEXT, POLYGON e MULTILINE sopra la includono già, perché passano da ShapeFrame()
    QRectF r = UntransformedBr();
    r |= data->SceneStickTransform().mapRect(r);
    if(data->stick_type == StickData::FREEHAND && !data->morph_vertices.isEmpty()){
        // Circles: skinned pixels never leave the grid plus the influence discs, and the overlay sits
        // on them. Bones: every pixel follows some bone, so the grid through each bone's transform
        QPolygonF points;
        for(const MorphVertex &v : data->morph_vertices)
            points << v.rest << v.pos;
        QRectF reach = MorphBounds(data->morph_vertices) | points.boundingRect();
        if(data->morph_binding == MorphBinding::Bones)
            reach |= MorphBonesReach(data->morph_vertices, QRectF(QPointF(0, 0), data->FreehandGrid()));
        const float m = handle_size;
        r |= FreehandGridToScene().mapRect(reach).adjusted(-m, -m, m, m);
    }
    return r;
}

/// @details The bounding rect of the radius-based types (images, shapes, LINE) before the Stick
/// Transform moves them: what ConstructBr() always returned for them.
QRectF StickGraphicsItem::UntransformedBr()
{
    if((data->IsImageType() || data->stick_type == StickData::CIRCLE||data->stick_type ==StickData::RECT || data->stick_type == StickData::TRAPEZOID || data->stick_type == StickData::TAPER ) && data->my_line.length()>0)
    {
        float d = 0;

        if(data->IsImageType() ){
            QSizeF scaled = CalcImgSize();
            d = sqrt(pow(scaled.width(),2)+pow(scaled.height(),2));
            // l'immagine è centrata su p1 + img_offset: senza contare l'offset (grande per un
            // freehand dipinto lontano dal 1° click) il bounding rect, centrato su p1, la
            // taglierebbe. Aggiungi la lunghezza dell'offset al raggio così resta coperta
            d += sqrt(pow(data->img_offset.x(),2)+pow(data->img_offset.y(),2));
        }
        else if(data->stick_type !=StickData::CIRCLE){
            d = sqrt(pow(data->img_w_scale,2)+pow(data->my_line.length()+2*data->img_h_scale,2));
        }
        else{
            d = sqrt(pow(2*data->my_line.length()*data->img_w_scale,2)+pow(data->my_line.length()*data->img_h_scale,2));
        }
        return  QRectF(QPointF                                                      // Upper left corner of rect =
                       (data->my_line.p1().x()-d, //           line center X shifted by minus half line length
                        data->my_line.p1().y()-d), //          line center Y shifted by minus half line length (pushing top left)
                       QPointF(data->my_line.p1().x()+d, // bottom right corner =
                               data->my_line.p1().y()+d));
    }else
    {
        // il bounding rect sarà il bounding rect del CERCHIO di cui la linea dello stick è il RAGGIO! Questo per evitare che
        // l'immagine sia tagliata (in qualsiasi direzione)
        return  QRectF(QPointF                                                      // Upper left corner of rect =
                       (0.5*(data->my_line.p1().x()+data->my_line.p2().x())-data->my_line.length()*0.5, //  line center X shifted by minus half line length
                        0.5*(data->my_line.p1().y()+data->my_line.p2().y())-data->my_line.length()*0.5), // line center Y shifted by minus half line length (pushing top left)
                       QPointF(0.5*(data->my_line.p1().x()+data->my_line.p2().x())+data->my_line.length()*0.5, // bottom right corner =
                               0.5*(data->my_line.p1().y()+data->my_line.p2().y())+data->my_line.length()*0.5));     // line center shifted by adding half line length (pushing bottom right)
    }
}
//funzione per aggiornare il rettangolo di Refresh del disegno della scena per l'item grafico
QRectF StickGraphicsItem::UpdateBr(int mode)
{
    qreal oldP1x;
    qreal oldP1y;
    qreal oldP2x;
    qreal oldP2y;
    qreal newP1x;
    qreal newP1y;
    qreal newP2x;
    qreal newP2y;
    qreal fP1x;
    qreal fP1y;
    qreal fP2x;
    qreal fP2y;
    QRectF newBr = ConstructBr();
    // (il marcatore IK non si dipinge più in questo item, quindi il suo ingombro non va
    // più unito qui — vedi MyView::drawForeground())

    // 1 Assicurati che a seconda della direzione della linea, il rettangolo abbia come P1 il punto più in alto a sx
    //      e come P2 il punto più in basso a destra
    newBr.setX(newBr.x()-data->pen.width()-handle_size);newBr.setY(newBr.y()-data->pen.width()-handle_size); // TODO padding proporzionale alla dimensione della Penna
    newBr.setWidth(newBr.width()+data->pen.width()+handle_size);
    newBr.setHeight(newBr.height()+data->pen.width()+handle_size);
    this->br.getCoords(&oldP1x,&oldP1y,&oldP2x,&oldP2y);
    // Se stiamo muovendo l'oggetto, teniamo conto anche del precedente bounding rect, e li fondiamo
    // per creare un bounding rect che contenga sia quello nuovo che quello vecchio così da non generare ghosting
    if(mode == 1)
    {
        newBr.getCoords(&newP1x,&newP1y,&newP2x,&newP2y);
        if(oldP1x<=newP1x)
        {
            fP1x = oldP1x;
        }
        else
        {
            fP1x = newP1x;
        }

        if(oldP1y<=newP1y)
        {
            fP1y = oldP1y;
        }
        else
        {
            fP1y = newP1y;
        }

        if(oldP2x>=newP2x)
        {
            fP2x = oldP2x;
        }
        else
        {
            fP2x = newP2x;
        }

        if(oldP2y>=newP2y)
        {
            fP2y = oldP2y;
        }
        else
        {
            fP2y = newP2y;
        }

        newBr = QRectF(QPointF(fP1x,fP1y),QPointF(fP2x,fP2y));
    }

    return newBr;

}
//lo stick misura l'angolo effettivo dell'oggetto linea rispetto al piano di disegno
void StickGraphicsItem::CalcAngle()
{
    angle_buffer = data->my_line.angle();
}

//aggiorna la linea dello stick
void StickGraphicsItem::SetLine(QLineF* line)
{
    data->my_line = *line;
}
void StickGraphicsItem::Refresh(int mode)
{
    prepareGeometryChange();    // this call is needed to leave no trails and avoid ghosting while manipulating and drawing!
    // the shape layers share this view's bounding rect, so they announce the change with it
    SyncShapeLayers();
    for(VectorShapeLayerItem *layer : shape_layers)
        layer->OwnerGeometryChanging();
    br = UpdateBr(mode);
    CalcAngle();
    SyncCacheMode();
    // a canvas stick refreshed: the current frame may have changed, even through a path that
    // skipped the undo stack (MyView::MoveToFrame() then re-renders its ghost and thumbnails)
    if(V != nullptr && scene() != nullptr && scene() == V->scene())
        V->edit_serial++;
    update();
    for(VectorShapeLayerItem *layer : shape_layers)
        layer->update();
}
//comando per cambiare la rotazione di uno stick
void StickGraphicsItem::Rotate(QPointF *point)
{

    //step 1 calcola l'angolo con alpha = atan2(dx/dy)
    int dx = static_cast<int>(data->my_line.p1().x()-point->x());
    int dy = static_cast<int>(-data->my_line.p1().y()+point->y());
    float DX, DY = 0;
    float angle         = atan2(dx,dy)*180/M_PI;
    bool traslationOnly = false;
    //setta il pivot dello stick
    //progettiamo lóffset degli stick figlio
    QPointF oldEndPos   = data->my_line.p2();
    // lo stick punta al cursore che lo trascina
    //calcola se stiamo lavorando con l'origine del master stick
    if(this->IsMaster() &&
            QLineF(*point,data->my_line.p1()).length()<QLineF(*point,data->my_line.p2()).length()) // se la selezione è più prossima all'orgine che al secondo punto
    {
        oldEndPos   = data->my_line.p1();
        DX = oldEndPos.x()-point->x(); //opera una traslazione
        DY = oldEndPos.y()-point->y();
        data->my_line.translate(-DX,-DY);
        traslationOnly = true;
    }
    else
    {
        data->my_line.setAngle(-angle-90);
    }
    Refresh(1);
    for(int i= 0; i<data->children.length();i++)
    {
        StickData* child = data->children[i];
        if(traslationOnly){ // inc aso di sola traslazione dello stick non ricalcolare DX e DY
            child->my_line.translate(-DX,-DY);
        }
        // se non è uno stepchild oppure lo è ma stai ruotando uno stepchild a sua volta
        else if( (child->stepchild == false) || (data->stepchild == true && child->stepchild == true)) // dall'altra estremità del master non spostare gli stick quando il master è ruotato
        {
            //effettua la traslazione dovuta alla rotazione dell'estremo libero
            DX = oldEndPos.x()-data->my_line.p2().x();
            DY = oldEndPos.y()-data->my_line.p2().y();
            child->my_line.translate(-DX,-DY);
        }
        if(child->view)
            child->view->Refresh(1);
    }
    if((data->IsImageType() ||data->stick_type == StickData::CIRCLE|| data->stick_type == StickData::RECT || data->stick_type == StickData::TAPER || data->stick_type == StickData::TRAPEZOID || data->stick_type == StickData::POLYGON || data->stick_type == StickData::MULTILINE || data->stick_type == StickData::TEXT || data->stick_type == StickData::VECTOR) && !traslationOnly){
        data->img_angle = angle;
    }

}
// funzione usata per fare le rotazioni dei singoli stick in modalità stickfigure rotation
// angle è il delta di quanto lo vogliamo ruotare
void StickGraphicsItem::Rotate(float angle){
    // l'angolo viene settato, quindi in realtà andiamo ad aggiungere un delta
    angle = angle_buffer2+angle;
    QPointF oldEndPos = data->my_line.p2();
    data->my_line.setAngle(angle);
    float DX = 0;
    float DY = 0;
    DX = oldEndPos.x()-data->my_line.p2().x(); //traslazione dei nodi figli
    DY = oldEndPos.y()-data->my_line.p2().y();
    Refresh(1);
    for(int i= 0; i<data->children.length();i++)
    {
        StickData* child = data->children[i];
        // se non è uno stepchild oppure lo è ma stai ruotando uno stepchild a sua volta
        if( (child->stepchild == false) || (data->stepchild == true && child->stepchild == true)) // dall'altra estremità del master non spostare gli stick quando il master è ruotato
        {
            //effettua la traslazione dovuta alla rotazione dell'estremo libero
            child->my_line.translate(-DX,-DY);
        }
        if(child->view)
            child->view->Refresh(1);
    }
    if(data->IsImageType() ||data->stick_type == StickData::CIRCLE|| data->stick_type == StickData::TRAPEZOID || data->stick_type == StickData::TAPER || data->stick_type == StickData::RECT || data->stick_type == StickData::POLYGON || data->stick_type == StickData::MULTILINE || data->stick_type == StickData::TEXT || data->stick_type == StickData::VECTOR){
        data->img_angle = -angle-90;
    }
}
// this freely elongates sticks
void StickGraphicsItem::Manipulate(QPointF *point, bool rigid_children)
{
    const QPointF moved_by = *point - data->my_line.p2();
    // set the new point
    data->my_line.setP2(*point);
    for(int i= 0; i<data->children.length();i++)
    {
        StickData* child = data->children[i];
        if(child->stepchild && this->IsMaster())
            continue; // a master's stepchildren hang from P1, which doesn't move
        if(rigid_children){
            // children holds every descendant: all of them shift with the free end, unturned
            child->my_line.translate(moved_by);
            if(child->view)
                child->view->Refresh(0);
            continue;
        }
        //effettua la traslazione dovuta alla manipolazione dell'estremo libero
        if(child->parent == data){
            QPointF pfBuf = child->my_line.p2();
            child->my_line = QLineF(*point,pfBuf);
            if(child->IsImageType() || child->stick_type == StickData::RECT
                    || child->stick_type == StickData::TRAPEZOID || child->stick_type == StickData::TAPER
                    || child->stick_type == StickData::POLYGON || child->stick_type == StickData::MULTILINE
                    || child->stick_type == StickData::TEXT || child->stick_type == StickData::VECTOR){
                child->img_angle = -atan2(child->my_line.dx(),child->my_line.dy())*180/M_PI;
            }
            if(child->view)
                child->view->Refresh(0);
        }

    }
    // se stiamo con un immagine ruotala anche
    if(data->IsImageType() || data->stick_type == StickData::RECT
            || data->stick_type == StickData::TRAPEZOID || data->stick_type == StickData::TAPER|| data->stick_type == StickData::CIRCLE
            || data->stick_type == StickData::POLYGON || data->stick_type == StickData::MULTILINE
            || data->stick_type == StickData::TEXT || data->stick_type == StickData::VECTOR){
        data->img_angle= -atan2(data->my_line.dx(),data->my_line.dy())*180/M_PI;
    }
    Refresh(0);
}

bool StickGraphicsItem::IsMaster() const
{
    if(this->my_stick_figure != nullptr)
        return this->my_stick_figure->master_stick == data;
    return false;
}
/// @details Shared predicate of the vertex-editing helpers: POLYGON and MULTILINE are
/// the two stick types whose extra vertices live in polygon_points.
static bool HasEditableVertices(const StickData *data)
{
    return data->stick_type == StickData::POLYGON || data->stick_type == StickData::MULTILINE;
}

/// @details The virtual vertex chain both tools edit: a POLYGON's vertices are all in
/// polygon_points; a MULTILINE brackets its interior vertices with my_line's own ends.
QPolygonF StickGraphicsItem::SceneVertices() const
{
    QPolygonF verts;
    if(!HasEditableVertices(data)) return verts;
    QTransform t = data->PolygonTransform();
    // gli estremi DISEGNATI: con una Stick Transform non coincidono più con quelli della spina
    QLineF spine = data->DrawnLine();
    if(data->stick_type == StickData::MULTILINE)
        verts << spine.p1();
    for(const QPointF &pt : data->polygon_points)
        verts << t.map(pt);
    if(data->stick_type == StickData::MULTILINE)
        verts << spine.p2();
    return verts;
}

/// @details Re-anchors a MULTILINE's local frame on new endpoints: interior vertices
/// are captured in scene coordinates through the OLD transform, the line/angle are
/// replaced, then the vertices are re-normalized through the NEW transform — so an
/// endpoint edit never drags the rest of the path along.
void StickGraphicsItem::RebuildMultilineFrame(const QPointF &new_p1, const QPointF &new_p2)
{
    QPolygonF verts = SceneVertices();
    verts.first() = new_p1;
    verts.last() = new_p2;
    SetMultilineVertices(verts);
}

/// @details The one place a MULTILINE's frame is rebuilt from scene positions: my_line and
/// img_angle first (from the DRAWN endpoints, so through the Stick Transform's inverse), then
/// the interior normalized through the NEW transform.
void StickGraphicsItem::SetMultilineVertices(const QPolygonF &scene_verts)
{
    data->SetDrawnLine(QLineF(scene_verts.first(), scene_verts.last()));
    QTransform inverse = data->PolygonTransform().inverted();
    data->polygon_points.clear();
    for(int i = 1; i < scene_verts.size() - 1; i++)
        data->polygon_points.append(inverse.map(scene_verts[i]));
}

/// @details Converts the click to normalized local coordinates through
/// StickData::PolygonTransform() (the same transform paint() draws with), then inserts.
/// For a MULTILINE the index is virtual and clamped to the interior range (endpoints
/// are my_line's, only AppendMultilineVertex()/EditPolygonPoint() move those), and the
/// parallel width/curvature lists get a matching entry (width interpolating the
/// neighbors). Insertion shifts every following index: the caller-side selection set
/// and preview index are the caller's responsibility.
bool StickGraphicsItem::AddPolygonPoint(const QPointF &scene_point, int insert_idx)
{
    if(!HasEditableVertices(data)) return false;
    if(data->stick_type == StickData::MULTILINE){
        // indice virtuale: gli interni occupano 1..count(); default in coda agli interni
        if(insert_idx < 1 || insert_idx > data->polygon_points.length() + 1)
            insert_idx = data->polygon_points.length() + 1;
        // il nuovo vertice spezza il lato genitore->insert_idx: prende il genitore di quel
        // vertice, che a sua volta pende dal nuovo (letto PRIMA di toccare polygon_points).
        // Il giunto lo copia dal vertice del lato in cui cade
        QList<qint32> caps = data->MultilineCaps();
        caps.insert(insert_idx, caps[insert_idx]);
        QList<qint32> parents = data->MultilineParents();
        qint32 up = parents[insert_idx];
        for(qint32 &p : parents)
            if(p >= insert_idx) p++;
        parents.insert(insert_idx, up >= insert_idx ? up + 1 : up);
        parents[insert_idx + 1] = insert_idx;
        data->vertex_parents = parents;
        data->polygon_points.insert(insert_idx - 1,
                                    data->PolygonTransform().inverted().map(scene_point));
        float width_before = data->vertex_widths.value(up, data->pen.widthF());
        float width_after  = data->vertex_widths.value(insert_idx, data->pen.widthF());
        data->vertex_widths.insert(qMin(insert_idx, (int)data->vertex_widths.length()),
                                   (width_before + width_after) / 2);
        data->vertex_curvatures.insert(qMin(insert_idx, (int)data->vertex_curvatures.length()), 0.0f);
        data->vertex_caps = caps;
    }
    else{
        if(insert_idx < 0 || insert_idx > data->polygon_points.length())
            insert_idx = data->polygon_points.length();
        data->polygon_points.insert(insert_idx, data->PolygonTransform().inverted().map(scene_point));
        // mantieni allineata la lista curvature (i vertici importati possono non averla)
        while(data->vertex_curvatures.length() < data->polygon_points.length() - 1)
            data->vertex_curvatures.append(0.0f);
        data->vertex_curvatures.insert(qMin(insert_idx, (int)data->vertex_curvatures.length()), 0.0f);
    }
    Refresh(1);
    return true;
}

/// @details MULTILINE drawing: each click extends the path — the old free end becomes
/// an interior vertex (keeping its width and cap) and the click becomes the new my_line.p2().
bool StickGraphicsItem::AppendMultilineVertex(const QPointF &scene_point, qint32 cap)
{
    if(data->stick_type != StickData::MULTILINE) return false;
    QList<qint32> caps = data->MultilineCaps();
    caps.append(cap);
    data->vertex_caps = caps;
    // il vecchio estremo diventa interno senza cambiare indice; il nuovo P2 pende da lui
    QList<qint32> parents = data->MultilineParents();
    parents.append(parents.length() - 1);
    data->vertex_parents = parents;
    QPolygonF verts = SceneVertices();
    verts << scene_point;
    SetMultilineVertices(verts);
    // il nuovo estremo eredita larghezza dall'estremo precedente, curvatura zero
    data->vertex_widths.append(data->vertex_widths.value(data->vertex_widths.length() - 1,
                                                         data->pen.widthF()));
    data->vertex_curvatures.append(0.0f);
    Refresh(1);
    return true;
}

/// @details The branch vertex goes at the END of the interior (just before P2), so only P2
/// shifts by one: every index below it — including a branch tip a drawing session keeps
/// extending — stays valid. Width inherited from the vertex it hangs from, curvature zero.
/// Every vertex a branch involves — the new one and the one it hangs from — is made round
/// (spec): a sharp corner where a branch forks off is exactly what produces spikes.
int StickGraphicsItem::BranchMultilineVertex(int from_idx, const QPointF &scene_point)
{
    if(data->stick_type != StickData::MULTILINE) return -1;
    QList<qint32> caps = data->MultilineCaps();
    QList<qint32> parents = data->MultilineParents();
    int last = parents.length() - 1; // P2
    if(from_idx < 0 || from_idx >= last) return -1;
    caps[from_idx] = StickData::CAP_ROUND;
    caps.insert(last, StickData::CAP_ROUND);
    data->vertex_caps = caps;
    for(qint32 &p : parents)
        if(p >= last) p++; // solo i figli di P2
    parents.insert(last, from_idx);
    data->vertex_parents = parents;
    data->polygon_points.append(data->PolygonTransform().inverted().map(scene_point));
    float w = data->vertex_widths.value(from_idx, data->pen.widthF());
    data->vertex_widths.insert(qMin(last, (int)data->vertex_widths.length()), w);
    data->vertex_curvatures.insert(qMin(last, (int)data->vertex_curvatures.length()), 0.0f);
    Refresh(1);
    return last;
}

/// @details Nearest-vertex lookup in scene units, so the caller can compare the
/// returned distance against a zoom-aware pick radius without knowing the local frame.
/// Returns a VIRTUAL index (MULTILINE endpoints included).
int StickGraphicsItem::SelectPolygonPoint(const QPointF &scene_pos, float *min_dist_out)
{
    QPolygonF verts = SceneVertices();
    if(verts.isEmpty()) return -1;

    int chosen_idx = 0;
    float min_dist = QLineF(scene_pos, verts[0]).length();
    for(int idx = 1; idx < verts.length(); idx++){
        float current_dist = QLineF(scene_pos, verts[idx]).length();
        if(current_dist < min_dist){
            min_dist = current_dist;
            chosen_idx = idx;
        }
    }
    if(min_dist_out)
        *min_dist_out = min_dist;
    return chosen_idx;
}

/// @details Moves a vertex to a scene position (mapped back to normalized local
/// coords). A MULTILINE endpoint move rebuilds the local frame instead, keeping every
/// other vertex fixed in the scene.
bool StickGraphicsItem::EditPolygonPoint(int index, const QPointF &scene_pos)
{
    if(!HasEditableVertices(data)) return false;
    if(data->stick_type == StickData::MULTILINE){
        int last = data->polygon_points.length() + 1;
        if(index < 0 || index > last) return false;
        // l'altro estremo resta dov'è DISEGNATO (con una Stick Transform non è quello della spina)
        if(index == 0)
            RebuildMultilineFrame(scene_pos, data->DrawnLine().p2());
        else if(index == last)
            RebuildMultilineFrame(data->DrawnLine().p1(), scene_pos);
        else
            data->polygon_points[index - 1] = data->PolygonTransform().inverted().map(scene_pos);
    }
    else{
        if(index < 0 || index >= data->polygon_points.length()) return false;
        data->polygon_points[index] = data->PolygonTransform().inverted().map(scene_pos);
    }
    Refresh(1);
    return true;
}

/// @details Removes a vertex. A MULTILINE vertex takes every branch growing out of it
/// along (the rest of its own branch, the branches it is the origin of, theirs in turn):
/// only the main line closes up over a removed vertex, and removing an endpoint promotes
/// its neighbor on the main line to being the new P1/P2. Returns false, removing nothing,
/// when fewer than 2 vertices would be left — MyView then deletes the whole stick. Keeps
/// the selection set consistent by remapping (MULTILINE) or shifting (POLYGON) the
/// surviving indices.
bool StickGraphicsItem::DeletePolygonPoint(int index)
{
    if(!HasEditableVertices(data)) return false;
    if(data->stick_type == StickData::MULTILINE){
        QPolygonF verts = SceneVertices();
        QList<qint32> parents = data->MultilineParents();
        int n = verts.length(), last = n - 1;
        if(index < 0 || index > last) return false;
        // 1) cosa sparisce: il vertice e tutto ciò che ne discende FUORI dalla linea
        //    principale (P2 e i suoi antenati), cioè ogni ramo che ha origine da lui — e i
        //    rami dei rami. La linea principale oltre il vertice resta
        QVector<bool> on_main(n, false);
        for(int v = last; v >= 0; v = parents[v])
            on_main[v] = true;
        QVector<bool> removed(n, false);
        int left = n;
        for(int u = 0; u < n; u++){
            int up = u;
            if(u != index){
                if(on_main[u]) continue;
                up = parents[u];
                while(up != index && !on_main[up])
                    up = parents[up];
            }
            if(up == index){
                removed[u] = true;
                left--;
            }
        }
        if(left < 2) return false; // resterebbe un vertice solo: ci pensa il chiamante (cancella lo stick)
        // 2) la linea principale si richiude sopra il vertice: il suo figlio sulla linea si
        //    riattacca a un "hub" — il genitore, o per P1 quel figlio stesso, che diventa la radice
        int hub = parents[index];
        if(index == 0){
            hub = last;
            while(parents[hub] != 0)
                hub = parents[hub];
        }
        for(int i = 0; i < n; i++)
            if(parents[i] == index && !removed[i] && i != hub)
                parents[i] = hub;
        if(index == 0)
            parents[hub] = -1;
        // 3) l'estremo tolto passa all'hub; se così P1 e P2 coincidessero (linea principale
        //    di un solo lato, con rami appesi), l'estremo va al vertice rimasto di indice più alto
        int new_p1 = index == 0 ? hub : 0;
        int new_p2 = index == last ? hub : last;
        if(new_p1 == new_p2){
            int other = last;
            while(removed[other] || other == hub)
                other--;
            (index == 0 ? new_p1 : new_p2) = other;
        }
        parents = StickData::ReRootTree(parents, new_p1);
        // 4) nuovo ordine: P1, gli altri nell'ordine attuale, P2; liste parallele al seguito
        QList<int> order;
        order << new_p1;
        for(int i = 0; i < n; i++)
            if(!removed[i] && i != new_p1 && i != new_p2)
                order << i;
        order << new_p2;
        QVector<int> new_of(n, -1);
        for(int k = 0; k < order.length(); k++)
            new_of[order[k]] = k;
        QList<qint32> caps = data->MultilineCaps();
        QPolygonF new_verts;
        QList<float> widths, curvatures;
        QList<qint32> new_parents, new_caps;
        for(int old : order){
            new_verts << verts[old];
            widths << data->vertex_widths.value(old, data->pen.widthF());
            curvatures << data->vertex_curvatures.value(old, 0.0f);
            new_parents << (parents[old] < 0 ? -1 : new_of[parents[old]]);
            new_caps << caps[old];
        }
        data->vertex_widths = widths;
        data->vertex_curvatures = curvatures;
        data->vertex_parents = new_parents;
        data->vertex_caps = new_caps;
        SetMultilineVertices(new_verts);
        QSet<int> remapped;
        for(int idx : selected_vertices)
            if(idx >= 0 && idx < n && new_of[idx] >= 0)
                remapped.insert(new_of[idx]);
        selected_vertices = remapped;
        Refresh(1);
        return true;
    }
    else{
        if(index < 0 || index >= data->polygon_points.length()) return false;
        data->polygon_points.removeAt(index);
        if(index < data->vertex_curvatures.length())
            data->vertex_curvatures.removeAt(index);
    }
    QSet<int> shifted;
    for(int idx : selected_vertices){
        if(idx == index) continue;
        shifted.insert(idx > index ? idx - 1 : idx);
    }
    selected_vertices = shifted;
    Refresh(1);
    return true;
}

/// @details Distance from a scene point to a segment (perpendicular foot clamped to the
/// segment's ends) — QLineF has no point-distance helper of its own.
static float DistanceFromSegment(const QPointF &p, const QPointF &a, const QPointF &b)
{
    QPointF ab = b - a;
    float len2 = ab.x()*ab.x() + ab.y()*ab.y();
    if(len2 < 1e-9f)
        return QLineF(p, a).length();
    float u = ((p.x()-a.x())*ab.x() + (p.y()-a.y())*ab.y()) / len2;
    u = qBound(0.0f, u, 1.0f);
    return QLineF(p, a + u*ab).length();
}

/// @details Walks every edge of the vertex chain (POLYGON: closing edge included;
/// MULTILINE: open chain) and returns the VIRTUAL insertion index that puts a new
/// vertex on the nearest one: edge i→i+1 inserts at i+1. Below 2 vertices there is no
/// edge, so the new vertex simply appends.
int StickGraphicsItem::NearestEdgeInsertIndex(const QPointF &scene_pos, float *dist_out)
{
    if(!HasEditableVertices(data)) return -1;
    QPolygonF verts = SceneVertices();
    int n = verts.length();
    if(n < 2){
        if(dist_out) *dist_out = 0;
        return n;
    }
    int best_idx = n;
    float best_dist = -1;
    if(data->stick_type == StickData::MULTILINE){
        // i lati di una multilinea sono le coppie (genitore, figlio) del suo albero
        QList<qint32> parents = data->MultilineParents();
        for(int i = 1; i < n; i++){
            float d = DistanceFromSegment(scene_pos, verts[parents[i]], verts[i]);
            if(best_dist < 0 || d < best_dist){
                best_dist = d;
                best_idx = i;
            }
        }
    }
    else{
        for(int i = 0; i < n; i++){ // anche il lato di chiusura
            float d = DistanceFromSegment(scene_pos, verts[i], verts[(i+1) % n]);
            if(best_dist < 0 || d < best_dist){
                best_dist = d;
                best_idx = i+1;
            }
        }
    }
    if(dist_out)
        *dist_out = best_dist;
    return best_idx;
}

/// @details The preview vertex is pure view state: it lives on this item, never on
/// StickData, so undo snapshots and saves taken mid-gesture can't capture it. The
/// index is virtual; a MULTILINE drawing session passes one past the last vertex (the
/// next click extends the path).
void StickGraphicsItem::SetPolygonPreview(const QPointF &scene_pos, int insert_idx, int preview_parent,
                                          qint32 preview_cap)
{
    poly_preview_cap = preview_cap;
    if(!HasEditableVertices(data)) return;
    poly_preview_active = true;
    int n = SceneVertices().length();
    // la multilinea non inserisce l'anteprima a metà: la appende e la fa pendere da
    // preview_parent (P2 di default), così il paint la tratta come un vertice dell'albero
    bool multiline = data->stick_type == StickData::MULTILINE;
    poly_preview_idx = multiline ? n : qBound(0, insert_idx, n);
    poly_preview_parent = (multiline && preview_parent >= 0 && preview_parent < n) ? preview_parent : n - 1;
    poly_preview_point = data->PolygonTransform().inverted().map(scene_pos);
    Refresh(1);
}

void StickGraphicsItem::ClearPolygonPreview()
{
    if(!poly_preview_active) return;
    poly_preview_active = false;
    Refresh(1);
}

/// @details Scene-coordinate vertex chain used by paint() and ConstructBr(); includes
/// the preview vertex so the shape the user sees while placing a point is the shape
/// they get on click.
QPolygonF StickGraphicsItem::ScenePolygon() const
{
    QPolygonF poly = SceneVertices();
    // la multilinea tiene l'anteprima sempre in coda: è ciò su cui paint() costruisce il
    // genitore dell'anteprima, che non deve poter cadere a metà dell'albero
    int at = data->stick_type == StickData::MULTILINE ? poly.length()
                                                      : qBound(0, poly_preview_idx, (int)poly.length());
    if(poly_preview_active && HasEditableVertices(data))
        poly.insert(at, data->PolygonTransform().map(poly_preview_point));
    return poly;
}

// è stato rilasciato il mouse termina la rotazione
void StickGraphicsItem::EndRotation()
{
    // refresha con l'opzione di ridimensionare i box
    Refresh(0);
    // anche per tutti i children
    for(int i= 0; i<data->children.length();i++)
    {
        if(data->children[i]->view)
            data->children[i]->view->Refresh(0);
    }
}
void StickGraphicsItem::Scale(float scale_factor){
    QPointF oldEndPos = data->my_line.p2();
    float true_scale = scale_buffer*scale_factor;
    float DX = 0;
    float DY = 0;
    // the placement offsets are lengths too: unscaled, a drawing drifts away from its stick's origin.
    // Ratio to the current length, not scale_factor: a drag calls this repeatedly.
    const qreal old_len = data->my_line.length();
    if(old_len > 0){
        const qreal k = true_scale/old_len;
        data->img_offset *= k;
        data->local_xf.offset *= k;
        data->global_xf.offset *= k;
    }
    data->my_line.setLength(true_scale);
    DX = oldEndPos.x()-data->my_line.p2().x(); //traslazione dei nodi figli
    DY = oldEndPos.y()-data->my_line.p2().y();
    Refresh(1);
    float previous_factor = data->pen.widthF()/width_buffer;
    data->pen.setWidthF(width_buffer*scale_factor);
    // La MULTILINE non disegna con data->pen ma con lo spessore per-vertice vertex_widths:
    // senza scalarlo la spezzata cresce di forma ma resta spessa uguale (Group D bug 3).
    // Stessa normalizzazione incrementale di img_w_scale (il drag richiama Scale più volte).
    // Il POLYGON invece traccia il contorno con data->pen, già scalata sopra.
    if(data->stick_type == StickData::MULTILINE){
        for(float &w : data->vertex_widths)
            w = (w/previous_factor)*scale_factor;
    }
    // a VECTOR strokes each shape with its own pen: the same incremental scaling
    if(data->stick_type == StickData::VECTOR){
        for(VectorShape &shape : data->vector_shapes)
            shape.pen.setWidthF((shape.pen.widthF()/previous_factor)*scale_factor);
    }
    if(data->stick_type == StickData::RECT){
        data->img_w_scale = (data->img_w_scale/previous_factor)*scale_factor;
    }
    if(data->stick_type == StickData::TRAPEZOID || data->stick_type == StickData::TAPER){
        data->img_w_scale = (data->img_w_scale/previous_factor)*scale_factor;
        data->img_h_scale = (data->img_h_scale/previous_factor)*scale_factor;
    }
    for(int i= 0; i<data->children.length();i++)
    {
        StickData* child = data->children[i];
        // se non è uno stepchild oppure lo è ma stai ruotando uno stepchild a sua volta
        if( (child->stepchild == false) || (data->stepchild == true && child->stepchild == true)) // dall'altra estremità del master non spostare gli stick quando il master è ruotato
        {
            //effettua la traslazione dovuta alla rotazione dell'estremo libero
            child->my_line.translate(-DX,-DY);
            if(child->view)
                child->view->Refresh(1);
        }
    }
}
void SceneRemover(QGraphicsScene *scene_to_clear){
    QList<QGraphicsItem*> thingsOnScene = scene_to_clear->items( Qt::AscendingOrder);
    for(QGraphicsItem* i: thingsOnScene){
        // removing a stick view takes its shape layers along: they are no longer in the scene
        if(i != my_rect && i->scene() == scene_to_clear)
            scene_to_clear->removeItem(i);
    }
}

// getRegularPolygon() è stato eliminato nel safety sweep: mai chiamato da nessuno,
// e per giunta copriva solo mezzo giro (M_PI/n invece di 2*M_PI/n)
