#include "stickdata.h"
#include <cmath>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QPainter>
#include <QtMath>

/// @details Filled by operator>> when a TEXT stick names a font this system doesn't have;
/// emptied by MyView::ReportMissingTextFonts() after it has shown the prompt.
QStringList missing_text_fonts;

/// @details See stickdata.h. Cleared by every loader before it reads and by
/// MyView::ReportRejectedFile() after it has been shown.
QString file_load_error;

bool RejectNewerVersion(QDataStream &stream, const char *what, qint32 found, qint32 supported)
{
    if (found <= supported)
        return false;
    if (file_load_error.isEmpty())
        file_load_error = QCoreApplication::translate("FileVersion",
            "This file was saved by a newer version of SAM (%1 format version %2; this "
            "version reads up to %3). Update the program to open it.")
            .arg(QString::fromLatin1(what)).arg(found).arg(supported);
    stream.setStatus(QDataStream::ReadCorruptData);
    return true;
}

// ---------------------------------------------------------------------------------------
// Image sharing: one pixel buffer per distinct image, both in memory and in the file.
//
// A QImage is copy-on-write, so every in-memory duplication the app already does (Clone(),
// undo snapshots, copy/paste, inbetweens, render clones) is free and needs nothing. The two
// places that DO build independent buffers are the two ends of a file: operator>> decodes a
// fresh one per record, and operator<< encodes a fresh one per record. A picture, texture or
// brush tip repeated over N frames therefore cost N copies of itself in RAM and N in the
// file. The pool below fixes the first, the ImageTable the second.
// ---------------------------------------------------------------------------------------

/// Content key of an image. Hashed row by row rather than over bytesPerLine()*height so the
/// scanline PADDING — uninitialized, and 3 bytes per row on e.g. an Alpha8 tip of odd width —
/// cannot make two identical pictures hash differently and silently skip the sharing. The
/// format is part of the key because operator== treats two formats as different images.
static size_t ImageKey(const QImage &image)
{
    if (image.isNull())
        return 0;
    const int row_bytes = qMin(image.bytesPerLine(), (image.width() * image.depth() + 7) / 8);
    size_t key = qHash(image.width()) ^ (qHash(image.height()) << 1) ^ (size_t)image.format();
    for (int y = 0; y < image.height(); y++)
        key = qHashBits(image.constScanLine(y), row_bytes, key);
    return key;
}

/// @details Live only between the start of a load and ClearStickImagePool(). Holding the
/// QImages by value is what lets the sharing span records that are read minutes apart in a
/// big file; dropping them afterwards leaves the loaded StickDatas as the only owners.
static QHash<size_t, QImage> image_pool;

/// Replaces @p image with an identical one already seen during this load, so the two share
/// one buffer. The == check means a hash collision can only cost a missed sharing, never a
/// wrong picture.
static void PoolImage(QImage &image)
{
    if (image.isNull())
        return;
    const size_t key = ImageKey(image);
    const auto found = image_pool.constFind(key);
    if (found != image_pool.cend() && *found == image)
        image = *found;
    else
        image_pool.insert(key, image);
}

/// The same, for the texture hiding inside a QBrush — a pattern or image fill/stroke, which
/// QBrush's own stream operator decodes as an independent buffer just like an image stick.
/// setTextureImage() preserves the style and the transform (the texture's whole placement),
/// but it is re-set explicitly so this cannot quietly depend on that.
static void PoolBrushTexture(QBrush &brush)
{
    if (brush.style() != Qt::TexturePattern)
        return; // solid and gradient brushes have no pixels to share
    QImage texture = brush.textureImage();
    if (texture.isNull())
        return;
    PoolImage(texture);
    const QTransform placement = brush.transform();
    brush.setTextureImage(texture);
    brush.setTransform(placement);
}

/// The pen's paint is a QBrush too, and a textured stroke is as duplicated as a textured
/// fill. setBrush() rather than setColor(), which would replace the paint with a flat colour.
static void PoolPenTexture(QPen &pen)
{
    if (pen.brush().style() != Qt::TexturePattern)
        return;
    QBrush paint = pen.brush();
    PoolBrushTexture(paint);
    pen.setBrush(paint);
}

/// @details Drops the pool's own references; the images stay alive through whatever records
/// took them. Deliberately not called per record or per frame — the sharing must be able to
/// span the whole file, which is exactly the case (the same figure in every frame) it exists
/// for.
void ClearStickImagePool()
{
    image_pool.clear();
}

/// @details Deduplicates on the way in, so a table written from N identical pictures holds
/// one. The key is the same content hash the load-time pool uses, with the same == guard.
qint32 ImageTable::IndexFor(const QImage &image)
{
    const size_t key = ImageKey(image);
    const auto found = index_of.constFind(key);
    if (found != index_of.cend() && images.value(*found) == image)
        return *found;
    const qint32 index = (qint32)images.count();
    images.append(image);
    index_of.insert(key, index);
    return index;
}

/// @details Null while a record is written or read on its own (an undo snapshot, a clone, a
/// single-figure .stck): those inline their images exactly as they always have.
static ImageTable *active_image_table = nullptr;

ImageTable *InstallImageTable(ImageTable *table)
{
    ImageTable *previous = active_image_table;
    active_image_table = table;
    return previous;
}

/// One image field of a record: an index when a table is installed, the pixels themselves
/// otherwise. Both halves of every image field in operator<</operator>> go through this
/// pair, so the two cannot disagree about which of the two layouts is on disk.
static void WriteRecordImage(QDataStream &stream, const QImage &image)
{
    if (active_image_table != nullptr)
        stream << active_image_table->IndexFor(image);
    else
        stream << image;
}

static void ReadRecordImage(QDataStream &stream, QImage &image)
{
    if (active_image_table != nullptr) {
        qint32 index = -1;
        stream >> index;
        // l'indice viene dal file: su un file corrotto può puntare fuori dalla tabella
        image = active_image_table->images.value(index);
        return;
    }
    stream >> image;
    PoolImage(image);
}

/// A brush whose texture is in the table is written with a 1x1 placeholder in its place:
/// QBrush's own operator inlines whatever texture it is given, and there is no way to ask it
/// not to. Everything else about the brush — style, colour, and above all the transform that
/// IS the texture's scale/angle/offset — still travels through Qt's operator as before.
static void WriteRecordBrush(QDataStream &stream, const QBrush &brush)
{
    if (active_image_table == nullptr || brush.style() != Qt::TexturePattern) {
        stream << brush;
        return;
    }
    QBrush stripped = brush;
    QImage placeholder(1, 1, QImage::Format_ARGB32);
    placeholder.fill(Qt::transparent);
    const QTransform placement = brush.transform();
    stripped.setTextureImage(placeholder);
    stripped.setTransform(placement);
    stream << stripped;
    stream << active_image_table->IndexFor(brush.textureImage());
}

static void ReadRecordBrush(QDataStream &stream, QBrush &brush)
{
    stream >> brush;
    if (active_image_table == nullptr) {
        PoolBrushTexture(brush);
        return;
    }
    if (brush.style() != Qt::TexturePattern)
        return;
    qint32 index = -1;
    stream >> index;
    const QImage texture = active_image_table->images.value(index);
    if (texture.isNull())
        return; // file corrotto: meglio il placeholder che una texture nulla, che Qt rifiuta
    const QTransform placement = brush.transform();
    brush.setTextureImage(texture);
    brush.setTransform(placement);
}

/// The pen's paint is a QBrush and can be textured exactly like a fill, so it gets the same
/// placeholder treatment — around Qt's own QPen operator, which stays responsible for the
/// width, the dash pattern, the caps and everything else a pen carries.
static void WriteRecordPen(QDataStream &stream, const QPen &pen)
{
    if (active_image_table == nullptr || pen.brush().style() != Qt::TexturePattern) {
        stream << pen;
        return;
    }
    QBrush paint = pen.brush();
    QImage placeholder(1, 1, QImage::Format_ARGB32);
    placeholder.fill(Qt::transparent);
    const QTransform placement = paint.transform();
    paint.setTextureImage(placeholder);
    paint.setTransform(placement);
    QPen stripped = pen;
    stripped.setBrush(paint); // setBrush, non setColor: quest'ultima appiattirebbe la penna
    stream << stripped;
    stream << active_image_table->IndexFor(pen.brush().textureImage());
}

static void ReadRecordPen(QDataStream &stream, QPen &pen)
{
    stream >> pen;
    if (active_image_table == nullptr) {
        PoolPenTexture(pen);
        return;
    }
    if (pen.brush().style() != Qt::TexturePattern)
        return;
    qint32 index = -1;
    stream >> index;
    const QImage texture = active_image_table->images.value(index);
    if (texture.isNull())
        return;
    QBrush paint = pen.brush();
    const QTransform placement = paint.transform();
    paint.setTextureImage(texture);
    paint.setTransform(placement);
    pen.setBrush(paint);
}

/// @details The container's half: the distinct images, once each. Written before the frames
/// that index into it, because a QDataStream is read front to back and the records need it
/// as they are read — unlike the frame-name trailer, which nothing else depends on.
QDataStream &operator<<(QDataStream &stream, const ImageTable &table)
{
    stream << (qint32)table.images.count();
    for (const QImage &image : table.images)
        stream << image;
    return stream;
}

QDataStream &operator>>(QDataStream &stream, ImageTable &table)
{
    qint32 count = 0;
    stream >> count;
    // il conteggio viene dal file: senza questo controllo un file troncato o corrotto
    // farebbe allocare immagini finché la memoria regge, come per frameNum in Animation
    if (stream.status() != QDataStream::Ok || count < 0 || count > 100000)
        return stream;
    for (qint32 i = 0; i < count; i++) {
        QImage image;
        stream >> image;
        if (stream.status() != QDataStream::Ok)
            break; // tabella troncata: i record che la indicizzano leggeranno un'immagine nulla
        PoolImage(image); // la condivisione vale anche fra file caricati di seguito
        table.images.append(image);
    }
    return stream;
}

/**
 * @details All defaults live as in-class initializers in stickdata.h so they are visible
 * next to each field's documentation; the constructor has nothing left to do.
 */
StickData::StickData()
{
}

/**
 * @details Image ownership rule: a StickData owns the QImage copies in stick_img_list
 * (stick_img only points into that list). Freeing them here — unconditionally — replaces
 * the flag-guarded cleanup the legacy stick destructor needed, because a pure data
 * object has no widget or scene to protect.
 */
StickData::~StickData()
{
    qDeleteAll(stick_img_list);
    stick_img_list.clear();
}

/**
 * @details This is the in-memory replacement for the historical clone idiom
 * (serialize to a QBuffer, deserialize into the target). It copies exactly the field
 * set the stream operators handle, so both paths stay interchangeable while call sites
 * migrate. Images are duplicated so the copy never shares pixel buffers with the
 * source; stick_img is remapped onto the copied list entry.
 */
void StickData::CopyFrom(const StickData &source)
{
    version = source.version;
    stick_type = source.stick_type;
    is_linker = source.is_linker;
    frozen = source.frozen;
    z = source.z;
    stepchild = source.stepchild;
    my_line = source.my_line;
    parent_idx = source.parent_idx;
    pen = source.pen;
    brush = source.brush;
    brush_follows_stick = source.brush_follows_stick;
    texture_tiled = source.texture_tiled;
    stroke_brush = source.stroke_brush;
    order = source.order;
    img_angle = source.img_angle;
    img_w_scale = source.img_w_scale;
    img_h_scale = source.img_h_scale;
    img_angle_offset = source.img_angle_offset;
    img_offset = source.img_offset;
    local_xf = source.local_xf;
    global_xf = source.global_xf;
    hard_top = source.hard_top;
    hard_bottom = source.hard_bottom;
    polygon_points = source.polygon_points;
    vertex_widths = source.vertex_widths;
    vertex_curvatures = source.vertex_curvatures;
    vertex_parents = source.vertex_parents;
    vertex_caps = source.vertex_caps;
    vector_shapes = source.vector_shapes;
    vector_depth_enabled = source.vector_depth_enabled;
    freehand_layers = source.freehand_layers;
    freehand_grid = source.freehand_grid;
    morph_vertices = source.morph_vertices;
    morph_binding = source.morph_binding;
    text = source.text;
    text_font = source.text_font;
    text_align = source.text_align;
    text_line_spacing = source.text_line_spacing;
    text_v_stretch = source.text_v_stretch;
    text_word_wrap = source.text_word_wrap;
    ik_role = source.ik_role;
    ik_start_idx = source.ik_start_idx;
    ik_target_idx = source.ik_target_idx;
    // ik_start/ik_target NON copiati: puntatori non posseduti, come parent/children —
    // difesa in profondità: azzerali esplicitamente nel caso il target di CopyFrom non
    // sia appena costruito, così non trapelano i puntatori di un uso precedente
    ik_start = nullptr;
    ik_target = nullptr;

    // difesa in profondità come in operator>>: oggi il target è sempre appena costruito,
    // ma un riuso futuro non deve far trapelare le immagini precedenti
    qDeleteAll(stick_img_list);
    stick_img_list.clear();
    img_name_list = source.img_name_list;
    stick_img = nullptr;
    for (QImage *image : source.stick_img_list) {
        QImage *copy = new QImage(*image);
        stick_img_list.append(copy);
        if (image == source.stick_img)
            stick_img = copy;
    }
    variations.CopyFrom(source.variations);
}

/// @details The one way an IMAGE gets its picture since variations replaced the image list
/// (DrawCmd(), ConvertStick(), the Variations tab's Add).
void StickData::SetSingleImage(const QImage &image, const QString &name)
{
    qDeleteAll(stick_img_list);
    stick_img_list = { new QImage(image) };
    img_name_list = { name };
    stick_img = stick_img_list[0];
}

/// @brief The direction the stick's line is measured from in a variation: the parent's line
///        (QLineF::angle(), degrees counter-clockwise), or 0 for the master.
static qreal VariationReferenceAngle(const StickData &stick)
{
    return stick.parent ? stick.parent->my_line.angle() : 0;
}

/// @details Clone() copies the image list as copy-on-write QImages, so a snapshot costs no pixels.
StickData *CaptureVariation(const StickData &live)
{
    StickData *snapshot = live.Clone();
    QLineF relative(QPointF(0, 0), live.my_line.p2() - live.my_line.p1());
    relative.setAngle(relative.angle() - VariationReferenceAngle(live));
    snapshot->my_line = relative;
    return snapshot;
}

/// @details The kept fields are the ones that place the stick in its figure and frame rather than
/// describe it; CopyFrom() overwrites everything, so they are saved and put back. The descendant
/// rule is Manipulate()'s rigid one, decided per branch: a descendant moves unless the child of
/// @p live it hangs through is a stepchild (that one hangs from P1, which does not move).
void RestoreVariation(StickData &live, const StickData &snapshot)
{
    const QLineF old_line = live.my_line;
    const qreal z = live.z;
    const bool stepchild = live.stepchild;
    const bool is_linker = live.is_linker;
    const qint32 parent_idx = live.parent_idx;
    const qint32 order = live.order;
    const qint32 ik_role = live.ik_role;
    const qint32 ik_start_idx = live.ik_start_idx;
    const qint32 ik_target_idx = live.ik_target_idx;
    StickData *const ik_start = live.ik_start;
    StickData *const ik_target = live.ik_target;

    live.CopyFrom(snapshot); // parent, children and view are not touched by CopyFrom()

    live.z = z;
    live.stepchild = stepchild;
    live.is_linker = is_linker;
    live.parent_idx = parent_idx;
    live.order = order;
    live.ik_role = ik_role;
    live.ik_start_idx = ik_start_idx;
    live.ik_target_idx = ik_target_idx;
    live.ik_start = ik_start;
    live.ik_target = ik_target;

    QLineF relative = snapshot.my_line;
    relative.setAngle(relative.angle() + VariationReferenceAngle(live));
    const QPointF p2 = old_line.p1() + (relative.p2() - relative.p1());
    live.my_line = QLineF(old_line.p1(), p2);
    live.img_angle = float(-qAtan2(live.my_line.dx(), live.my_line.dy()) * 180.0 / M_PI);
    const QPointF moved_by = p2 - old_line.p2();
    for (StickData *descendant : live.children) {
        const StickData *branch = descendant;
        while (branch->parent != nullptr && branch->parent != &live)
            branch = branch->parent;
        if (!branch->stepchild)
            descendant->my_line.translate(moved_by);
    }
}

/// @details Each snapshot is captured from the stick itself showing that image, so it is exactly
/// what Apply would have stored.
void MigrateImageVariants(StickData &stick)
{
    if (stick.stick_type != StickData::IMAGE || stick.stick_img_list.size() < 2)
        return;
    QList<QImage> images;
    for (QImage *image : stick.stick_img_list)
        images << *image;
    QStringList names;
    for (int i = 0; i < images.size(); i++)
        names << stick.img_name_list.value(i, VariationList<StickData>::DefaultName(i));
    const int shown = qMax(0, int(stick.stick_img_list.indexOf(stick.stick_img)));
    stick.variations.Clear();
    QList<StickData*> snapshots;
    for (int i = 0; i < images.size(); i++) {
        if (i == shown) {
            snapshots << nullptr;
            continue;
        }
        stick.SetSingleImage(images[i], names[i]);
        snapshots << CaptureVariation(stick);
    }
    stick.SetSingleImage(images[shown], names[shown]);
    stick.variations.names = names;
    stick.variations.snapshots = snapshots;
    stick.variations.active = shown;
}

/// @details Each inner joint adds cross(end - root, joint - root) / |end - root|, its signed
/// distance from the root->end line, so one strongly bent joint outweighs slight wobbles.
double IkBendSide(const QVector<QPointF> &joints)
{
    if (joints.size() < 3)
        return 0;
    const QPointF axis = joints.last() - joints.first();
    const double axis_length = std::hypot(axis.x(), axis.y());
    if (axis_length < 1e-9)
        return 0;
    double side = 0;
    for (int i = 1; i < joints.size() - 1; i++) {
        const QPointF to_joint = joints[i] - joints.first();
        side += (axis.x() * to_joint.y() - axis.y() * to_joint.x()) / axis_length;
    }
    return side;
}

/// @details The same target-to-start walk as SolveIkChain(): the chain is a straight ancestor line.
QVector<QPointF> IkChainJoints(const StickData *chain_start)
{
    QVector<QPointF> joints;
    if (chain_start == nullptr || chain_start->ik_target == nullptr)
        return joints;
    for (const StickData *link = chain_start->ik_target; link != nullptr; link = link->parent) {
        joints.prepend(link->my_line.p2());
        if (link == chain_start) {
            joints.prepend(link->my_line.p1());
            return joints;
        }
    }
    return {}; // the target is not below the start: no chain to read
}

StickData::PaintRef StickData::Paint(int shape_index)
{
    if (stick_type == VECTOR && shape_index >= 0 && shape_index < vector_shapes.size()) {
        VectorShape &shape = vector_shapes[shape_index];
        return { &shape.pen, &shape.brush, &shape.brush_follows_stick, &shape.texture_tiled };
    }
    return { &pen, &brush, &brush_follows_stick, &texture_tiled };
}

/// @details The one place a shape's depth is derived, so paint (StickGraphicsItem), the bucket's
/// hit test (ShapeAt()) and the vector panel cannot disagree about it.
double StickData::VectorShapeDepth(int shape_index) const
{
    if (!vector_depth_enabled || shape_index < 0 || shape_index >= vector_shapes.size())
        return z;
    return z + vector_shapes[shape_index].depth_offset;
}

/// @details Same rule as VectorShapeDepth(), for paint (StickGraphicsItem) and the draw-mode panel.
double StickData::FreehandLayerDepth(int layer_index) const
{
    if (!vector_depth_enabled || layer_index < 0 || layer_index >= freehand_layers.size())
        return z;
    return z + freehand_layers[layer_index].depth_offset;
}

/// @details ARGB32 and ARGB32_Premultiplied keep alpha in the same byte, so those are scanned in
/// place; only another format is converted first (the conversion used to copy every session canvas
/// it scanned). Each row is scanned from both ends only as far as its first opaque pixel.
QRect OpaqueBounds(const QImage &image)
{
    if (image.isNull())
        return QRect();
    QImage converted;
    const QImage *scan = &image;
    if (image.format() != QImage::Format_ARGB32 && image.format() != QImage::Format_ARGB32_Premultiplied) {
        converted = image.convertToFormat(QImage::Format_ARGB32);
        scan = &converted;
    }
    const int width = scan->width();
    int min_x = width, min_y = scan->height(), max_x = -1, max_y = -1;
    for (int y = 0; y < scan->height(); y++) {
        const QRgb *row = reinterpret_cast<const QRgb *>(scan->constScanLine(y));
        int first = 0;
        while (first < width && qAlpha(row[first]) == 0)
            first++;
        if (first == width)
            continue;
        int last = width - 1;
        while (qAlpha(row[last]) == 0)
            last--;
        min_x = qMin(min_x, first);
        max_x = qMax(max_x, last);
        min_y = qMin(min_y, y);
        max_y = y;
    }
    if (max_x < 0)
        return QRect();
    return QRect(QPoint(min_x, min_y), QPoint(max_x, max_y));
}

/// True when OpaqueBounds(@p image) is the whole image, checked on the borders only: an opaque
/// pixel on the top row, the bottom row, the left and the right column. False for a format this
/// cannot read in place (the caller then scans).
static bool TouchesAllBorders(const QImage &image)
{
    if (image.isNull())
        return false;
    if (!image.hasAlphaChannel())
        return true; // every pixel is opaque
    if (image.format() != QImage::Format_ARGB32 && image.format() != QImage::Format_ARGB32_Premultiplied)
        return false;
    const int width = image.width(), height = image.height();
    auto row_painted = [&image, width](int y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < width; x++)
            if (qAlpha(row[x]) != 0)
                return true;
        return false;
    };
    if (!row_painted(0) || !row_painted(height - 1))
        return false;
    bool left = false, right = false;
    for (int y = 0; y < height && !(left && right); y++) {
        const QRgb *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        left = left || qAlpha(row[0]) != 0;
        right = right || qAlpha(row[width - 1]) != 0;
    }
    return left && right;
}

/// @details The stored grid wins; while it is unset (a record from before grids, a test building
/// layers by hand) the composite's size is the grid CalcImgSize() already scales, and with no
/// composite either, the layers' extent counted from (0,0).
QSize StickData::FreehandGrid() const
{
    if (!freehand_grid.isEmpty())
        return freehand_grid;
    if (stick_img != nullptr && !stick_img->isNull())
        return stick_img->size();
    QRect extent;
    for (const FreehandLayer &layer : freehand_layers)
        if (!layer.image.isNull())
            extent |= QRect(layer.origin, layer.image.size());
    if (extent.isEmpty())
        return QSize();
    return QSize(extent.right() + 1, extent.bottom() + 1);
}

/// @details The layer is named "Layer 1" and shares the image (copy-on-write).
void StickData::EnsureFreehandLayers()
{
    if (!freehand_layers.isEmpty())
        return;
    FreehandLayer layer;
    layer.name = QStringLiteral("Layer 1");
    if (stick_img != nullptr)
        layer.image = *stick_img;
    freehand_layers.append(layer);
    freehand_grid = layer.image.size();
}

/// @details DestinationOut scales this layer's alpha by (1 - mask alpha), DestinationIn (inverted)
/// by the mask alpha: the rule of StickGraphicsItem::MaskedShapeImage(), on the stick's grid, the
/// mask placed by the difference of the two origins. The mask is cut by ITS mask first, so masks
/// compound.
QImage StickData::FreehandLayerImage(int index, int depth) const
{
    if (index < 0 || index >= freehand_layers.size())
        return QImage();
    const FreehandLayer &layer = freehand_layers[index];
    if (layer.image.isNull() || layer.mask < 0 || layer.mask >= freehand_layers.size() || depth <= 0)
        return layer.image;
    QImage image = layer.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    CutByMask(image, FreehandLayerImage(layer.mask, depth - 1), layer.mask_inverted,
              freehand_layers[layer.mask].origin - layer.origin);
    return image;
}

/// @details stick_img stays an owned entry of stick_img_list (the ownership rule of the image
/// types), so every reader of stick_img works unchanged. The composite has the grid's size, which
/// an unset grid takes from FreehandGrid() here.
void StickData::RebuildFreehandComposite()
{
    if (freehand_layers.isEmpty())
        return;
    if (freehand_grid.isEmpty())
        freehand_grid = FreehandGrid();
    const QSize grid = freehand_grid.isEmpty() ? QSize(1, 1) : freehand_grid;
    // at(): read-only, so a list shared with an undo snapshot is not detached
    QList<int> shown;
    for (int i = 0; i < freehand_layers.size(); i++)
        if (freehand_layers.at(i).visible && !freehand_layers.at(i).image.isNull())
            shown << i;
    QImage composite;
    if (shown.size() == 1) {
        const FreehandLayer &only = freehand_layers.at(shown[0]);
        if (only.mask < 0 && only.origin.isNull() && only.image.size() == grid)
            composite = only.image; // shared: no pixels copied
    }
    if (composite.isNull()) {
        composite = QImage(grid, QImage::Format_ARGB32_Premultiplied);
        composite.fill(Qt::transparent);
        QPainter p(&composite);
        for (int i : shown)
            p.drawImage(freehand_layers.at(i).origin, FreehandLayerImage(i));
        p.end();
    }
    if (stick_img_list.isEmpty()) {
        stick_img_list.append(new QImage(composite));
        img_name_list.append(QStringLiteral("freehand"));
    } else {
        *stick_img_list[0] = composite;
    }
    stick_img = stick_img_list[0];
}

/// @details The border check makes this nearly free on a layer that is already tight (every layer
/// after a session ends), so the file writer can call it on every save.
void StickData::CropFreehandLayer(FreehandLayer &layer)
{
    if (layer.image.isNull()) {
        layer.origin = QPoint();
        return;
    }
    if (TouchesAllBorders(layer.image))
        return;
    const QRect box = OpaqueBounds(layer.image);
    if (box.isEmpty()) {
        layer.image = QImage();
        layer.origin = QPoint();
        return;
    }
    layer.image = layer.image.copy(box);
    layer.origin += box.topLeft();
}

/// @details CalcImgSize() maps the grid's longer side to my_line.length() * img_w_scale (x) and
/// img_h_scale (y), so a grid pixel is k = len * scale / max(W, H) stick units in each axis. A grid
/// cut to a box keeps k by setting scale = k * max(w, h) / len, and keeps the pixels in place by
/// moving img_offset by k times the shift of the grid's centre: img_offset is applied after
/// img_angle_offset's rotation, in the same frame as the image, so no rotation is involved. On a
/// session record (img_angle_offset 0, a D x D grid, k = MyView::draw_px_scale) this is exactly what
/// ExitDrawMode() computed through draw_disp, whose global part cancels.
///
/// Steps: (1) copy the layers, the rig and the placement, so the stick is not touched; (2) cut each
/// layer to its opaque box (CropFreehandLayer()); (3) the new grid is the union of the layers' boxes,
/// in old grid coordinates; (4) shift every layer origin and every rig vertex (rest and pos) by
/// -topLeft of that union, so each stays on its pixels; (5) recompute img_offset and the two scales as
/// described above. The union is not limited to the old grid: a layer moved by ApplyMorphPose() can
/// reach past its edges or sit at negative coordinates, so the new grid may be larger than the old one
/// and its top-left may be negative. Early outs: no grid at all (nothing to do), a union equal to the
/// old grid (nothing moves). A union that is empty (nothing painted) becomes a 1x1 grid at the old
/// centre. With my_line.length() == 0 the placement is left as it was.
StickData::FreehandCrop StickData::CroppedFreehand() const
{
    FreehandCrop crop;
    crop.layers = freehand_layers;
    crop.grid = FreehandGrid();
    crop.img_offset = img_offset;
    crop.img_w_scale = img_w_scale;
    crop.img_h_scale = img_h_scale;
    crop.morph_vertices = morph_vertices;
    if (crop.grid.isEmpty())
        return crop;
    QRect used;
    for (FreehandLayer &layer : crop.layers) {
        CropFreehandLayer(layer);
        if (!layer.image.isNull())
            used |= QRect(layer.origin, layer.image.size());
    }
    const QRect old_grid(QPoint(0, 0), crop.grid);
    if (used.isEmpty()) // nothing painted: an invisible 1x1 placeholder, as the session always left
        used = QRect(crop.grid.width() / 2, crop.grid.height() / 2, 1, 1);
    if (used == old_grid)
        return crop; // already tight: nothing moves
    for (FreehandLayer &layer : crop.layers)
        if (!layer.image.isNull())
            layer.origin -= used.topLeft();
    for (MorphVertex &v : crop.morph_vertices) { // the rig rides its pixels
        v.rest -= used.topLeft();
        v.pos -= used.topLeft();
    }
    crop.grid = used.size();
    const double len = my_line.length();
    const int old_max = qMax(old_grid.width(), old_grid.height());
    if (len > 0) {
        const double kx = len * img_w_scale / old_max;
        const double ky = len * img_h_scale / old_max;
        const QPointF shift(used.x() + used.width() / 2.0 - old_grid.width() / 2.0,
                            used.y() + used.height() / 2.0 - old_grid.height() / 2.0);
        crop.img_offset = img_offset + QPointF(kx * shift.x(), ky * shift.y());
        const int new_max = qMax(used.width(), used.height());
        crop.img_w_scale = float(kx * new_max / len);
        crop.img_h_scale = float(ky * new_max / len);
    }
    return crop;
}

/// @details Writes the result of CroppedFreehand() into the stick (layers, grid, rig, placement), then
/// rebuilds the composite, because the grid size and the layer origins changed. A stick with no layers
/// is left alone.
void StickData::CropFreehandLayers()
{
    if (freehand_layers.isEmpty())
        return;
    const FreehandCrop crop = CroppedFreehand();
    freehand_layers = crop.layers;
    freehand_grid = crop.grid;
    morph_vertices = crop.morph_vertices;
    img_offset = crop.img_offset;
    img_w_scale = crop.img_w_scale;
    img_h_scale = crop.img_h_scale;
    RebuildFreehandComposite();
}

/// @details The derivation is StrokeBrushFor()'s (vectorshape.cpp), shared with a VECTOR stick's
/// shapes so a shape's brush border and a stick's cannot mean two things.
BrushStroke StickData::StrokeBrush() const
{
    return StrokeBrushFor(stroke_brush, pen);
}

/**
 * @details Single source of truth for the polygon's local frame: paint(), the vertex
 * hit-test/edit helpers (stick.cpp) and any future exporter must all go through this,
 * or an edited vertex would land somewhere else than where it is drawn. The zero-length
 * guard keeps the transform invertible while the base line is still being drawn.
 */
QTransform StickData::PolygonTransform() const
{
    qreal len = my_line.length();
    if (len < 1e-6)
        len = 1e-6; // degenerate line: keep the transform invertible
    QTransform t = ShapeFrame();
    t.rotate(img_angle_offset);
    t.translate(img_offset.x(), img_offset.y());
    t.scale(len, len);
    return t;
}

/// @details The stick's frame WITHOUT the Stick Transform: origin P1, +y along the stick. A LINE
/// never keeps img_angle up to date (nothing used to read it, and its record doesn't even stream
/// it), so its frame is read off the line itself.
static QTransform SpineFrame(const StickData &d)
{
    QTransform t;
    t.translate(d.my_line.p1().x(), d.my_line.p1().y());
    t.rotate(d.stick_type == StickData::LINE
             ? -qAtan2(d.my_line.dx(), d.my_line.dy()) * 180.0 / M_PI : d.img_angle);
    return t;
}

bool StickXf::IsIdentity() const
{
    return offset.isNull() && angle == 0 && scale == QPointF(1, 1) && !flip_h && !flip_v;
}

/// @details Qt's rotate/translate/scale return early on 0/(0,0)/(1,1), so a default set yields a
/// matrix whose type is TxNone: multiplying by it is free, and leaves a product bit for bit intact.
QTransform StickXf::Matrix(const QPointF &flip_pivot) const
{
    QTransform t;
    t.rotate(angle);
    t.translate(offset.x(), offset.y());
    t.scale(scale.x(), scale.y());
    if (flip_h || flip_v) {
        t.translate(flip_pivot.x(), flip_pivot.y());
        t.scale(flip_h ? -1 : 1, flip_v ? -1 : 1);
        t.translate(-flip_pivot.x(), -flip_pivot.y());
    }
    return t;
}

/// @details Depends only on the spine and the internal placement, never on vertices, so editing a
/// polygon or multiline vertex cannot move it under the other vertices.
QPointF StickData::ShapeCentre(qreal len) const
{
    if (!IsImageType())
        return QPointF(0, len / 2);
    QTransform placement;   // where paint() puts the image's centre in the stick's frame
    placement.rotate(img_angle_offset);
    return placement.map(img_offset);
}

QTransform StickData::LocalTransform(qreal len) const
{
    if (!local_xf.flip_h && !local_xf.flip_v)
        return local_xf.Matrix();
    return local_xf.Matrix(ShapeCentre(len));
}

QTransform StickData::GlobalInScene() const
{
    if (global_xf.IsIdentity())
        return QTransform();
    const QTransform spine = SpineFrame(*this);
    return spine.inverted() * global_xf.Matrix() * spine;
}

/**
 * @details Innermost first: the parent's global moves what this stick's own global already moved,
 * the grandparent's moves that, and so on — nested groups. An ancestor counts by the rule the
 * rotate tool uses for what follows a stick (StickGraphicsItem::Rotate()): a stepchild follows only
 * a stepchild ancestor. Ancestors without a global transform are skipped, so the common case costs
 * one IsIdentity() per ancestor and builds no matrix at all.
 */
QTransform StickData::InheritedTransform() const
{
    QTransform t;
    for (const StickData *a = parent; a != nullptr; a = a->parent)
        if ((!stepchild || a->stepchild) && !a->global_xf.IsIdentity())
            t = t * a->GlobalInScene();
    return t;
}

QTransform StickData::ShapeFrame() const
{
    // spine · (spine⁻¹ · global · spine) collapses to global · spine
    return LocalTransform(my_line.length()) * global_xf.Matrix() * SpineFrame(*this)
         * InheritedTransform();
}

QTransform StickData::SceneStickTransform() const
{
    const QTransform inherited = InheritedTransform();
    if (local_xf.IsIdentity() && global_xf.IsIdentity())
        return inherited; // nothing of its own: exactly the identity when the ancestors have nothing either
    const QTransform spine = SpineFrame(*this);
    return spine.inverted() * LocalTransform(my_line.length()) * global_xf.Matrix() * spine
         * inherited;
}

QLineF StickData::DrawnLine() const
{
    return SceneStickTransform().map(my_line);
}

/**
 * @details Three steps. (1) The ancestors' part doesn't depend on this stick's spine, so it is
 * undone first. (2) What is left — local then own global, in the stick's frame — has a linear part
 * that doesn't depend on the spine's length either: it sends the stick's own +y to its second row
 * r2, so the drawn spine is the real one turned by r2's angle and stretched by |r2| (flips
 * included: r2 is just a vector), and undoing that gives the real direction and length. (3) With the
 * length known, the full transform (whose flip pivot does depend on it) gives the ends, written as
 * CORRECTIONS to the drawn ones — which no transform at all hands back bit for bit, so a MULTILINE
 * without one rebuilds its spine exactly as it always did.
 */
void StickData::SetDrawnLine(const QLineF &drawn_in)
{
    const QLineF drawn = InheritedTransform().inverted().map(drawn_in);
    const QTransform own = local_xf.Matrix() * global_xf.Matrix(); // only its linear part is used
    const QPointF r2(own.m21(), own.m22());
    QTransform unturn;
    unturn.rotate(qAtan2(r2.x(), r2.y()) * 180.0 / M_PI);
    const QPointF spine = unturn.map(QPointF(drawn.dx(), drawn.dy()))
                        / QLineF(QPointF(0, 0), r2).length();
    img_angle = float(-qAtan2(spine.x(), spine.y()) * 180.0 / M_PI);
    const qreal len = QLineF(QPointF(0, 0), spine).length();
    const QTransform x = LocalTransform(len) * global_xf.Matrix();
    QTransform turn;
    turn.rotate(img_angle);
    my_line = QLineF(drawn.p1() - turn.map(x.map(QPointF(0, 0))),
                     drawn.p2() - turn.map(x.map(QPointF(0, len)) - QPointF(0, len)));
}

QPointF StickData::DrawnCentre() const
{
    return ShapeFrame().map(ShapeCentre(my_line.length()));
}

/// @details What comes after one of the two sets on the way to the scene: for local_xf the own
/// global, the spine and the ancestors' globals; for global_xf the spine and the ancestors'.
static QTransform AfterSet(const StickData &d, bool global)
{
    const QTransform outer = SpineFrame(d) * d.InheritedTransform();
    return global ? outer : d.global_xf.Matrix() * outer;
}

/**
 * @details A set maps a point v to (S·flip(v) + offset)·R(angle). Moving its output by dL takes
 * offset + dL·R(-angle), whatever the flips; dL is the scene displacement pulled back through the
 * linear part of what comes after the set.
 */
void StickData::MoveDrawnShape(const QPointF &scene_delta, bool global)
{
    const QTransform back = AfterSet(*this, global).inverted();
    const QPointF moved = back.map(scene_delta) - back.map(QPointF(0, 0));
    StickXf &xf = global ? global_xf : local_xf;
    QTransform unturn;
    unturn.rotate(-xf.angle);
    xf.offset += unturn.map(moved);
}

/**
 * @details Turning a set's output by Δ about the point c it sends the centre to means
 * (S·flip(v) + offset')·R(angle + Δ) = (output - c)·R(Δ) + c for every v, which solves to
 * offset' = offset + (c - c·R(Δ))·R(-(angle + Δ)). The screen turn becomes the opposite turn
 * behind a mirrored frame, which is why the sign follows the determinant of what comes after
 * the set. With a non-uniform scale after it, the turn is the set's own rotation seen through
 * that stretch, the only one a set can express.
 */
void StickData::TurnDrawnShape(qreal degrees, bool global)
{
    const qreal len = my_line.length();
    const QPointF centre_in = global ? LocalTransform(len).map(ShapeCentre(len)) : ShapeCentre(len);
    const QPointF centre = (global ? global_xf.Matrix() : LocalTransform(len)).map(centre_in);
    const qreal delta = AfterSet(*this, global).determinant() < 0 ? -degrees : degrees;
    StickXf &xf = global ? global_xf : local_xf;
    QTransform turn;
    turn.rotate(delta);
    QTransform unturn;
    unturn.rotate(-(xf.angle + delta));
    xf.offset += unturn.map(centre - turn.map(centre));
    xf.angle = float(std::remainder(xf.angle + delta, 360.0)); // same rotation, kept in the sliders' range
}

/// @details How a type's geometry, in the stick's own frame, follows the spine length: the map that
/// takes the geometry built at @p new_len onto the one built at @p old_len. LINE/RECT/TAPER/TRAPEZOID
/// stretch along the stick only, a CIRCLE both ways about P1, the types placed through
/// img_angle_offset/img_offset (images, polygon and multiline vertices) both ways about that placement,
/// and TEXT not at all (only its wrap width follows the length, which no transform can undo).
static QTransform LengthMap(const StickData &d, qreal new_len, qreal old_len)
{
    const qreal k = old_len / new_len;
    switch (d.stick_type) {
    case StickData::TEXT:
        return QTransform();
    case StickData::CIRCLE:
        return QTransform::fromScale(k, k);
    case StickData::IMAGE:
    case StickData::FREEHAND:
    case StickData::POLYGON:
    case StickData::MULTILINE:
    case StickData::VECTOR: {
        QTransform placement;
        placement.rotate(d.img_angle_offset);
        const QPointF c = placement.map(d.img_offset);
        return QTransform::fromTranslate(-c.x(), -c.y()) * QTransform::fromScale(k, k)
             * QTransform::fromTranslate(c.x(), c.y());
    }
    default:
        return QTransform::fromScale(1, k);
    }
}

/**
 * @details The local set X that is needed solves geometry(new)·X·rest = geometry(old)·old_frame,
 * with rest = own global · spine · ancestors' globals (AfterSet()) and geometry(old) =
 * geometry(new)·LengthMap(). X is then read back as a set with the same flips: its linear part is
 * flip·scale·R(angle), so row 1 gives the angle and the across scale, row 2 projected on the
 * turned +y the along scale, and the offset is whatever is left at the origin. Exact unless a
 * non-uniform own global meets a turning spine: the shear that would need is beyond a set, so the
 * nearest one is kept.
 */
void StickData::KeepDrawnShape(const QTransform &old_frame, qreal old_len)
{
    const qreal len = my_line.length();
    if (len < 1e-6 || old_len < 1e-6)
        return; // a zero-length spine has no frame to solve in
    const QTransform x = LengthMap(*this, len, old_len) * old_frame * AfterSet(*this, false).inverted();
    const qreal fx = local_xf.flip_h ? -1 : 1; // the along scale is read unsigned, so no fy
    const qreal angle = qAtan2(fx * x.m12(), fx * x.m11()) * 180.0 / M_PI;
    QTransform turn;
    turn.rotate(angle);
    const QPointF along = turn.map(QPointF(0, 1));
    local_xf.angle = float(std::remainder(angle, 360.0));
    local_xf.scale = QPointF(qMax(1e-6, QLineF(0, 0, x.m11(), x.m12()).length()),
                             qMax(1e-6, qAbs(x.m21() * along.x() + x.m22() * along.y())));
    local_xf.offset = QPointF(0, 0);
    const QPointF rest = x.map(QPointF(0, 0)) - LocalTransform(len).map(QPointF(0, 0));
    QTransform unturn;
    unturn.rotate(-local_xf.angle); // the float the set keeps, so LocalTransform() turns by the same
    local_xf.offset = unturn.map(rest);
}

QList<StickData*> CloneForRender(const QList<StickData*> &sticks)
{
    QHash<const StickData*, StickData*> clone_of;
    QList<StickData*> clones;
    for (StickData *s : sticks) {
        StickData *clone = s->Clone();
        clone->variations.Clear(); // a render draws the shown variation only
        clone_of.insert(s, clone);
        clones.append(clone);
    }
    for (int i = 0; i < sticks.count(); i++)
        clones[i]->parent = clone_of.value(sticks[i]->parent, nullptr);
    return clones;
}

/**
 * @details The one guard every tree walk relies on: a parent list from a corrupt file, or
 * left stale by code that edited polygon_points without it (imports, ConvertStick), must
 * never reach a walk that would loop on a cycle or index out of range — it reads as the
 * plain chain instead.
 */
QList<qint32> StickData::MultilineParents() const
{
    const int n = polygon_points.size() + 2;
    bool valid = vertex_parents.size() == n && vertex_parents[0] == -1;
    // ponytail: O(n²) walk to the root per vertex; fine for hand-drawn vertex counts
    for (int i = 1; valid && i < n; i++) {
        int cur = i;
        for (int steps = 0; valid && cur != 0; steps++) {
            cur = vertex_parents[cur];
            valid = cur >= 0 && cur < n && steps < n;
        }
    }
    if (valid)
        return vertex_parents;
    QList<qint32> chain;
    for (int i = 0; i < n; i++)
        chain << i - 1;
    return chain;
}

/**
 * @details The defaults reproduce how a MULTILINE looked before vertex caps existed, so a
 * record without the list (an older file, or a list left stale by code that changed the
 * vertex count) renders exactly as it did: a corner is sharp, a branch origin round (it
 * was always joined with a disc) and an end follows the pen's cap style.
 */
QList<qint32> StickData::MultilineCaps() const
{
    const int n = polygon_points.size() + 2;
    if (vertex_caps.size() == n)
        return vertex_caps;
    QList<qint32> parents = MultilineParents();
    QVector<int> kids(n, 0);
    for (int i = 1; i < n; i++)
        kids[parents[i]]++;
    const qint32 end_cap = pen.capStyle() == Qt::RoundCap ? CAP_ROUND : CAP_SHARP;
    QList<qint32> caps;
    for (int i = 0; i < n; i++) {
        bool origin = kids[i] >= 2 || (i == n - 1 && kids[i] >= 1);
        bool end = i == 0 || kids[i] == 0;
        caps << (origin ? CAP_ROUND : end ? end_cap : CAP_SHARP);
    }
    return caps;
}

/**
 * @details Classic re-root: walking up from the new root, each vertex adopts the one it
 * came from as its parent. Used when an endpoint deletion or a master change makes a
 * different vertex P1.
 */
QList<qint32> StickData::ReRootTree(QList<qint32> parents, int new_root)
{
    int prev = -1;
    for (int cur = new_root; cur >= 0; ) {
        int next = parents[cur];
        parents[cur] = prev;
        prev = cur;
        cur = next;
    }
    return parents;
}

/**
 * @details Convenience wrapper over CopyFrom() for the call sites (Phase 2/3) that
 * want a fresh heap object instead of filling an existing one.
 */
StickData *StickData::Clone() const
{
    StickData *copy = new StickData();
    copy->CopyFrom(*this);
    return copy;
}

namespace {
/// @brief Linear blend of two points, component by component.
inline QPointF MixPoint(const QPointF &from, const QPointF &to, float t)
{
    return QPointF(Mix(from.x(), to.x(), t), Mix(from.y(), to.y(), t));
}

/// @brief Element-wise blend of a per-vertex float list (vertex_widths /
/// vertex_curvatures). No-op unless all three lists agree on the vertex count: two poses
/// with a different number of vertices have no pairwise correspondence to blend, so the
/// target keeps the list its Clone() came with.
inline void MixFloatList(QList<float> &target, const QList<float> &start, const QList<float> &end, float t)
{
    if (start.count() != end.count() || target.count() != start.count())
        return;
    for (int i = 0; i < target.count(); i++)
        target[i] = float(Mix(start[i], end[i], t));
}

/// @brief True when a fill/stroke is a plain colour, i.e. the only case where blending its
/// colour is meaningful. A pattern, an image tile or a gradient (see Widget::StyleKind)
/// carries its appearance in the brush's texture/stops, which have no linear midpoint —
/// and `QPen::setColor()` would REPLACE such a pen brush with a solid colour, silently
/// flattening a gradient stroke in every generated frame.
inline bool IsSolidFill(const QBrush &brush)
{
    return brush.style() == Qt::SolidPattern || brush.style() == Qt::NoBrush;
}
}

/**
 * @details Pure geometry/appearance blend, no scene or view involvement — it runs on the
 * pure-data records MyView::GenerateInbetweens() clones for the frames it creates, before
 * any of them is ever attached to the scene. img_angle is deliberately NOT blended from
 * the two stored values but recomputed from the interpolated segment with the codebase's
 * one convention (-atan2(dx, dy) in degrees, see StickFigure.cpp:50 and every drawing/
 * manipulation path): blending the stored angle would spin the long way round whenever the
 * two poses straddle the ±180° wrap, and would drift out of sync with the segment it is
 * supposed to track. Nothing here allocates or frees: images, gradient stops and pattern
 * tiles are left exactly as the caller's Clone() produced them (see IsSolidFill()).
 */
/// @details Built to match ComposeTextureXf()'s call order exactly: the scale is the length of
/// the matrix's first basis vector, the angle its direction, the offset its translation. Lossless
/// for every brush this app produces (all similarity transforms) — a sheared transform, which
/// nothing here creates, would read back as its nearest rotation.
TextureXf ReadTextureXf(const QBrush &brush)
{
    const QTransform t = brush.transform();
    TextureXf xf;
    xf.scale = std::hypot(t.m11(), t.m12());
    if(xf.scale <= 0.0)
        xf.scale = 1.0; // matrice degenere (o brush senza transform): riparti dall'identità
    xf.angle = qRadiansToDegrees(qAtan2(t.m12(), t.m11()));
    xf.offset = QPointF(t.dx(), t.dy());
    return xf;
}

/// @details The inverse of ReadTextureXf(). Order matters and is the QTransform/QPainter one:
/// the calls read outermost-first, so a point is scaled, then rotated, then translated.
void WriteTextureXf(QBrush *brush, const TextureXf &xf)
{
    // il floor tiene la matrice INVERTIBILE, non solo diversa da zero: il determinante è
    // scale^2, e Qt considera nullo (QTransform::isInvertible) tutto ciò che sta sotto 1e-12
    const qreal scale = qMax(xf.scale, 1e-3);
    QTransform t;
    t.translate(xf.offset.x(), xf.offset.y());
    t.rotate(xf.angle);
    t.scale(scale, scale);
    brush->setTransform(t);
}

/// @details QLineF::angle() reports in [0, 360), so negating it for QTransform's clockwise
/// convention turns a +33 degree gradient into -327 — the same direction, but a value the options
/// dialog would display and a round-trip comparison would fail on. ReadTextureXf() has no such
/// problem: qAtan2() already answers in (-180, 180], which is what this brings the other path to.
static qreal NormalizeDegrees(qreal degrees)
{
    while(degrees > 180.0)   degrees -= 360.0;
    while(degrees <= -180.0) degrees += 360.0;
    return degrees;
}

/// @details Angles come out in QTransform's clockwise convention (hence the negated
/// QLineF::angle(), which counts anticlockwise) so that a caller can treat a gradient's
/// placement and a texture's identically.
TextureXf ReadGradientXf(const QBrush &brush)
{
    TextureXf xf;
    const QGradient *gradient = brush.gradient();
    if(gradient == nullptr)
        return xf;
    if(gradient->type() == QGradient::LinearGradient){
        const QLinearGradient *linear = static_cast<const QLinearGradient*>(gradient);
        const QLineF axis(linear->start(), linear->finalStop());
        xf.offset = axis.center() - QPointF(0.5, 0.5);
        xf.angle = -axis.angle();
        xf.scale = axis.length();
    }
    else if(gradient->type() == QGradient::RadialGradient){
        const QRadialGradient *radial = static_cast<const QRadialGradient*>(gradient);
        xf.offset = radial->center() - QPointF(0.5, 0.5);
        xf.scale = 2.0 * radial->centerRadius(); // diametro: confrontabile con l'asse lineare
        xf.angle = -QLineF(radial->center(), radial->focalPoint()).angle();
    }
    if(xf.scale <= 0.0)
        xf.scale = 1.0; // geometria degenere: riparti da un box pieno
    xf.angle = NormalizeDegrees(xf.angle);
    return xf;
}

/// @details The gradient is rebuilt rather than mutated because QBrush only ever hands out a
/// const QGradient*. Everything that is not geometry is copied across explicitly — losing the
/// coordinate mode in particular would silently un-anchor the fill (see
/// StickGraphicsItem::AlignBrush()).
void WriteGradientXf(QBrush *brush, const TextureXf &xf)
{
    const QGradient *gradient = brush->gradient();
    if(gradient == nullptr)
        return;
    const QPointF centre = QPointF(0.5, 0.5) + xf.offset;
    const qreal length = qMax(xf.scale, 1e-3); // una lunghezza nulla non ha una direzione
    const QPointF half = QLineF::fromPolar(length / 2.0, -xf.angle).p2();
    const QTransform keep_transform = brush->transform();

    if(gradient->type() == QGradient::LinearGradient){
        QLinearGradient rebuilt(centre - half, centre + half);
        rebuilt.setStops(gradient->stops());
        rebuilt.setSpread(gradient->spread());
        rebuilt.setCoordinateMode(gradient->coordinateMode());
        *brush = QBrush(rebuilt);
    }
    else if(gradient->type() == QGradient::RadialGradient){
        const QRadialGradient *radial = static_cast<const QRadialGradient*>(gradient);
        // il fuoco viene ri-puntato, non ri-avvicinato: mantiene la sua distanza dal centro
        const qreal focal_distance = QLineF(radial->center(), radial->focalPoint()).length();
        const QPointF focus = centre + QLineF::fromPolar(focal_distance, -xf.angle).p2();
        QRadialGradient rebuilt(centre, length / 2.0, focus, radial->focalRadius());
        rebuilt.setStops(gradient->stops());
        rebuilt.setSpread(gradient->spread());
        rebuilt.setCoordinateMode(gradient->coordinateMode());
        *brush = QBrush(rebuilt);
    }
    else{
        return; // conico o altro: nessuna geometria che queste tre cifre descrivano
    }
    brush->setTransform(keep_transform);
}

/// @details The tint goes into the tile's PIXELS, so it persists with the brush (QDataStream writes
/// the tile) and every consumer of the texture (stick fill, draw-mode stencil, thumbnails) shows it
/// with no new field. Darkness -> colour rather than a multiply, because a multiply leaves black
/// black, and the bundled screentones are black.
QImage ColorizeTile(const QImage &tile, const QColor &color)
{
    QImage out = tile.convertToFormat(QImage::Format_ARGB32);
    for(int y = 0; y < out.height(); y++){
        QRgb *row = reinterpret_cast<QRgb*>(out.scanLine(y));
        for(int x = 0; x < out.width(); x++){
            const QRgb p = row[x];
            const int light = qGray(p); // 0..255
            auto mix = [light](int c){ return c + (255 - c) * light / 255; };
            row[x] = qRgba(mix(color.red()), mix(color.green()), mix(color.blue()), qAlpha(p));
        }
    }
    return out;
}

/// @details See the header for why a gradient reads its opacity somewhere else than the other two
/// kinds of paint. The peak stop and not the average: it is the value the slider has to show, and
/// only the peak can be brought back up to 1.0 without inventing alpha the user never asked for.
qreal ReadPaintOpacity(const QBrush &brush)
{
    const QGradient *gradient = brush.gradient();
    if(gradient == nullptr)
        return qBound(0.0, brush.color().alphaF(), 1.0);
    qreal peak = 0.0;
    for(const QGradientStop &stop : gradient->stops())
        peak = qMax(peak, stop.second.alphaF());
    return qBound(0.0, peak, 1.0);
}

/// @details The gradient is rebuilt for the same reason WriteGradientXf() rebuilds it (QBrush hands
/// out only a const QGradient*), and everything that is not a stop — geometry, spread, coordinate
/// mode, the brush transform — comes across untouched. A gradient whose every stop is fully
/// transparent has no ratios left to preserve, so there the value is written flat.
void WritePaintOpacity(QBrush *brush, qreal opacity)
{
    opacity = qBound(0.0, opacity, 1.0);
    const QGradient *gradient = brush->gradient();
    if(gradient == nullptr){
        QColor tint = brush->color();
        tint.setAlphaF(opacity);
        brush->setColor(tint);
        return;
    }
    const qreal peak = ReadPaintOpacity(*brush);
    QGradientStops stops = gradient->stops();
    for(QGradientStop &stop : stops){
        QColor tint = stop.second;
        tint.setAlphaF(peak > 0.0 ? qBound(0.0, tint.alphaF() * opacity / peak, 1.0) : opacity);
        stop.second = tint;
    }
    QGradient rebuilt = *gradient;   // copia di valore: tipo, geometria, spread e modo restano
    rebuilt.setStops(stops);
    const QTransform keep_transform = brush->transform();
    *brush = QBrush(rebuilt);
    brush->setTransform(keep_transform);
}

/// @details A mirror can't be blended: the flips switch from one pose's to the other's halfway.
static StickXf MixXf(const StickXf &start, const StickXf &end, float t)
{
    StickXf mixed = t < 0.5f ? start : end;
    mixed.offset = MixPoint(start.offset, end.offset, t);
    mixed.angle = float(Mix(start.angle, end.angle, t));
    mixed.scale = MixPoint(start.scale, end.scale, t);
    return mixed;
}

void InterpolateStickData(StickData &target, const StickData &start, const StickData &end, float t)
{
    target.my_line = QLineF(MixPoint(start.my_line.p1(), end.my_line.p1(), t),
                            MixPoint(start.my_line.p2(), end.my_line.p2(), t));
    target.img_angle = float(-qAtan2(target.my_line.dx(), target.my_line.dy()) * 180.0 / M_PI);
    target.z = Mix(start.z, end.z, t);
    target.img_offset = MixPoint(start.img_offset, end.img_offset, t);
    target.img_w_scale = float(Mix(start.img_w_scale, end.img_w_scale, t));
    target.img_h_scale = float(Mix(start.img_h_scale, end.img_h_scale, t));
    target.img_angle_offset = qRound(Mix(start.img_angle_offset, end.img_angle_offset, t));
    target.local_xf = MixXf(start.local_xf, end.local_xf, t);
    target.global_xf = MixXf(start.global_xf, end.global_xf, t);
    target.pen.setWidthF(Mix(start.pen.widthF(), end.pen.widthF(), t));
    // la larghezza si interpola sempre, il COLORE solo fra due tinte piatte: vedi IsSolidFill()
    if (IsSolidFill(start.pen.brush()) && IsSolidFill(end.pen.brush()))
        target.pen.setColor(MixColor(start.pen.color(), end.pen.color(), t));
    if (IsSolidFill(start.brush) && IsSolidFill(end.brush))
        target.brush.setColor(MixColor(start.brush.color(), end.brush.color(), t));
    // vertici di POLYGON/MULTILINE: normalizzati nel frame locale dello stick
    // (StickData::PolygonTransform), quindi interpolabili direttamente
    if (start.polygon_points.count() == end.polygon_points.count()
            && target.polygon_points.count() == start.polygon_points.count()) {
        for (int i = 0; i < target.polygon_points.count(); i++)
            target.polygon_points[i] = MixPoint(start.polygon_points[i], end.polygon_points[i], t);
    }
    MixFloatList(target.vertex_widths, start.vertex_widths, end.vertex_widths, t);
    MixFloatList(target.vertex_curvatures, start.vertex_curvatures, end.vertex_curvatures, t);
    // vector shapes: only between identical structures (same number of shapes, of anchors,
    // same closure). MyView::GenerateInbetweens() refuses the others first; this is the guard
    if (VectorShapesCompatible(start.vector_shapes, end.vector_shapes)
            && VectorShapesCompatible(target.vector_shapes, start.vector_shapes)) {
        for (int i = 0; i < target.vector_shapes.size(); i++) {
            VectorShape &shape = target.vector_shapes[i];
            const VectorShape &a = start.vector_shapes[i];
            const VectorShape &b = end.vector_shapes[i];
            for (int j = 0; j < shape.nodes.size(); j++) {
                shape.nodes[j].pos = MixPoint(a.nodes[j].pos, b.nodes[j].pos, t);
                shape.nodes[j].in_handle = MixPoint(a.nodes[j].in_handle, b.nodes[j].in_handle, t);
                shape.nodes[j].out_handle = MixPoint(a.nodes[j].out_handle, b.nodes[j].out_handle, t);
            }
            // width and colours as for the stick: the colour only between two flat paints
            shape.pen.setWidthF(Mix(a.pen.widthF(), b.pen.widthF(), t));
            if (IsSolidFill(a.pen.brush()) && IsSolidFill(b.pen.brush()))
                shape.pen.setColor(MixColor(a.pen.color(), b.pen.color(), t));
            if (IsSolidFill(a.brush) && IsSolidFill(b.brush))
                shape.brush.setColor(MixColor(a.brush.color(), b.brush.color(), t));
            shape.depth_offset = Mix(a.depth_offset, b.depth_offset, t);
        }
    }
    // morph rig: the same linear rule as the stick's own points, only between identical trees
    // (same count, same parents); otherwise the base frame's rig stays
    if (MorphRigsCompatible(start.morph_vertices, end.morph_vertices)
            && MorphRigsCompatible(target.morph_vertices, start.morph_vertices)) {
        for (int i = 0; i < target.morph_vertices.size(); i++) {
            MorphVertex &v = target.morph_vertices[i];
            const MorphVertex &a = start.morph_vertices[i];
            const MorphVertex &b = end.morph_vertices[i];
            v.rest = MixPoint(a.rest, b.rest, t);
            v.pos = MixPoint(a.pos, b.pos, t);
            v.weight = Mix(a.weight, b.weight, t);
            v.size = Mix(a.size, b.size, t);
        }
    }
}

/**
 * @details Moved verbatim from StickFigure.cpp; this operator was already pure-data (no
 * flag guards) and is the single write path for undo snapshots, copy/paste, the library
 * and .sam/.stck files. The field order IS the on-disk format — never reorder it.
 * Image-family types append their extra block; IMAGE additionally streams every image
 * variant plus the index of the displayed one.
 */
/// @details The v9 half of a StickXf (offset, angle as an explicit double, scale)...
static void WriteXfBody(QDataStream &stream, const StickXf &xf)
{
    stream << xf.offset << (double)xf.angle << xf.scale;
}
/// @details ...and the v10 half.
static void WriteXfFlips(QDataStream &stream, const StickXf &xf)
{
    stream << xf.flip_h << xf.flip_v;
}
static void ReadXfBody(QDataStream &stream, StickXf &xf)
{
    double angle = 0;
    stream >> xf.offset >> angle >> xf.scale;
    xf.angle = float(angle);
    // a zero or negative scale (a corrupt file) would make the transform non-invertible
    if (xf.scale.x() <= 0 || xf.scale.y() <= 0)
        xf.scale = QPointF(1, 1);
}
static void ReadXfFlips(QDataStream &stream, StickXf &xf)
{
    stream >> xf.flip_h >> xf.flip_v;
}

/// @details The stored half of a border brush (see StickData::stroke_brush): the tip through the
/// image table like every other image field, then spacing, angle and the three jitters. Shared by
/// a stick record and each shape of a VECTOR stick.
static void WriteStrokeBrush(QDataStream &stream, const BrushStroke &brush)
{
    WriteRecordImage(stream, brush.stamp);
    stream << brush.spacing;
    stream << brush.angle;
    stream << brush.size_jitter;
    stream << brush.angle_jitter;
    stream << brush.opacity_jitter;
}

static void ReadStrokeBrush(QDataStream &stream, BrushStroke &brush)
{
    ReadRecordImage(stream, brush.stamp);
    // the tip is a mask: only its alpha counts (the RGB is black by contract, see
    // AbrBrush::stamp), and keeping it at 8 bits instead of 32 makes it cost a quarter
    if (!brush.stamp.isNull() && brush.stamp.format() != QImage::Format_Alpha8) {
        brush.stamp = brush.stamp.convertToFormat(QImage::Format_Alpha8);
        PoolImage(brush.stamp); // share again: the conversion detached the buffer
    }
    stream >> brush.spacing;
    stream >> brush.angle;
    stream >> brush.size_jitter;
    stream >> brush.angle_jitter;
    stream >> brush.opacity_jitter;
}

/// @details A VECTOR stick's shapes: their own format version, the count, then each shape's
/// layer fields, its nodes and its paint. Pen, brush and border tip go through the same
/// image-table helpers as the stick's own, so a .sam writes a texture shared by many shapes once.
/// VECTOR_SHAPES_DEPTH appends each shape's depth offset to the shape and the stick's per-shape-depth
/// switch after the last one, so the head of the block (version, count, first shape) reads as in
/// VECTOR_SHAPES_BASE. VECTOR_SHAPES_MASK appends each shape's mask index and inversion after its
/// depth offset.
static void WriteVectorShapes(QDataStream &stream, const StickData &stick_data)
{
    const QList<VectorShape> &shapes = stick_data.vector_shapes;
    stream << StickData::VECTOR_SHAPES_VERSION;
    stream << (qint32)shapes.size();
    for (const VectorShape &shape : shapes) {
        stream << shape.name << shape.visible << shape.closed;
        stream << (qint32)shape.nodes.size();
        for (const VectorNode &node : shape.nodes)
            stream << node.pos << node.in_handle << node.out_handle << node.smooth;
        WriteRecordPen(stream, shape.pen);
        WriteRecordBrush(stream, shape.brush);
        stream << shape.brush_follows_stick << shape.texture_tiled;
        WriteStrokeBrush(stream, shape.stroke_brush);
        stream << (double)shape.depth_offset;
        stream << shape.mask << shape.mask_inverted;
    }
    stream << stick_data.vector_depth_enabled;
}

static void ReadVectorShapes(QDataStream &stream, StickData &stick_data)
{
    QList<VectorShape> &shapes = stick_data.vector_shapes;
    qint32 format = 0;
    stream >> format;
    if (RejectNewerVersion(stream, "vector shapes", format, StickData::VECTOR_SHAPES_VERSION))
        return;
    qint32 count = 0;
    stream >> count;
    // the counts come from the file: a corrupt one must not make us allocate without end
    if (stream.status() != QDataStream::Ok || count < 0 || count > 100000)
        return;
    for (qint32 i = 0; i < count; i++) {
        VectorShape shape;
        qint32 num_nodes = 0;
        stream >> shape.name >> shape.visible >> shape.closed >> num_nodes;
        if (stream.status() != QDataStream::Ok || num_nodes < 0 || num_nodes > 1000000)
            break;
        for (qint32 j = 0; j < num_nodes; j++) {
            VectorNode node;
            stream >> node.pos >> node.in_handle >> node.out_handle >> node.smooth;
            if (stream.status() != QDataStream::Ok)
                break;
            shape.nodes.append(node);
        }
        ReadRecordPen(stream, shape.pen);
        ReadRecordBrush(stream, shape.brush);
        stream >> shape.brush_follows_stick >> shape.texture_tiled;
        ReadStrokeBrush(stream, shape.stroke_brush);
        if (format >= StickData::VECTOR_SHAPES_DEPTH)
            stream >> shape.depth_offset;
        if (format >= StickData::VECTOR_SHAPES_MASK)
            stream >> shape.mask >> shape.mask_inverted;
        if (stream.status() != QDataStream::Ok)
            break; // truncated file: no shapes made up from data that is not there
        shapes.append(shape);
    }
    if (format >= StickData::VECTOR_SHAPES_DEPTH)
        stream >> stick_data.vector_depth_enabled;
    // a mask must name another shape of this list and close no loop: anything else (a corrupt or
    // truncated file) is no mask, so the painter's recursion over the chain always ends
    BreakBadMasks(shapes);
}

/// @details A FREEHAND stick's layers (record v12 on): their own format version, the count, then
/// per layer the image (through the image table, so a .sam v3 stores a repeated one once), name,
/// visibility, depth offset, mask, inversion and (FREEHAND_LAYERS_ORIGIN) its origin on the grid;
/// the per-layer depth switch after the last one, then (FREEHAND_LAYERS_MORPH) the morph rig and
/// (FREEHAND_LAYERS_MORPH_BINDING) its weighting method. An empty list is written as such: the reader
/// then rebuilds one layer from the composite (EnsureFreehandLayers()).
/// @param layers the list to write: the stick's own, or its cropped copy (StickData::CroppedFreehand()).
/// @param rig the rig on the same grid as @p layers (the cropped copy's when they are cropped).
/// @param binding the rig's weighting method.
static void WriteFreehandLayers(QDataStream &stream, const QList<FreehandLayer> &layers, bool depth_enabled,
                                const QList<MorphVertex> &rig, MorphBinding binding)
{
    stream << StickData::FREEHAND_LAYERS_VERSION;
    stream << (qint32)layers.size();
    for (const FreehandLayer &layer : layers) {
        WriteRecordImage(stream, layer.image);
        stream << layer.name << layer.visible << (double)layer.depth_offset;
        stream << layer.mask << layer.mask_inverted;
        stream << (qint32)layer.origin.x() << (qint32)layer.origin.y();
    }
    stream << depth_enabled;
    stream << (qint32)rig.size();
    for (const MorphVertex &v : rig) {
        stream << (double)v.rest.x() << (double)v.rest.y() << (double)v.pos.x() << (double)v.pos.y();
        stream << v.parent << (double)v.weight << (double)v.size;
    }
    stream << (qint32)binding;
}

/// Load-time repair: every layer must lie inside the grid (the composite, the masks and the crop
/// rely on it). A layer partly outside keeps the part inside, one wholly outside becomes empty.
/// Only a corrupt or hand-made file needs it. An unset grid is first derived (FreehandGrid()).
static void FitFreehandLayersToGrid(StickData &stick_data)
{
    if (stick_data.freehand_grid.isEmpty())
        stick_data.freehand_grid = stick_data.FreehandGrid();
    const QRect grid(QPoint(0, 0), stick_data.freehand_grid);
    for (FreehandLayer &layer : stick_data.freehand_layers) {
        if (layer.image.isNull()) {
            layer.origin = QPoint();
            continue;
        }
        const QRect rect(layer.origin, layer.image.size());
        if (grid.contains(rect))
            continue;
        const QRect inside = rect & grid;
        if (inside.isEmpty()) {
            layer.image = QImage();
            layer.origin = QPoint();
            continue;
        }
        layer.image = layer.image.copy(inside.translated(-layer.origin));
        layer.origin = inside.topLeft();
    }
}

static void ReadFreehandLayers(QDataStream &stream, StickData &stick_data)
{
    QList<FreehandLayer> &layers = stick_data.freehand_layers;
    qint32 format = 0;
    stream >> format;
    if (RejectNewerVersion(stream, "freehand layers", format, StickData::FREEHAND_LAYERS_VERSION))
        return;
    qint32 count = 0;
    stream >> count;
    // the count comes from the file: a corrupt one must not make us allocate without end
    if (stream.status() != QDataStream::Ok || count < 0 || count > 100000)
        return;
    for (qint32 i = 0; i < count; i++) {
        FreehandLayer layer;
        ReadRecordImage(stream, layer.image);
        stream >> layer.name >> layer.visible >> layer.depth_offset;
        stream >> layer.mask >> layer.mask_inverted;
        if (format >= StickData::FREEHAND_LAYERS_ORIGIN) {
            qint32 x = 0, y = 0;
            stream >> x >> y;
            layer.origin = QPoint(x, y);
        }
        if (stream.status() != QDataStream::Ok)
            break; // truncated file: no layers made up from data that is not there
        layers.append(layer);
    }
    stream >> stick_data.vector_depth_enabled;
    if (format >= StickData::FREEHAND_LAYERS_MORPH) {
        qint32 rig_count = 0;
        stream >> rig_count;
        if (stream.status() == QDataStream::Ok && rig_count >= 0 && rig_count <= 100000) {
            for (qint32 i = 0; i < rig_count; i++) {
                double rx = 0, ry = 0, px = 0, py = 0;
                MorphVertex v;
                stream >> rx >> ry >> px >> py >> v.parent >> v.weight >> v.size;
                if (stream.status() != QDataStream::Ok)
                    break; // truncated file: no vertices made up from data that is not there
                v.rest = QPointF(rx, ry);
                v.pos = QPointF(px, py);
                stick_data.morph_vertices.append(v);
            }
        }
        RepairMorphRig(stick_data.morph_vertices);
    }
    if (format >= StickData::FREEHAND_LAYERS_MORPH_BINDING) {
        qint32 binding = 0;
        stream >> binding;
        stick_data.morph_binding = binding == qint32(MorphBinding::Bones) ? MorphBinding::Bones : MorphBinding::Circles;
    }
    BreakBadMasks(layers); // as ReadVectorShapes() does
    FitFreehandLayersToGrid(stick_data);
}

QDataStream &operator<<(QDataStream &stream, const StickData &stick_data)
{
    stream << (double)stick_data.z; // explicit double: qreal itself is float on some Qt builds
    stream << stick_data.version;
    stream << stick_data.stick_type;
    stream << stick_data.is_linker;
    stream << stick_data.stepchild;
    stream << stick_data.my_line;
    stream << stick_data.parent_idx;
    // penna e riempimento: una texture è un'immagine come quella di uno stick IMAGE, e va
    // nella tabella del file allo stesso modo. Tutto il RESTO della penna e del pennello
    // continua a passare dall'operatore di Qt, che è l'unico a sapere cosa contengono.
    WriteRecordPen(stream, stick_data.pen);
    WriteRecordBrush(stream, stick_data.brush);
    stream << stick_data.order;
    if (stick_data.version >= 4) {
        // ancoraggio della texture/gradiente: come l'IK sotto, ortogonale allo stick_type
        // e quindi fuori dal blocco type-gated, e version-gated perché un file salvato
        // prima che l'opzione esistesse deve leggere il default (true)
        stream << stick_data.brush_follows_stick;
    }
    if (stick_data.version >= 5) {
        stream << stick_data.texture_tiled;
    }
    if (stick_data.version >= 6) {
        // il pennello del contorno: solo la metà MEMORIZZATA di BrushStroke — colore, diametro
        // e opacità sono quelli della penna, che è già qui sopra, e StrokeBrush() li rimette
        WriteStrokeBrush(stream, stick_data.stroke_brush);
    }
    if (stick_data.version >= 2) {
        // ruolo IK: ortogonale allo stick_type, quindi fuori dal blocco type-gated sotto;
        // version-gated così un file salvato prima che l'IK esistesse (version 1) resta
        // leggibile — ik_start_idx/ik_target_idx sono scratch di (de)serializzazione,
        // ricalcolati da StickFigureData::operator<< appena prima di questa chiamata,
        // esattamente come parent_idx
        stream << stick_data.ik_role;
        stream << stick_data.ik_start_idx;
        stream << stick_data.ik_target_idx;
    }
    if (stick_data.version >= 9) {
        // the Stick Transform: every type has it, so it sits outside the type-gated block. v9 had
        // only the local offset/angle/scale; v10 adds the flips and the global set
        WriteXfBody(stream, stick_data.local_xf);
    }
    if (stick_data.version >= 10) {
        WriteXfFlips(stream, stick_data.local_xf);
        WriteXfBody(stream, stick_data.global_xf);
        WriteXfFlips(stream, stick_data.global_xf);
    }
    if (stick_data.version >= 14)
        stream << stick_data.frozen; // every type has it, like the Stick Transform above
    // A FREEHAND from v13 on is written cropped to its painted pixels (CroppedFreehand(), on a copy:
    // a save during a draw session leaves the session alone) and without its composite, which the
    // reader rebuilds from the layers. The image block's size slot then carries the grid.
    const bool freehand_v13 = stick_data.stick_type == StickData::FREEHAND && stick_data.version >= 13
                              && !stick_data.freehand_layers.isEmpty();
    const StickData::FreehandCrop crop = freehand_v13 ? stick_data.CroppedFreehand() : StickData::FreehandCrop();
    if ((stick_data.stick_type == StickData::CIRCLE) || stick_data.IsImageType() || (stick_data.stick_type == StickData::RECT) || (stick_data.stick_type == StickData::TRAPEZOID) || (stick_data.stick_type == StickData::TAPER) || (stick_data.stick_type == StickData::POLYGON) || (stick_data.stick_type == StickData::MULTILINE) || (stick_data.stick_type == StickData::TEXT) || (stick_data.stick_type == StickData::VECTOR)) {
        if (stick_data.IsImageType()) {
            // stick_img può essere nullo solo per un record ricostruito da un file corrotto:
            // meglio serializzare una QSize vuota che dereferenziare un puntatore nullo
            QSize imgSize = stick_data.stick_img ? stick_data.stick_img->size() : QSize();
            if (freehand_v13)
                imgSize = crop.grid;
            stream << imgSize;
        }
        stream << stick_data.img_angle;
        stream << stick_data.img_angle_offset; // mancava: si azzerava a ogni save/load/clone (vedi paint(): img_angle+img_angle_offset)
        stream << (freehand_v13 ? crop.img_h_scale : stick_data.img_h_scale);
        stream << (freehand_v13 ? crop.img_w_scale : stick_data.img_w_scale);
        stream << (freehand_v13 ? crop.img_offset : stick_data.img_offset);
        stream << stick_data.hard_top;
        stream << stick_data.hard_bottom;

        if (freehand_v13) {
            stream << (qint32)0;  // no image: the composite is derived
            stream << (qint32)-1;
        } else if (stick_data.IsImageType()) {
            stream << (qint32)stick_data.stick_img_list.length();
            stream << (qint32)stick_data.stick_img_list.indexOf(stick_data.stick_img);
            int j = 0;
            for (QImage *i : stick_data.stick_img_list) {
                WriteRecordImage(stream, *i);
                stream << stick_data.img_name_list[j];
                j++;
            }
        }
        if (stick_data.stick_type == StickData::POLYGON || stick_data.stick_type == StickData::MULTILINE) {
            stream << (qint32)stick_data.polygon_points.length();
            for (const QPointF &pt : stick_data.polygon_points)
                stream << pt;
            // curvatura per vertice (entrambi i tipi)
            stream << (qint32)stick_data.vertex_curvatures.length();
            for (float c : stick_data.vertex_curvatures)
                stream << c;
        }
        if (stick_data.stick_type == StickData::MULTILINE) {
            // larghezza per vertice virtuale (interni + 2 estremi), solo MULTILINE
            stream << (qint32)stick_data.vertex_widths.length();
            for (float w : stick_data.vertex_widths)
                stream << w;
            if (stick_data.version >= 7) {
                // rami: il genitore di ogni vertice virtuale (vuota = catena semplice)
                stream << (qint32)stick_data.vertex_parents.length();
                for (qint32 p : stick_data.vertex_parents)
                    stream << p;
            }
            if (stick_data.version >= 8) {
                // tipo di giunto/estremità per vertice (vuota = l'aspetto storico)
                stream << (qint32)stick_data.vertex_caps.length();
                for (qint32 c : stick_data.vertex_caps)
                    stream << c;
            }
        }
        if (stick_data.stick_type == StickData::TEXT) {
            // QFont ha i suoi operatori di stream: famiglia, corpo, grassetto, corsivo,
            // spaziatura fra le lettere e stretch orizzontale viaggiano in un colpo solo
            stream << stick_data.text;
            stream << stick_data.text_font;
            stream << stick_data.text_align;
            stream << stick_data.text_line_spacing;
            stream << stick_data.text_word_wrap;
            if (stick_data.version >= 3)
                stream << stick_data.text_v_stretch; // lo stretch verticale non è nel QFont
        }
        if (stick_data.stick_type == StickData::VECTOR)
            WriteVectorShapes(stream, stick_data); // the type exists from v11 on
        if (stick_data.stick_type == StickData::FREEHAND && stick_data.version >= 12)
            WriteFreehandLayers(stream, freehand_v13 ? crop.layers : stick_data.freehand_layers,
                                stick_data.vector_depth_enabled,
                                freehand_v13 ? crop.morph_vertices : stick_data.morph_vertices,
                                stick_data.morph_binding);
    }
    if (stick_data.version >= 15)
        WriteVariations(stream, stick_data.variations); // trailer, every type

    return stream;
}

/**
 * @details Mirror of operator<< (moved verbatim from StickFigure.cpp). Fills a
 * freshly-constructed record; IMAGE sticks get their image list rebuilt with newly
 * allocated copies, so the record owns everything it points to. No scene attach, no
 * widget update happens here anymore — that is the whole point of the Phase 1 split.
 */
QDataStream &operator>>(QDataStream &stream, StickData &stick_data)
{
    double z_value = 0;
    stream >> z_value; // matches the explicit double written by operator<<, regardless of qreal's local width
    stick_data.z = z_value;
    stream >> stick_data.version;
    // PRIMA di leggere altro: i campi di una versione più nuova non li conosciamo, e
    // leggerli con il layout vecchio sfaserebbe tutto il resto dello stream
    if (RejectNewerVersion(stream, "stick", stick_data.version, StickData::CURRENT_VERSION))
        return stream;
    stream >> stick_data.stick_type;
    stream >> stick_data.is_linker;
    stream >> stick_data.stepchild;
    stream >> stick_data.my_line;
    stream >> stick_data.parent_idx;
    ReadRecordPen(stream, stick_data.pen);
    ReadRecordBrush(stream, stick_data.brush);
    stream >> stick_data.order;
    if (stick_data.version >= 4) {
        stream >> stick_data.brush_follows_stick;
    }
    if (stick_data.version >= 5) {
        stream >> stick_data.texture_tiled;
    }
    if (stick_data.version >= 6) {
        ReadStrokeBrush(stream, stick_data.stroke_brush);
    }
    if (stick_data.version >= 2) {
        stream >> stick_data.ik_role;
        stream >> stick_data.ik_start_idx;
        stream >> stick_data.ik_target_idx;
        // ik_start/ik_target vengono risolti dagli indici più tardi, a livello di
        // StickFigureData::operator>> (stessa fase in cui parent_idx diventa parent)
    }
    if (stick_data.version >= 9) {
        ReadXfBody(stream, stick_data.local_xf);
    }
    if (stick_data.version >= 10) {
        ReadXfFlips(stream, stick_data.local_xf);
        ReadXfBody(stream, stick_data.global_xf);
        ReadXfFlips(stream, stick_data.global_xf);
    }
    if (stick_data.version >= 14)
        stream >> stick_data.frozen;
    if (stick_data.IsImageType() || (stick_data.stick_type == StickData::CIRCLE) || (stick_data.stick_type == StickData::RECT) || (stick_data.stick_type == StickData::TRAPEZOID) || (stick_data.stick_type == StickData::TAPER) || (stick_data.stick_type == StickData::POLYGON) || (stick_data.stick_type == StickData::MULTILINE) || (stick_data.stick_type == StickData::TEXT) || (stick_data.stick_type == StickData::VECTOR)) {
        QSize mysize;
        if (stick_data.IsImageType()) {
            // letta solo per restare allineati al formato: le dimensioni vere arrivano con
            // ogni immagine, e da quando le immagini non sono più preallocate su questa
            // QSize nessuno la usa
            stream >> mysize;
            // a v13 FREEHAND's size is its grid (no composite is stored); anything else ignores it.
            // A size no QImage could hold (a corrupt file) is left unset: FreehandGrid() derives it
            if (stick_data.stick_type == StickData::FREEHAND && stick_data.version >= 13
                    && mysize.width() <= 32767 && mysize.height() <= 32767)
                stick_data.freehand_grid = mysize;
        }
        stream >> stick_data.img_angle;
        stream >> stick_data.img_angle_offset;
        stream >> stick_data.img_h_scale;
        stream >> stick_data.img_w_scale;
        stream >> stick_data.img_offset;
        stream >> stick_data.hard_top;
        stream >> stick_data.hard_bottom;
        if (stick_data.IsImageType()) {
            qint32 numOfImgs;
            qint32 stickImgIdx;
            stream >> numOfImgs;
            stream >> stickImgIdx;
            for (int i = 0; i < numOfImgs; i++) {
                // niente preallocazione su mysize: l'operator>> di QImage ASSEGNA sempre
                // (anche una QImage nulla, su file troncato), quindi il buffer allocato qui
                // veniva buttato subito — a immagine intera, per ogni immagine di ogni frame
                QImage *img = new QImage();
                ReadRecordImage(stream, *img);
                QString name;
                stick_data.stick_img_list.append(img);
                stream >> name;
                stick_data.img_name_list.append(name);
                if (stream.status() != QDataStream::Ok)
                    break; // file troncato: non continuare ad allocare immagini da dati inesistenti
            }
            // l'indice viene dal file: su un file corrotto può essere -1 o fuori range, e
            // indicizzare la lista senza controllo scrive/legge fuori dai limiti
            if (stickImgIdx >= 0 && stickImgIdx < stick_data.stick_img_list.count())
                stick_data.stick_img = stick_data.stick_img_list[stickImgIdx];
            else if (!stick_data.stick_img_list.isEmpty())
                stick_data.stick_img = stick_data.stick_img_list[0];
        }
        if (stick_data.stick_type == StickData::POLYGON || stick_data.stick_type == StickData::MULTILINE) {
            qint32 num_points = 0;
            stream >> num_points;
            for (qint32 i = 0; i < num_points; i++) {
                QPointF pt;
                stream >> pt;
                if (stream.status() != QDataStream::Ok)
                    break; // file troncato/corrotto: non inventare vertici da dati inesistenti
                stick_data.polygon_points.append(pt);
            }
            qint32 num_curvatures = 0;
            stream >> num_curvatures;
            for (qint32 i = 0; i < num_curvatures; i++) {
                float c = 0;
                stream >> c;
                if (stream.status() != QDataStream::Ok)
                    break;
                stick_data.vertex_curvatures.append(c);
            }
        }
        if (stick_data.stick_type == StickData::MULTILINE) {
            qint32 num_widths = 0;
            stream >> num_widths;
            for (qint32 i = 0; i < num_widths; i++) {
                float w = 0;
                stream >> w;
                if (stream.status() != QDataStream::Ok)
                    break;
                stick_data.vertex_widths.append(w);
            }
            if (stick_data.version >= 7) {
                // nessuna validazione qui: MultilineParents() ripiega sulla catena da sé
                qint32 num_parents = 0;
                stream >> num_parents;
                for (qint32 i = 0; i < num_parents; i++) {
                    qint32 p = 0;
                    stream >> p;
                    if (stream.status() != QDataStream::Ok)
                        break;
                    stick_data.vertex_parents.append(p);
                }
            }
            if (stick_data.version >= 8) {
                qint32 num_caps = 0;
                stream >> num_caps;
                for (qint32 i = 0; i < num_caps; i++) {
                    qint32 c = 0;
                    stream >> c;
                    if (stream.status() != QDataStream::Ok)
                        break;
                    // un valore sconosciuto (file corrotto) si disegna come spigolo vivo
                    stick_data.vertex_caps.append(c >= StickData::CAP_SHARP && c <= StickData::CAP_BEVEL
                                                  ? c : qint32(StickData::CAP_SHARP));
                }
            }
        }
        if (stick_data.stick_type == StickData::TEXT) {
            stream >> stick_data.text;
            stream >> stick_data.text_font;
            stream >> stick_data.text_align;
            stream >> stick_data.text_line_spacing;
            stream >> stick_data.text_word_wrap;
            if (stick_data.version >= 3)
                stream >> stick_data.text_v_stretch;
            // font non installato su questa macchina: ripiega su Arial e registra la
            // famiglia mancante. Il prompt lo mostra chi ha avviato il caricamento
            // (MyView::ReportMissingTextFonts()): qui siamo nel layer dati, senza UI
            const QString family = stick_data.text_font.family();
            static const QStringList installed = QFontDatabase::families();
            // installed vuota = font DB non utilizzabile (piattaforma headless senza font):
            // "non lo so" non è "manca", altrimenti riscriveremmo ad Arial ogni text stick
            if (!installed.isEmpty() && !family.isEmpty()
                    && !installed.contains(family, Qt::CaseInsensitive)) {
                if (!missing_text_fonts.contains(family))
                    missing_text_fonts.append(family);
                stick_data.text_font.setFamily("Arial");
            }
        }
        if (stick_data.stick_type == StickData::VECTOR)
            ReadVectorShapes(stream, stick_data);
        if (stick_data.stick_type == StickData::FREEHAND && stick_data.version >= 12)
            ReadFreehandLayers(stream, stick_data);
    }
    if (stick_data.version >= 15)
        ReadVariations(stream, stick_data.variations);
    // a FREEHAND older than v12 (or saved with no layers yet) is its one image: one layer. From
    // v13 on the composite is not stored: rebuilt from the layers here
    if (stick_data.stick_type == StickData::FREEHAND) {
        stick_data.EnsureFreehandLayers();
        if (stick_data.stick_img_list.isEmpty())
            stick_data.RebuildFreehandComposite();
    }
    // before v9 the offset and rotation of IMAGE/POLYGON/TEXT (and an IMAGE's scale) were the
    // img_* fields, which the image panel edited: that panel is the Stick Transform now, so they
    // move into local_xf. Same drawn geometry: local_xf sits exactly where img_offset/
    // img_angle_offset acted (see PolygonTransform(), TextFrame(), paint()).
    // Not FREEHAND: its img_* are the canvas placement, never the user's
    if (stick_data.version < 9 && (stick_data.stick_type == StickData::IMAGE
                                   || stick_data.stick_type == StickData::POLYGON
                                   || stick_data.stick_type == StickData::TEXT)) {
        QPointF offset = stick_data.img_offset;
        if (stick_data.stick_type == StickData::TEXT)
            offset = QPointF(-offset.y(), offset.x()); // the text frame is turned by 90°: x runs along the stick
        stick_data.local_xf.offset = offset;
        stick_data.local_xf.angle = stick_data.img_angle_offset;
        stick_data.img_offset = QPointF(0, 0);
        stick_data.img_angle_offset = 0;
        if (stick_data.stick_type == StickData::IMAGE
                && stick_data.img_w_scale > 0 && stick_data.img_h_scale > 0) { // > 0: see ReadXfBody()
            stick_data.local_xf.scale = QPointF(stick_data.img_w_scale, stick_data.img_h_scale);
            stick_data.img_w_scale = 1;
            stick_data.img_h_scale = 1;
        }
    }
    // i campi più nuovi della versione letta valgono ora il loro default: il record è
    // completo nel formato corrente. Lasciarlo alla versione del file faceva sì che
    // operator<< saltasse quei campi al prossimo salvataggio, perdendo ciò che vi si è
    // impostato dopo il caricamento (rami, texture_tiled, stroke_brush...)
    stick_data.version = StickData::CURRENT_VERSION;
    return stream;
}
