#include "stkformat.h"
#include "stickfiguredata.h"
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QtEndian>
#include <QtMath>
#include <algorithm>
#include <cstring>
// the zlib Qt itself uses (Qt Core exports it on Windows); system zlib otherwise (-lz, SAM.pro)
#if __has_include(<QtZlib/zlib.h>)
#include <QtZlib/zlib.h>
#else
#include <zlib.h>
#endif

/**
 * @details Implements STK_IMPORT_EXPORT_PLAN.md. Layout knowledge is concentrated in
 * the Parse/Write helpers; both .stk variants funnel into one intermediate segment
 * list (joint tree with absolute angles) and one BuildFigure() that produces the
 * StickFigureData, so the mapping rules exist in exactly one place.
 */
namespace {

// ---------------------------------------------------------------- byte cursor ----

/**
 * @brief Bounds-checked reader over a byte buffer, little- or big-endian.
 *
 * Every primitive read checks the remaining size and latches a fail flag instead of
 * reading out of bounds; callers check Failed() at section boundaries (same hardening
 * philosophy as the QDataStream status checks in the *Data operator>>).
 */
class ByteCursor
{
public:
    ByteCursor(const QByteArray &buffer, bool big_endian)
        : data(buffer), big(big_endian) {}

    quint8 U8()   { return Fixed<quint8>(); }
    quint16 U16() { return Fixed<quint16>(); }
    qint16 I16()  { return Fixed<qint16>(); }
    qint32 I32()  { return Fixed<qint32>(); }
    float F32()   { quint32 u = Fixed<quint32>(); float f;  std::memcpy(&f, &u, 4); return f; }
    double F64()  { quint64 u = Fixed<quint64>(); double d; std::memcpy(&d, &u, 8); return d; }
    quint64 U64() { return Fixed<quint64>(); }
    void Skip(qint64 count)
    {
        if (fail || count < 0 || pos + count > data.size()) { fail = true; return; }
        pos += count;
    }
    QByteArray Bytes(qint64 count)
    {
        qint64 start = pos;
        Skip(count);
        return fail ? QByteArray() : data.mid(start, count);
    }
    void Fail() { fail = true; }
    qint64 Pos() const { return pos; }
    bool Failed() const { return fail; }
    bool AtEnd() const { return pos >= data.size(); }
    qint64 Remaining() const { return data.size() - pos; }

private:
    template<typename T> T Fixed()
    {
        if (fail || pos + qint64(sizeof(T)) > data.size()) { fail = true; return T(); }
        T value;
        std::memcpy(&value, data.constData() + pos, sizeof(T));
        pos += sizeof(T);
        return big ? qFromBigEndian(value) : qFromLittleEndian(value);
    }

    const QByteArray &data;
    qint64 pos = 0;
    bool big = false;
    bool fail = false;
};

/**
 * @brief Little-endian append-only writer (both .stk output variants are LE).
 */
class ByteWriter
{
public:
    void U8(quint8 v)   { out.append(char(v)); }
    void U16(quint16 v) { Fixed<quint16>(v); }
    void I16(qint16 v)  { Fixed<qint16>(v); }
    void I32(qint32 v)  { Fixed<qint32>(v); }
    void F32(float v)   { quint32 u; std::memcpy(&u, &v, 4); Fixed<quint32>(u); }
    void F64(double v)  { quint64 u; std::memcpy(&u, &v, 8); Fixed<quint64>(u); }
    QByteArray out;

private:
    template<typename T> void Fixed(T v)
    {
        T le = qToLittleEndian(v);
        out.append(reinterpret_cast<const char *>(&le), sizeof(T));
    }
};

// --------------------------------------------------------------- zlib helpers ----

/**
 * @brief Inflates a raw zlib stream using qUncompress (which wants a 4-byte
 *        big-endian expected-size prefix; Qt grows the buffer itself if the hint is
 *        low, so one generous hint suffices).
 */
QByteArray DecompressZlib(const QByteArray &zlib_stream)
{
    if (zlib_stream.size() < 2)
        return QByteArray();
    quint32 hint = quint32(qMin<qint64>(qint64(zlib_stream.size()) * 20 + 1024, 64 * 1024 * 1024));
    QByteArray framed;
    framed.append(char((hint >> 24) & 0xFF));
    framed.append(char((hint >> 16) & 0xFF));
    framed.append(char((hint >> 8) & 0xFF));
    framed.append(char(hint & 0xFF));
    framed.append(zlib_stream);
    return qUncompress(framed);
}

/**
 * @brief Deflates to a raw zlib stream (qCompress output minus its 4-byte size prefix).
 */
QByteArray CompressZlib(const QByteArray &plain)
{
    return qCompress(plain, 9).mid(4);
}

// ------------------------------------------------------ intermediate segments ----

/**
 * @brief One STK segment in the format-neutral intermediate both .stk variants parse
 *        into: a joint-tree edge with absolute direction (plan §4.0).
 */
struct StkSegment
{
    int parent_joint = 0;      ///< 0 = origin, k = end of segment k (1-based)
    double length = 0;
    double angle = 0;          ///< radians, absolute, +x axis, y-down
    double thickness = 0;
    int type = 0;              ///< modern type byte (v2 maps its 0/1 onto the same values)
    bool is_static = false;
    QColor color = QColor(0, 0, 0, 255);
    int draw_position = 0;     ///< rank in the figure's draw order (defaults to file order)
};

/**
 * @brief One polygon fill in the format-neutral intermediate (STK section B and the
 *        .nodes trailer both resolve their joint/node references into this).
 */
struct StkPolyfill
{
    QColor color = QColor(0, 0, 0, 255);
    QList<int> joints;         ///< STK joint indices (0 = origin, k = end of segment k)
    int draw_position = 0;     ///< rank in the figure-wide draw order
};

/**
 * @brief Appends `stick` to the children list of every ancestor, replicating the
 *        flattened all-descendants invariant (see StickFigure::EndDrawing()).
 */
void AppendToAncestors(StickData *stick)
{
    for (StickData *ancestor = stick->parent; ancestor; ancestor = ancestor->parent)
        ancestor->children.append(stick);
}

/**
 * @brief Builds a POLYGON StickData from absolute vertex positions.
 * @param verts polygon outline, absolute figure coordinates, in order.
 * @param anchor joint the stick attaches to (becomes my_line.p1(), so the stick is
 *        exactly welded to its parent's free end).
 * @param fill polygon fill color; the outline is Qt::NoPen (foreign fills have none).
 * @param z figure-wide depth.
 * @return heap-allocated stick; the caller wires parent/stepchild/children.
 *
 * The foreign fills deform with every joint they reference; a POLYGON stick attaches
 * to ONE joint and moves rigidly with it — the shape is exact at import time, the
 * animation behavior is the (warned) approximation.
 */
StickData *MakePolygonStick(const QVector<QPointF> &verts, const QPointF &anchor,
                            const QColor &fill, double z)
{
    // base line: from the anchor to the first vertex not sitting on it, so the local
    // frame has a usable length; fully degenerate outlines get a unit base line
    QPointF far_vertex = anchor + QPointF(1, 0);
    for (const QPointF &v : verts) {
        if (QLineF(anchor, v).length() > 0.001) {
            far_vertex = v;
            break;
        }
    }
    StickData *stick = new StickData();
    stick->stick_type = StickData::POLYGON;
    stick->my_line = QLineF(anchor, far_vertex);
    stick->img_angle = float(-qAtan2(stick->my_line.dx(), stick->my_line.dy()) * 180.0 / M_PI);
    QPen pen(fill);
    pen.setStyle(Qt::NoPen);
    stick->pen = pen;
    stick->brush = QBrush(fill);
    stick->z = z;
    QTransform inverse = stick->PolygonTransform().inverted();
    for (const QPointF &v : verts)
        stick->polygon_points.append(inverse.map(v));
    return stick;
}

/**
 * @brief Bounding box of every stick line of a figure (null rect for an empty figure).
 */
QRectF FigureBounds(const StickFigureData *figure)
{
    QRectF bounds;
    for (StickData *stick : figure->stick_list) {
        QRectF line_box = QRectF(stick->my_line.p1(), stick->my_line.p2()).normalized();
        bounds = bounds.isNull() ? line_box : bounds.united(line_box);
    }
    return bounds;
}

/**
 * @brief Moves every stick line of a figure by `delta` (polygon vertices are local to
 *        the line, so they follow).
 */
void TranslateFigure(StickFigureData *figure, const QPointF &delta)
{
    for (StickData *stick : figure->stick_list)
        stick->my_line.translate(delta);
}

/**
 * @brief Recenters every stick line so the figure's bounding box lands on
 *        `target_center` (foreign formats are origin-relative, plan §4).
 */
void RecenterFigure(StickFigureData *figure, const QPointF &target_center)
{
    if (figure->stick_list.isEmpty())
        return;
    TranslateFigure(figure, target_center - FigureBounds(figure).center());
}

/**
 * @brief Sets stick_type/pen/brush/img fields from a modern-STK type byte and color
 *        (plan §4 mapping table). Returns false for unknown type values (caller
 *        counts them for the warning; the stick is already set up as a plain line).
 */
bool ApplySegmentStyle(StickData *stick, int type, const QColor &color, double thickness)
{
    QPen pen(color);
    pen.setWidthF(thickness);
    if (thickness == 0.0)
        pen.setStyle(Qt::NoPen); // invisible handle-carrier segments (e.g. Chuck's root)
    bool known = true;
    switch (type) {
    case 0:
        stick->stick_type = StickData::LINE;
        pen.setCapStyle(Qt::RoundCap);
        break;
    case 6:
        stick->stick_type = StickData::LINE;
        pen.setCapStyle(Qt::SquareCap);
        break;
    case 1:
    case 3:
    case 4:
        stick->stick_type = StickData::CIRCLE;
        stick->img_w_scale = 1;
        stick->img_h_scale = 1;
        stick->brush = (type == 1) ? QBrush(Qt::white)
                     : (type == 3) ? QBrush(color)
                                   : QBrush(Qt::NoBrush);
        break;
    default:
        stick->stick_type = StickData::LINE;
        pen.setCapStyle(Qt::RoundCap);
        known = false;
        break;
    }
    stick->pen = pen;
    if (stick->stick_type == StickData::CIRCLE) {
        QLineF line = stick->my_line;
        stick->img_angle = float(-qAtan2(line.dx(), line.dy()) * 180.0 / M_PI); // StickFigure.cpp:148 convention
    }
    return known;
}

/**
 * @brief Turns the intermediate segment list into a StickFigureData: forward
 *        kinematics for the joints, one StickData per segment, tree pointers with
 *        the stepchild rule for origin-attached segments (plan §4).
 */
StickFigureData *BuildFigure(const QList<StkSegment> &segments,
                             const QList<StkPolyfill> &polyfills, const QString &name,
                             const QPointF &target_center, QStringList *warnings)
{
    QVector<QPointF> joints(segments.count() + 1);
    joints[0] = QPointF(0, 0);
    for (int i = 0; i < segments.count(); i++) {
        const StkSegment &seg = segments[i];
        joints[i + 1] = joints[seg.parent_joint]
                + QPointF(seg.length * qCos(seg.angle), seg.length * qSin(seg.angle));
    }

    StickFigureData *figure = new StickFigureData();
    figure->name = name;
    int unknown_types = 0;
    for (int i = 0; i < segments.count(); i++) {
        const StkSegment &seg = segments[i];
        StickData *stick = new StickData();
        stick->my_line = QLineF(joints[seg.parent_joint], joints[i + 1]);
        if (!ApplySegmentStyle(stick, seg.type, seg.color, seg.thickness))
            unknown_types++;
        stick->z = seg.draw_position / 100.0;
        if (i == 0) {
            stick->parent = nullptr;
            figure->master_stick = stick;
        } else if (seg.parent_joint == 0) {
            // attached at the origin = at the master's P1: the stepchild rule
            stick->parent = figure->master_stick;
            stick->stepchild = true;
        } else {
            stick->parent = figure->stick_list[seg.parent_joint - 1];
            stick->stepchild = stick->parent->stepchild; // children of a stepchild are stepchildren
        }
        AppendToAncestors(stick);
        stick->frozen = seg.is_static;
        figure->stick_list.append(stick);
    }
    figure->current_stick = figure->master_stick;

    // polyfills → POLYGON sticks anchored at their first joint (ParseModernStk has
    // already bounds-checked every joint index against the segment count)
    int poly_imported = 0;
    for (const StkPolyfill &poly : polyfills) {
        if (poly.joints.isEmpty())
            continue;
        QVector<QPointF> verts;
        for (int joint : poly.joints)
            verts.append(joints[joint]);
        int anchor_joint = poly.joints.first();
        StickData *stick = MakePolygonStick(verts, joints[anchor_joint], poly.color,
                                            poly.draw_position / 100.0);
        if (anchor_joint == 0) {
            stick->parent = figure->master_stick; // origin-attached: the stepchild rule
            stick->stepchild = true;
        } else {
            stick->parent = figure->stick_list[anchor_joint - 1];
            stick->stepchild = stick->parent->stepchild;
        }
        AppendToAncestors(stick);
        figure->stick_list.append(stick);
        poly_imported++;
    }
    if (poly_imported > 0)
        warnings->append(QObject::tr("%1 polygon fill(s) imported as polygon sticks (each attached to one joint; it moves rigidly with it instead of deforming).")
                         .arg(poly_imported));

    if (unknown_types > 0)
        warnings->append(QObject::tr("%1 segment(s) of unknown type imported as plain sticks.")
                         .arg(unknown_types));
    RecenterFigure(figure, target_center);
    return figure;
}

/**
 * @brief Shared numeric plausibility check for foreign floats (plan §4 defensive rules).
 */
bool SaneSegment(double length, double angle, double thickness)
{
    return qIsFinite(length) && qIsFinite(angle) && qIsFinite(thickness)
            && qAbs(length) <= 1e6 && qAbs(thickness) <= 1e6 && qAbs(angle) <= 1e3
            && length >= 0 && thickness >= 0;
}

// ------------------------------------------------------- modern .stk parsing ----

/**
 * @brief Parses the decompressed payload of a modern (Pivot 3/4/5) .stk file
 *        (plan §2.2-§2.6).
 */
bool ParseModernStk(const QByteArray &payload, QList<StkSegment> *segments,
                    QList<StkPolyfill> *polyfills, QStringList *warnings, QString *error)
{
    ByteCursor cur(payload, false);
    quint8 flags = cur.U8();
    // unknown-layout guard: bit 7 must be set (feature absent), bit 6 cleared
    if ((flags & 0x80) == 0 || (flags & 0x40) != 0) {
        *error = QObject::tr("Unsupported STK variant (feature flags 0x%1).").arg(flags, 2, 16, QChar('0'));
        return false;
    }
    bool has_type    = !(flags & 0x01);
    bool has_static  = !(flags & 0x02);
    bool has_color   = !(flags & 0x04);
    bool has_opacity = !(flags & 0x08);
    bool has_poly    = !(flags & 0x10);
    bool has_ids     = !(flags & 0x20); // each segment carries its own u16 id (plan §2.2)

    qint32 count = cur.I32();
    if (cur.Failed() || count < 1 || count > 65535) {
        *error = QObject::tr("Invalid STK segment count.");
        return false;
    }
    QHash<int, int> joint_of_id; // explicit id -> joint (file index + 1); only with has_ids
    for (int i = 0; i < count; i++) {
        StkSegment seg;
        if (i > 0)
            seg.parent_joint = cur.U16();
        if (has_ids) {
            // parents name ids, not file positions: translate through the ids seen so far
            int id = cur.U16();
            if (seg.parent_joint != 0)
                seg.parent_joint = joint_of_id.value(seg.parent_joint, count + 1); // unknown -> rejected below
            if (id == 0 || joint_of_id.contains(id)) {
                *error = QObject::tr("Corrupt STK file: segment %1 has an invalid or duplicate id.").arg(i + 1);
                return false;
            }
            joint_of_id.insert(id, i + 1);
        }
        if (seg.parent_joint > i) { // may only reference earlier segments (or 0 = origin)
            *error = QObject::tr("Corrupt STK file: segment %1 references a later segment.").arg(i + 1);
            return false;
        }
        seg.length = cur.F32();
        seg.angle = cur.F64();
        seg.thickness = cur.F32();
        if (has_type)
            seg.type = cur.U8();
        if (has_static)
            seg.is_static = cur.U8() != 0;
        if (has_color) {
            int r = cur.U8(), g = cur.U8(), b = cur.U8();
            seg.color = QColor(r, g, b);
        }
        if (has_opacity) {
            // 0 = opaque; non-zero = transparency amount (plan §2.3 hypothesis)
            int transparency = cur.U8();
            seg.color.setAlpha(transparency == 0 ? 255 : 255 - transparency);
        }
        seg.draw_position = i;
        if (cur.Failed() || !SaneSegment(seg.length, seg.angle, seg.thickness)) {
            *error = QObject::tr("Corrupt or truncated STK file (segment %1).").arg(i + 1);
            return false;
        }
        segments->append(seg);
    }

    // section A: unknown semantics, fixed entry size — skip (plan §2.4)
    quint16 count_a = cur.U16();
    cur.Skip(qint64(count_a) * 10);

    // section B: polyfills → POLYGON sticks (plan §2.5; BuildFigure does the mapping)
    quint16 poly_count = cur.U16();
    for (int p = 0; p < poly_count && !cur.Failed(); p++) {
        StkPolyfill poly;
        quint16 vert_count = cur.U16();
        int r = cur.U8(), g = cur.U8(), b = cur.U8();
        int transparency = cur.U8(); // 0 = opaque, like the segment opacity byte (§2.3)
        poly.color = QColor(r, g, b, transparency == 0 ? 255 : 255 - transparency);
        for (int v = 0; v < vert_count && !cur.Failed(); v++) {
            int joint = cur.U16();
            // ponytail: assumes polyfill joints name segment ids too when has_ids (no sample has both)
            if (has_ids && joint != 0)
                joint = joint_of_id.value(joint, count + 1); // unknown id -> rejected below
            if (joint > count) {
                *error = QObject::tr("Corrupt STK file: polygon fill %1 references a missing joint.").arg(p + 1);
                return false;
            }
            poly.joints.append(joint);
        }
        poly.draw_position = count + p; // default: after every segment (overridden by section C)
        polyfills->append(poly);
    }
    if (cur.Failed()) {
        *error = QObject::tr("Corrupt or truncated STK file (polyfill section).");
        return false;
    }

    // section C: draw order permutation, present only with the polyfill feature (plan §2.6)
    // ponytail: with has_ids, entries read as file indices, not id-1; dino.stk can't tell
    // them apart (ids mostly equal index+1). Render a sample with reordered ids if it matters.
    if (has_poly) {
        for (int k = 0; k < count + int(poly_count); k++) {
            int id = cur.U16();
            if (id < count)
                (*segments)[id].draw_position = k; // entry k = drawable drawn k-th
            else if (id - count < polyfills->count())
                (*polyfills)[id - count].draw_position = k;
        }
        if (cur.Failed()) {
            *error = QObject::tr("Corrupt or truncated STK file (draw-order section).");
            return false;
        }
    }
    if (!cur.AtEnd())
        warnings->append(QObject::tr("%1 unrecognized trailing byte(s) ignored.").arg(cur.Remaining()));
    return true;
}

// ----------------------------------------------------------- v2 .stk parsing ----

/**
 * @brief Parses a legacy Pivot ≤2.2.5 file: u8 version, u8 count, fixed 24-byte
 *        records (plan §2.8). `raw` is the whole uncompressed file.
 */
bool ParseV2Stk(const QByteArray &raw, QList<StkSegment> *segments, QString *error)
{
    ByteCursor cur(raw, false);
    quint8 version = cur.U8();
    quint8 count = cur.U8();
    if (version != 1 || count < 1 || raw.size() != 2 + 24 * count) {
        *error = QObject::tr("Not a supported STK file (supported: Pivot 2 and Pivot 3/4/5 stickfigures).");
        return false;
    }
    for (int i = 0; i < count; i++) {
        StkSegment seg;
        seg.parent_joint = cur.U8();
        quint16 id = cur.U16();
        quint8 unknown_a = cur.U8();
        seg.length = cur.F32();
        seg.angle = cur.F64();
        seg.thickness = cur.F32();
        quint8 type = cur.U8();
        seg.is_static = cur.U8() != 0;
        quint16 unknown_b = cur.U16();
        if (cur.Failed() || id != i + 1 || seg.parent_joint > i
                || !SaneSegment(seg.length, seg.angle, seg.thickness)) {
            *error = QObject::tr("Corrupt Pivot 2 STK file (segment %1).").arg(i + 1);
            return false;
        }
        Q_UNUSED(unknown_a);
        Q_UNUSED(unknown_b);
        seg.type = (type == 1) ? 1 : 0; // v2 has only stick/circle; map onto the modern values
        seg.draw_position = i;
        segments->append(seg);
    }
    return true;
}

// ----------------------------------------------------------- .piv parsing ----

/**
 * @brief One entry of a .piv figure table (plan §2.10): the figure's definition in the
 *        format-neutral intermediate, parents already resolved to joint indices.
 */
struct PivFigureType
{
    QList<StkSegment> segments;
    QList<StkPolyfill> polyfills;
    bool has_media = false;    ///< v4 sprite segments: every instance carries one extra byte
    int bends = 0;             ///< non-zero bends of the definition (imported straight)
    QString name;
    QHash<int, int> joint_of_id; ///< segment id -> joint (index + 1), for join handles
};

/**
 * @brief One figure instance of a .piv's first frame, posed and coloured (plan §2.10).
 */
struct PivInstance
{
    QList<StkSegment> segments;
    QList<StkPolyfill> polyfills;
    QPointF origin;            ///< canvas position of its joint 0
    int type_index = 0;        ///< into the figure table (slot - 2)
    int join_object = -1;      ///< object it hangs from (index in the frame), -1 = none
    int join_handle = 0;       ///< that object's segment id it hangs from (0 = its origin)
    int z_base = 0;            ///< draw positions taken by the objects drawn before it
};

/**
 * @brief Reads a u8-length Latin-1 string (Pivot writes cp1252; close enough for names).
 */
QString ReadString8(ByteCursor &cur)
{
    return QString::fromLatin1(cur.Bytes(cur.U8()));
}

/**
 * @brief Skips a Windows BMP blob, whose own header carries its total size.
 */
void SkipBmp(ByteCursor &cur)
{
    quint8 b = cur.U8(), m = cur.U8();
    qint32 size = cur.I32();
    if (b != 'B' || m != 'M' || size < 14) {
        cur.Fail();
        return;
    }
    cur.Skip(qint64(size) - 6);
}

/**
 * @brief Skips a blob stored as "u64 absolute end offset, then the bytes up to it".
 */
void SkipToStoredEnd(ByteCursor &cur)
{
    quint64 end = cur.U64();
    if (end > quint64(cur.Pos() + cur.Remaining())) {
        cur.Fail();
        return;
    }
    cur.Skip(qint64(end) - cur.Pos());
}

/**
 * @brief Skips background slots 1..count-1 (slot 0 is the implicit white one; plan §2.10).
 *        Only their name and size matter: backgrounds are not imported.
 */
void SkipPivBackgrounds(ByteCursor &cur, int version, int count)
{
    // ponytail: no sample has a background; layouts are from the StykAnimate codec notes
    for (int i = 1; i < count && !cur.Failed(); i++) {
        quint8 kind = cur.U8();
        if (version == 4 && kind == 0)
            SkipBmp(cur);
        else if (kind <= 1)
            SkipToStoredEnd(cur);   // v4 JPEG, v5 image
        else if (version == 5 && kind == 2)
            cur.Skip(4);            // solid colour
        else if (version == 5 && kind <= 4)
            cur.Skip(8 + 16);       // gradient: two colours, two points
        else
            cur.Fail();
        ReadString8(cur);
    }
}

/**
 * @brief Translates a segment's parent id into a joint index (0 = origin) and records the
 *        segment's own id. False for an id that is zero or repeated, or a parent not yet seen.
 */
bool LinkSegmentId(int parent_id, int id, int index, QHash<int, int> *joint_of_id, int *parent_joint)
{
    if ((parent_id != 0 && !joint_of_id->contains(parent_id)) || id == 0 || joint_of_id->contains(id))
        return false;
    *parent_joint = parent_id == 0 ? 0 : joint_of_id->value(parent_id);
    joint_of_id->insert(id, index + 1);
    return true;
}

/**
 * @brief Reads one Pivot 4 figure definition (plan §2.10): u8 count, the 24-byte records
 *        of the Pivot 2 .stk, optional sprites, name. Colours come from the instances.
 */
bool ReadPivFigureV4(ByteCursor &cur, PivFigureType *type, int *sprite_segments, QString *error)
{
    int count = cur.U8();
    if (cur.Failed() || count < 1) {
        *error = QObject::tr("Corrupt PIV file (figure table).");
        return false;
    }
    QHash<int, int> joint_of_id;
    for (int i = 0; i < count; i++) {
        StkSegment seg;
        int parent_id = cur.U8();
        int id = cur.U8();
        cur.Skip(2);
        seg.length = cur.F32();
        seg.angle = cur.F64();
        seg.thickness = cur.F32();
        seg.type = cur.U8();
        seg.is_static = cur.U8() != 0;
        cur.Skip(2);
        if (seg.type == 2) {        // sprite segment: sprite index + flip, image dropped
            cur.Skip(2);
            type->has_media = true;
            seg.type = 0;
            (*sprite_segments)++;
        }
        seg.draw_position = i;
        if (cur.Failed() || !LinkSegmentId(parent_id, id, i, &joint_of_id, &seg.parent_joint)) {
            *error = QObject::tr("Corrupt PIV file (figure segment %1).").arg(i + 1);
            return false;
        }
        type->segments.append(seg);
    }
    if (type->has_media) {
        int sprites = cur.U8();
        for (int s = 0; s < sprites && !cur.Failed(); s++) {
            cur.Skip(4);            // transparent colour
            SkipBmp(cur);
        }
    }
    type->name = ReadString8(cur);
    type->joint_of_id = joint_of_id;
    return !cur.Failed();
}

/**
 * @brief Reads one Pivot 5 figure definition (plan §2.10): the .stk flag byte and record
 *        layout (with a parent field on the root too), bends, polyfills, draw order,
 *        optional outline style, name.
 */
bool ReadPivFigureV5(ByteCursor &cur, PivFigureType *type, QString *error)
{
    quint8 flags = cur.U8();
    int count = cur.U16();
    if (cur.Failed() || count < 1) {
        *error = QObject::tr("Corrupt PIV file (figure table).");
        return false;
    }
    QHash<int, int> joint_of_id;
    for (int i = 0; i < count; i++) {
        StkSegment seg;
        int parent_id = cur.U16();
        int id = (flags & 0x20) ? i + 1 : cur.U16();
        seg.length = cur.F32();
        seg.angle = cur.F64();
        seg.thickness = cur.F32();
        seg.type = (flags & 0x01) ? 0 : cur.U8();
        seg.is_static = (flags & 0x02) ? false : (cur.U8() & 1);
        if (!(flags & 0x04)) {
            int r = cur.U8(), g = cur.U8(), b = cur.U8();
            seg.color = QColor(r, g, b);
        }
        if (!(flags & 0x08))
            seg.color.setAlpha(255 - cur.U8());
        if (!(flags & 0x80) && cur.U8() != 0)
            cur.Skip(4);            // secondary (outline) colour: not imported
        if (seg.type == 2 || seg.type == 5) {
            // their side tables (bitmaps, glyph outlines) have no fixed size to skip safely
            *error = QObject::tr("PIV figures with image or text segments are not supported.");
            return false;
        }
        seg.draw_position = i;
        if (cur.Failed() || !LinkSegmentId(parent_id, id, i, &joint_of_id, &seg.parent_joint)) {
            *error = QObject::tr("Corrupt PIV file (figure segment %1).").arg(i + 1);
            return false;
        }
        type->segments.append(seg);
    }
    int bend_count = cur.U16();
    for (int b = 0; b < bend_count && !cur.Failed(); b++) {
        cur.U16();
        if (cur.F64() != 0.0)
            type->bends++;
    }
    int poly_count = cur.U16();
    for (int p = 0; p < poly_count && !cur.Failed(); p++) {
        StkPolyfill poly;
        int vert_count = cur.U16();
        int r = cur.U8(), g = cur.U8(), b = cur.U8();
        poly.color = QColor(r, g, b, 255 - cur.U8());
        for (int v = 0; v < vert_count && !cur.Failed(); v++) {
            int id = cur.U16();
            if (id != 0 && !joint_of_id.contains(id)) {
                *error = QObject::tr("Corrupt PIV file: polygon fill %1 references a missing segment.").arg(p + 1);
                return false;
            }
            poly.joints.append(id == 0 ? 0 : joint_of_id.value(id));
        }
        poly.draw_position = count + p;
        type->polyfills.append(poly);
    }
    if (!(flags & 0x10)) {          // draw order, same meaning as .stk section C (plan §2.6)
        for (int k = 0; k < count + poly_count; k++) {
            int id = cur.U16();
            if (id < count)
                type->segments[id].draw_position = k;
            else if (id - count < type->polyfills.count())
                type->polyfills[id - count].draw_position = k;
        }
    }
    if (flags & 0x40)
        cur.Skip(4 + 3 + 1);        // figure-wide outline style: not imported
    type->name = ReadString8(cur);
    type->joint_of_id = joint_of_id;
    if (cur.Failed()) {
        *error = QObject::tr("Corrupt or truncated PIV file (figure table).");
        return false;
    }
    return true;
}

/**
 * @brief Colour of a Pivot instance applied to one segment/fill colour (plan §2.10).
 * @details Pivot 4 figures have no colours of their own: the instance colour is the colour
 * (a value with the top bit set means black). Pivot 5 keeps the figure's colours and blends
 * them towards the instance colour by the top byte (0 = untouched).
 */
QColor PivInstanceColor(const QColor &own, quint32 instance_color, int version, int transparency)
{
    QColor tint(instance_color & 0xFF, (instance_color >> 8) & 0xFF, (instance_color >> 16) & 0xFF);
    QColor result = own;
    if (version == 4) {
        result = instance_color >= 0x80000000u ? QColor(Qt::black) : tint;
        result.setAlpha(own.alpha());
    } else {
        // ponytail: linear mix by the top byte is a guess (every sample has 0)
        double mix = (instance_color >> 24) / 255.0;
        result.setRgbF(own.redF() + (tint.redF() - own.redF()) * mix,
                       own.greenF() + (tint.greenF() - own.greenF()) * mix,
                       own.blueF() + (tint.blueF() - own.blueF()) * mix, own.alphaF());
    }
    result.setAlpha(result.alpha() * (255 - transparency) / 255);
    return result;
}

// ------------------------------------------------------------- .stk writing ----

/**
 * @brief One stick resolved to STK terms during export (shared by both variants).
 */
struct ExportSegment
{
    int parent_joint = 0;
    double length = 0;
    double angle = 0;
    double thickness = 0;
    int type = 0;
    bool is_static = false;   ///< the stick is frozen (StickData::frozen)
    QColor color = QColor(0, 0, 0, 255);
};

/**
 * @brief One POLYGON stick resolved to an STK section-B polyfill: the vertices ride as
 *        extra invisible zero-thickness segments (the standard Pivot idiom for solid
 *        shapes) and the fill references their free-end joints.
 */
struct ExportPolyfill
{
    QColor color = QColor(0, 0, 0, 255);
    QList<int> joint_ids;     ///< 1-based segment ids of the vertex carriers, outline order
    int after_file_id = 0;    ///< 0-based file id of the polygon's skeleton segment (section C slot)
};

/**
 * @brief True when a brush is already a single colour, i.e. needs no flattening on export.
 * @param brush the fill (or a pen's paint) to classify.
 * @return true for Qt::SolidPattern and Qt::NoBrush, false for a gradient or a texture.
 *
 * Used only to count how many sticks the export had to simplify, so the user gets one
 * warning instead of silence.
 */
bool IsFlatPaint(const QBrush &brush)
{
    return brush.style() == Qt::NoBrush || brush.style() == Qt::SolidPattern;
}

/**
 * @brief Reduces any brush to the one colour the foreign formats can carry.
 * @param brush the fill (or a pen's paint) to flatten.
 * @return a representative colour: a gradient's FIRST stop, a texture's average pixel, or
 *         the brush's own colour for a solid or a hatch pattern.
 *
 * @details Neither .stk (Pivot) nor .nodes has any notion of a fill beyond a flat colour,
 * so the pattern/gradient/image fills have to be dropped on the way out. They are dropped
 * to something recognizable rather than to QBrush::color(), which for a gradient or a
 * texture brush is an unset default (black) and would turn every gradient-filled figure
 * into a black one. The native formats (.sam, .stck, .samlib) keep the real brush — see
 * StickData::brush.
 *
 * ponytail: first stop / box-filter average. Both are approximations of "what colour is
 * this, roughly", which is all the target formats can express; a perceptual average or a
 * mid-stop sample would be more code for a lossy field either way.
 */
QColor FlattenFill(const QBrush &brush)
{
    switch (brush.style()) {
    case Qt::LinearGradientPattern:
    case Qt::RadialGradientPattern:
    case Qt::ConicalGradientPattern: {
        // il brush arriva anche da file: non dare per scontato che il gradiente ci sia
        const QGradient *gradient = brush.gradient();
        if (!gradient)
            return brush.color();
        const QGradientStops stops = gradient->stops();
        return stops.isEmpty() ? brush.color() : stops.first().second;
    }
    case Qt::TexturePattern: {
        const QImage tile = brush.textureImage();
        if (tile.isNull())
            return brush.color();
        // scalare a 1x1 con lo smooth scale di Qt (filtro a media) dà il colore medio
        return QColor::fromRgba(tile.scaled(1, 1, Qt::IgnoreAspectRatio,
                                            Qt::SmoothTransformation).pixel(0, 0));
    }
    default:
        return brush.color(); // tinta unita, retini (Dense*/Cross/...), NoBrush
    }
}

/**
 * @brief Orders the figure's sticks parent-before-child, preferring lower z among the
 *        ready ones (plan §5: preserves draw order without a section C), and resolves
 *        each to STK fields via the §5.1 mapping table.
 */
bool ResolveExportSegments(const StickFigureData &figure, QList<ExportSegment> *segments,
                           QList<ExportPolyfill> *polyfills, QStringList *warnings,
                           QString *error)
{
    const QList<StickData *> &sticks = figure.stick_list;
    StickData *master = figure.master_stick ? figure.master_stick : sticks.first();

    // topological emission order: master first (STK segment 1 IS the origin segment),
    // then repeatedly the lowest-z stick whose parent has been emitted
    QList<StickData *> order;
    QSet<StickData *> ordered;
    QList<StickData *> pending = sticks;
    pending.removeAll(master);
    order.append(master);
    ordered.insert(master);
    while (!pending.isEmpty()) {
        int best = -1;
        for (int i = 0; i < pending.count(); i++) {
            StickData *candidate = pending[i];
            if (candidate->parent && !ordered.contains(candidate->parent))
                continue;
            if (best < 0 || candidate->z < pending[best]->z)
                best = i;
        }
        if (best < 0) { // parent outside the figure: broken tree
            *error = QObject::tr("The figure's stick tree is inconsistent; cannot export.");
            return false;
        }
        StickData *next = pending.takeAt(best);
        ordered.insert(next);
        order.append(next);
    }

    // joint_of[stick] = 1-based id of the segment whose free end carries the stick's
    // children. One segment per stick — except a MULTILINE, which becomes a welded
    // CHAIN of segments (one per path edge, per-segment thickness from the vertex
    // widths); its children hang off the chain's last joint. Filled during emission:
    // the topological order guarantees the parent's entry exists before it is read.
    QHash<StickData *, int> joint_of;

    int approximated = 0;
    int multilines = 0;
    int flattened_paints = 0; // sticks whose pattern/gradient/image paint had to be flattened
    bool curvature_warned = false;
    bool geometry_warned = false;
    bool ellipse_warned = false;
    for (StickData *stick : order) {
        ExportSegment seg;
        seg.is_static = stick->frozen;
        QLineF line = stick->my_line;
        seg.length = line.length();
        seg.angle = qAtan2(line.dy(), line.dx());

        // attach joint: master's own stepchildren hang off the origin; everyone else
        // off their parent's free end
        if (stick == master)
            seg.parent_joint = 0;
        else if (!stick->parent || (stick->stepchild && stick->parent == master))
            seg.parent_joint = 0;
        else
            seg.parent_joint = joint_of.value(stick->parent);

        // detached-geometry guard: STK re-welds the joint implicitly, just warn once
        if (stick != master && !geometry_warned) {
            QPointF expected = (seg.parent_joint == 0) ? master->my_line.p1()
                                                       : stick->parent->my_line.p2();
            if (QLineF(expected, line.p1()).length() > 0.5) {
                warnings->append(QObject::tr("Some sticks were not exactly attached to their parent; STK re-welds them."));
                geometry_warned = true;
            }
        }

        // il formato porta un solo colore per segmento: pattern, gradienti e immagini
        // escono appiattiti (e contati, per l'avviso in coda)
        if (!IsFlatPaint(stick->pen.brush()) || !IsFlatPaint(stick->brush))
            flattened_paints++;
        QColor pen_color = FlattenFill(stick->pen.brush());
        QColor brush_color = (stick->brush.style() != Qt::NoBrush) ? FlattenFill(stick->brush)
                                                                  : pen_color;
        double pen_width = (stick->pen.style() == Qt::NoPen) ? 0.0 : stick->pen.widthF();

        // MULTILINE: la catena sostituisce il singolo segmento dello stick
        if (stick->stick_type == StickData::MULTILINE) {
            multilines++;
            QList<QPointF> verts;
            verts << stick->DrawnLine().p1(); // gli estremi come disegnati, Stick Transform inclusa
            QTransform t = stick->PolygonTransform();
            for (const QPointF &pt : stick->polygon_points)
                verts << t.map(pt);
            verts << stick->DrawnLine().p2();
            for (float c : stick->vertex_curvatures) {
                if (c > 0.001f && !curvature_warned) {
                    warnings->append(QObject::tr("Curved multi-line corners were exported as sharp angles."));
                    curvature_warned = true;
                }
            }
            // un segmento per lato (genitore, figlio) dell'albero dei vertici, emessi genitore
            // prima del figlio (visita in ampiezza): ogni lato si aggancia al giunto del suo
            // vertice di partenza, quindi i rami escono dal vertice da cui pendono
            QList<qint32> parents = stick->MultilineParents();
            QList<QList<int>> kids(verts.count());
            for (int v = 1; v < verts.count(); v++)
                kids[parents[v]] << v;
            QList<int> order{0};
            for (int k = 0; k < order.count(); k++)
                order += kids[order[k]];
            QVector<int> joint(verts.count(), seg.parent_joint);
            for (int v : order.mid(1)) {
                ExportSegment link;
                QLineF edge(verts[parents[v]], verts[v]);
                link.parent_joint = joint[parents[v]];
                link.length = edge.length();
                link.angle = qAtan2(edge.dy(), edge.dx());
                link.type = 0;
                link.is_static = stick->frozen; // the chain is the stick: frozen as a whole
                link.color = pen_color;
                double width_a = stick->vertex_widths.value(parents[v], pen_width);
                double width_b = stick->vertex_widths.value(v, pen_width);
                link.thickness = (width_a + width_b) / 2.0;
                segments->append(link);
                joint[v] = segments->count(); // il giunto appena creato
            }
            joint_of.insert(stick, joint[verts.count() - 1]); // i figli si agganciano a P2
            continue;
        }

        switch (stick->stick_type) {
        case StickData::LINE:
            seg.type = (stick->pen.capStyle() == Qt::RoundCap) ? 0 : 6;
            seg.thickness = pen_width;
            seg.color = pen_color;
            break;
        case StickData::CIRCLE:
            // brush_color, non brush.color(): un gradiente/tile bianco deve pesare come
            // bianco (tipo 1) e non come il nero di default di QBrush::color()
            seg.type = (stick->brush.style() == Qt::NoBrush) ? 4
                     : (brush_color == QColor(Qt::white)) ? 1 : 3;
            seg.thickness = pen_width;
            seg.color = (seg.type == 3) ? brush_color : pen_color;
            if (!qFuzzyCompare(stick->img_w_scale, 1.0f) && !ellipse_warned) {
                warnings->append(QObject::tr("Squashed circles (ellipses) were exported as plain circles."));
                ellipse_warned = true;
            }
            break;
        case StickData::RECT:
            seg.type = 6;
            seg.thickness = stick->img_w_scale;
            seg.color = brush_color;
            approximated++;
            break;
        case StickData::TAPER:
            seg.type = 0;
            seg.thickness = stick->img_w_scale;
            seg.color = brush_color;
            if (!qFuzzyCompare(stick->img_w_scale, stick->img_h_scale))
                approximated++;
            break;
        case StickData::TRAPEZOID:
            seg.type = 6;
            seg.thickness = (stick->img_w_scale + stick->img_h_scale) / 2.0;
            seg.color = brush_color;
            approximated++;
            break;
        case StickData::POLYGON:
            // lo scheletro esporta invisibile; i vertici viaggiano nella polyfill (sotto)
            seg.type = 0;
            seg.thickness = 0;
            seg.color = pen_color;
            break;
        case StickData::IMAGE:
        case StickData::TEXT: // il formato non ha testo: esce come stick normale (spec)
        default:
            seg.type = 0;
            seg.thickness = pen_width;
            seg.color = pen_color;
            approximated++;
            break;
        }
        segments->append(seg);
        joint_of.insert(stick, segments->count());
    }
    if (multilines > 0)
        warnings->append(QObject::tr("%1 multi-line stick(s) exported as chains of welded segments.")
                         .arg(multilines));
    if (flattened_paints > 0)
        warnings->append(QObject::tr("%1 stick(s): pattern/gradient/image fill or stroke exported as a flat color.")
                         .arg(flattened_paints));

    // POLYGON sticks → one invisible carrier segment per vertex + a section-B polyfill
    // referencing their joints; the Pivot 2 caller passes no polyfill list (the format
    // has no fills) and gets the count as a warning instead
    int poly_count = 0;
    for (StickData *stick : order) {
        if (stick->stick_type != StickData::POLYGON || stick->polygon_points.isEmpty())
            continue;
        poly_count++;
        if (!polyfills)
            continue;
        ExportPolyfill poly;
        poly.color = FlattenFill((stick->brush.style() != Qt::NoBrush) ? stick->brush
                                                                      : stick->pen.brush());
        poly.after_file_id = joint_of.value(stick) - 1;
        QTransform t = stick->PolygonTransform();
        QPointF base = stick->my_line.p2(); // il joint dello scheletro porta i carrier
        for (const QPointF &pt : stick->polygon_points) {
            QLineF to_vertex(base, t.map(pt));
            ExportSegment carrier;
            carrier.parent_joint = joint_of.value(stick);
            carrier.length = to_vertex.length();
            carrier.angle = qAtan2(to_vertex.dy(), to_vertex.dx());
            carrier.thickness = 0; // invisible: it only exists to create the joint
            carrier.type = 0;
            carrier.is_static = stick->frozen;
            segments->append(carrier);
            poly.joint_ids.append(segments->count()); // 1-based: l'id del carrier appena scritto
        }
        polyfills->append(poly);
    }
    if (poly_count > 0) {
        if (polyfills)
            warnings->append(QObject::tr("%1 polygon stick(s) exported as a polygon fill plus invisible vertex segments.")
                             .arg(poly_count));
        else
            warnings->append(QObject::tr("Polygon fills are not supported by the Pivot 2 format; %1 polygon stick(s) exported as invisible segments.")
                             .arg(poly_count));
    }

    if (approximated > 0)
        warnings->append(QObject::tr("%1 stick(s) (images/rectangles/tapers) exported as plain Pivot segments.")
                         .arg(approximated));
    return true;
}

/**
 * @brief Serializes the resolved segments as a modern .stk payload with minimized
 *        feature flags, exactly the byte patterns Pivot itself writes (plan §5.1).
 */
QByteArray WriteModernPayload(const QList<ExportSegment> &segments,
                              const QList<ExportPolyfill> &polyfills)
{
    bool any_type = false, any_static = false, any_color = false, any_alpha = false;
    for (const ExportSegment &seg : segments) {
        any_type |= seg.type != 0;
        any_static |= seg.is_static;
        any_color |= seg.color.red() || seg.color.green() || seg.color.blue();
        any_alpha |= seg.color.alpha() != 255;
    }
    quint8 flags = 0xBF;
    if (any_type)  flags &= ~0x01;
    if (any_static) flags &= ~0x02;
    if (any_color) flags &= ~0x04;
    if (any_alpha) flags &= ~0x08;
    if (!polyfills.isEmpty()) flags &= ~0x10; // polyfill feature ⇒ section C required

    ByteWriter writer;
    writer.U8(flags);
    writer.I32(segments.count());
    for (int i = 0; i < segments.count(); i++) {
        const ExportSegment &seg = segments[i];
        if (i > 0)
            writer.U16(quint16(seg.parent_joint));
        writer.F32(float(seg.length));
        writer.F64(seg.angle);
        writer.F32(float(seg.thickness));
        if (any_type)
            writer.U8(quint8(seg.type));
        if (any_static)
            writer.U8(seg.is_static ? 1 : 0);
        if (any_color) {
            writer.U8(quint8(seg.color.red()));
            writer.U8(quint8(seg.color.green()));
            writer.U8(quint8(seg.color.blue()));
        }
        if (any_alpha)
            writer.U8(quint8(255 - seg.color.alpha()));
    }
    writer.U16(0); // section A: always empty on export (plan §2.4)
    writer.U16(quint16(polyfills.count()));
    for (const ExportPolyfill &poly : polyfills) {
        writer.U16(quint16(poly.joint_ids.count()));
        writer.U8(quint8(poly.color.red()));
        writer.U8(quint8(poly.color.green()));
        writer.U8(quint8(poly.color.blue()));
        writer.U8(quint8(255 - poly.color.alpha())); // 0 = opaque (§2.3/§2.5)
        for (int joint : poly.joint_ids)
            writer.U16(quint16(joint));
    }
    if (!polyfills.isEmpty()) {
        // section C: segments keep file order, each fill slots in right after its own
        // skeleton segment so it draws under everything drawn later (matches the local
        // render, where the skeleton itself is invisible)
        QList<int> sequence;
        for (int id = 0; id < segments.count(); id++) {
            sequence.append(id);
            for (int p = 0; p < polyfills.count(); p++) {
                if (polyfills[p].after_file_id == id)
                    sequence.append(segments.count() + p);
            }
        }
        for (int id : sequence)
            writer.U16(quint16(id));
    }
    return writer.out;
}

/**
 * @brief Serializes the resolved segments in the legacy Pivot 2 layout (plan §5.2).
 */
QByteArray WriteV2Payload(const QList<ExportSegment> &segments, QStringList *warnings)
{
    bool any_color = false, any_shape = false, any_invisible = false;
    ByteWriter writer;
    writer.U8(1);
    writer.U8(quint8(segments.count()));
    for (int i = 0; i < segments.count(); i++) {
        const ExportSegment &seg = segments[i];
        any_color |= seg.color.red() || seg.color.green() || seg.color.blue()
                || seg.color.alpha() != 255;
        any_shape |= (seg.type != 0 && seg.type != 1 && seg.type != 3 && seg.type != 4);
        any_invisible |= seg.thickness == 0.0;
        bool is_circle = (seg.type == 1 || seg.type == 3 || seg.type == 4);
        writer.U8(quint8(seg.parent_joint));
        writer.U16(quint16(i + 1));
        writer.U8(0);
        writer.F32(float(seg.length));
        double angle = std::fmod(seg.angle, 2 * M_PI);
        if (angle < 0)
            angle += 2 * M_PI;
        writer.F64(angle);
        writer.F32(float(seg.thickness));
        writer.U8(is_circle ? 1 : 0);
        writer.U8(seg.is_static ? 1 : 0);
        writer.U16(0);
    }
    if (any_color)
        warnings->append(QObject::tr("Colors are not supported by the Pivot 2 format and were discarded."));
    if (any_shape)
        warnings->append(QObject::tr("Square end caps are not supported by the Pivot 2 format."));
    if (any_invisible)
        warnings->append(QObject::tr("Invisible (zero-thickness) sticks may not be supported by Pivot 2 / Stick Nodes."));
    return writer.out;
}

// ----------------------------------------------------------- .nodes parsing ----

/**
 * @brief The subset of a Stick Nodes node this importer maps; everything else in the
 *        record is consumed at its exact size and dropped (plan §2.9 field table).
 */
struct NodeFields
{
    int type = 0;
    qint32 draw_index = 0;
    bool is_static = false;
    bool is_stretchy = false;
    bool use_color = false;
    bool use_outline = false;
    bool hollow = false;
    bool half_arc = false;    // circle/ellipse: only the half toward P2, centred on P1
    bool gradient = false;
    bool reverse_gradient = false;
    qint16 gradient_mode = 1; // 1 normal (along the segment, also every pre-b20 file), 0 sideways
    float local_x = 0, local_y = 0;
    qint32 thickness = 0;
    qint32 curve = 0;
    bool angle_locked = false;
    float trap_start = 0, trap_end = 0;
    bool trap_explicit = false;
    bool trap_round_start = false, trap_round_end = false; // rounded P1 / P2 end
    bool upside_down = false;  // triangle_upside_down (base at P2); also flips a half arc (centred on P2)
    qint16 right_triangle = 0; // right_triangle_direction: 0 isosceles, -1/1 the right angle's side
    float trap_ratio = 1.0f;
    float segment_scale = 1.0f; // use_segment_scale: this node's offset, thickness, widths and curve
                                // times scale; not inherited (Kratos' beard: a 30-node chain, all 0.5)
    qint16 poly_vertices = 0;
    QColor color;
    QColor gradient_color;
    QColor outline_color;
    qint32 child_count = 0;
    QList<bool> connector_flags;
};

// newest Stick Nodes dialect read (4.3.4, the samples of FOREIGN_FORMATS_MANIFEST.md §1.3/§1.4):
// the node record has not changed since build 72, so ReadNode()'s gates cover it as they are
const qint32 kNodesNewestVersion = 434;
const qint32 kNodesNewestBuild = 121;

QColor ReadColorAbgr(ByteCursor &cur)
{
    int a = cur.U8(), b = cur.U8(), g = cur.U8(), r = cur.U8();
    return QColor(r, g, b, a);
}

/**
 * @brief Reads one node record honoring every version/build gate (plan §2.9,
 *        transcribed from sticknodes-rs read.rs).
 */
NodeFields ReadNode(ByteCursor &cur, qint32 ver, qint32 build, bool is_connector)
{
    NodeFields n;
    if (is_connector) { // only reachable when ver>=403 && build>38
        cur.F32(); cur.F32(); cur.F32();
        if (build >= 44) cur.F32();
        cur.F32(); cur.I32(); cur.U8();
        if (build >= 65) cur.F32();
    }
    n.type = qint8(cur.U8());
    n.draw_index = cur.I32();
    n.is_static = cur.U8() != 0;
    n.is_stretchy = cur.U8() != 0;
    if (ver >= 403 && build >= 48) cur.U8();            // is_floaty
    if (ver >= 248) cur.U8();                           // is_smart_stretch
    if (ver >= 252) cur.U8();                           // do_not_apply_smart_stretch
    if (ver >= 403 && build >= 50) cur.U8();            // smart_stretch_reset_impulse
    n.use_color = cur.U8() != 0;
    if (ver >= 256) n.use_outline = cur.U8() != 0;
    if (ver >= 403 && build >= 21) n.hollow = cur.U8() != 0;
    if (ver >= 176) { n.gradient = cur.U8() != 0; n.reverse_gradient = cur.U8() != 0; }
    if (ver >= 403 && build >= 20) n.gradient_mode = cur.I16();
    const bool use_scale = cur.U8() != 0;               // use_segment_scale
    n.local_x = cur.F32();
    n.local_y = cur.F32();
    const float scale = cur.F32();
    if (use_scale && qIsFinite(scale) && scale > 0 && scale <= 1000)
        n.segment_scale = scale;
    cur.F32();                                          // default_length
    cur.F32();                                          // length (redundant with local_x/y)
    cur.I32();                                          // default_thickness
    n.thickness = cur.I32();
    if (ver >= 320) n.curve = cur.I32();
    if (ver >= 403 && build >= 20) cur.U8();            // curve_circulization
    if (ver >= 403 && build >= 21) cur.I16();           // curve polyfill precision
    if (ver >= 256) { n.half_arc = cur.U8() != 0; n.right_triangle = cur.I16(); }
    if (ver >= 300) n.upside_down = cur.U8() != 0;      // triangle_upside_down
    if (ver >= 403 && build >= 36) {
        n.trap_explicit = true;
        if (build < 64) { n.trap_start = float(cur.I32()); n.trap_end = float(cur.I32()); }
        else            { n.trap_start = cur.F32();        n.trap_end = cur.F32(); }
    }
    if (ver >= 403 && build == 36) { cur.I32(); cur.I32(); cur.U8(); cur.U8(); }
    if (ver >= 256 && build != 36) n.trap_ratio = cur.F32();
    if (ver >= 403 && build >= 36) {
        n.trap_round_start = cur.U8() != 0;
        n.trap_round_end = cur.U8() != 0;
    }
    if (ver >= 256) n.poly_vertices = cur.I16();        // num_polygon_vertices
    if (ver >= 248) cur.F32();                          // default_local_angle
    cur.F32();                                          // local_angle (redundant)
    if (ver >= 248) cur.F32();                          // default_angle
    n.color = ReadColorAbgr(cur);
    if (ver >= 176) n.gradient_color = ReadColorAbgr(cur);
    if (ver >= 256) n.outline_color = ReadColorAbgr(cur);
    if (ver >= 403 && build >= 39) n.angle_locked = cur.U8() != 0;
    if (ver >= 403 && build >= 39 && build <= 50) cur.F32();
    if (ver >= 403 && build >= 51) cur.U8();            // angle_lock_is_main_node
    if (ver >= 403 && build >= 51 && build <= 56) { cur.F32(); cur.F32(); }
    if (ver >= 403 && build >= 57) cur.F32();           // angle_lock_offset
    if (ver >= 403 && build >= 63) cur.F32();           // angle_lock_relative_start
    if (ver >= 403 && build >= 67) cur.F32();           // angle_lock_stickfigure_start
    if (ver >= 403 && build >= 63) cur.U8();            // angle_lock_relative_multiplier (i8)
    if (ver >= 403 && build >= 39) {
        if (build <= 40) cur.I16(); else cur.U8();      // is_drag_locked
    }
    if (ver >= 403 && build >= 41 && build <= 45) cur.I16();
    if (ver >= 403 && build >= 46) cur.F32();           // drag_lock_angle
    if (ver >= 403 && build >= 41) cur.F32();           // smart_stretch_multiplier
    if (ver >= 403 && build >= 41 && build <= 45) cur.U8();
    n.child_count = cur.I32();
    if (ver >= 403 && build > 38) {
        for (qint32 i = 0; i < n.child_count && !cur.Failed(); i++)
            n.connector_flags.append(cur.I32() != 0);
    }
    return n;
}

/**
 * @brief The paint of a Stick Nodes segment: its colour, or its gradient when use_gradient is on.
 * @param node the node record (gradient flag, reverse flag, mode, gradient colour).
 * @param effective the segment colour after the use_segment_color/figure-colour resolution.
 * @param dot_radius above 0 for a dot (ApplyNodeStyle()'s near-zero-length round LINE): the gradient
 *        is then LogicalMode in the LINE's own frame (+y along, AlignBrush() maps it) over
 *        +-dot_radius, because an ObjectMode one resolves against the hair's degenerate box and
 *        paints one flat end colour (M1-Abrams' wheel rims, dark instead of light at the bottom).
 * @return a solid brush, or a gradient between @p effective and the gradient colour.
 * @details ObjectMode spans the painted shape's 0..1 box, and every stick's frame has +y running
 * P1 -> P2 (AlignBrush() turns the box with the stick), so (0.5,0)->(0.5,1) runs along the
 * segment and (0,0.5)->(1,0.5) across it. Mode 2 is radial: the box's centre to its edge.
 * Measured on sticknodes.com clip thumbnails (M1-Abrams, Attack-Titan-Eren; nothing documents
 * it): along the segment the segment colour sits at the child end (P2) unless reversed; sideways
 * it takes the mirror side; radial puts it in the middle unless reversed (Eren's shading
 * ellipses fade to the skin colour at their edge). Any other mode is read as normal.
 */
QBrush NodePaint(const NodeFields &node, const QColor &effective, double dot_radius)
{
    if (!node.gradient || !node.gradient_color.isValid())
        return QBrush(effective);
    const double r = dot_radius;
    const QGradient::CoordinateMode mode = r > 0 ? QGradient::LogicalMode : QGradient::ObjectMode;
    if (node.gradient_mode == 2) {
        QRadialGradient glow = r > 0 ? QRadialGradient(0, 0, r) : QRadialGradient(0.5, 0.5, 0.5);
        glow.setCoordinateMode(mode);
        glow.setColorAt(0.0, node.reverse_gradient ? node.gradient_color : effective);
        glow.setColorAt(1.0, node.reverse_gradient ? effective : node.gradient_color);
        return QBrush(glow);
    }
    QLinearGradient fade;
    if (r > 0)
        fade = node.gradient_mode == 0 ? QLinearGradient(-r, 0, r, 0) : QLinearGradient(0, -r, 0, r);
    else
        fade = node.gradient_mode == 0 ? QLinearGradient(0, 0.5, 1, 0.5) : QLinearGradient(0.5, 0, 0.5, 1);
    fade.setCoordinateMode(mode);
    fade.setColorAt(node.reverse_gradient ? 0.0 : 1.0, effective);
    fade.setColorAt(node.reverse_gradient ? 1.0 : 0.0, node.gradient_color);
    return QBrush(fade);
}

/**
 * @brief Maps one Stick Nodes node onto a StickData's type/pen/brush fields
 *        (plan §4b type table). `effective` is the color after the
 *        use_segment_color/figure-color resolution, already scaled thickness.
 */
void ApplyNodeStyle(StickData *stick, const NodeFields &node, const QColor &effective,
                    double thickness, int *approximations)
{
    // a zero-length node is a dot in Stick Nodes (M1-Abrams' road wheels are length-0 circles, the
    // thickness alone their diameter), but Qt strokes nothing for a zero-length path: give it a
    // hair of length, as QPaintEngineEx::drawPoints() does (1/63 px), along the line if it has
    // any direction (a caller may keep the node's, for its gradient), else straight down
    const bool dot = stick->my_line.length() < 1.0 / 63.0;
    const QBrush paint = NodePaint(node, effective, 0.0); // fills: the shape's own box
    QPen pen(dot ? NodePaint(node, effective, thickness / 2) : paint, thickness);
    if (thickness == 0.0)
        pen.setStyle(Qt::NoPen);
    stick->pen = pen;
    if (dot) {
        QLineF hair = stick->my_line.length() > 0
                ? stick->my_line : QLineF(stick->my_line.p1(), stick->my_line.p1() + QPointF(0, 1));
        hair.setLength(1.0 / 63.0);
        stick->my_line = hair;
    }
    QLineF line = stick->my_line;
    switch (node.type) {
    case 0: // rounded segment
        stick->stick_type = StickData::LINE;
        stick->pen.setCapStyle(Qt::RoundCap);
        return;
    case 1: // flat segment: a plain thickness x length rectangle, so FlatCap; SquareCap would
            // add half the thickness at each end (a short thick slide strip became a block)
        stick->stick_type = StickData::LINE;
        stick->pen.setCapStyle(Qt::FlatCap);
        return;
    case 2: // circle
    case 4: // filled circle
    case 5: // ellipse (lateral scale unknown pre-403: approximate as circle)
        if (dot && node.type != 5) {
            // a ring of diameter 0 is all outline: a round dot as wide as the thickness. A CIRCLE
            // that small paints nothing (the stroker drops the tiny ellipse), a round LINE does
            stick->stick_type = StickData::LINE;
            stick->pen.setCapStyle(Qt::RoundCap);
            if (node.use_outline && node.outline_color.isValid())
                stick->pen.setBrush(QBrush(node.outline_color));
            return;
        }
        stick->stick_type = StickData::CIRCLE;
        stick->img_w_scale = 1;
        stick->img_h_scale = 1;
        stick->img_angle = float(-qAtan2(line.dx(), line.dy()) * 180.0 / M_PI);
        // every circle is filled unless hollow (Stick Nodes 4.1.0 added "hollow: no color
        // inside"); a type-2 head of thickness 0 (Kakyoin.nodes) is otherwise invisible
        if (!node.hollow)
            stick->brush = paint;
        else
            stick->brush = QBrush(Qt::NoBrush);
        if (node.use_outline && node.outline_color.isValid())
            stick->pen.setBrush(QBrush(node.outline_color));
        if (node.type == 5) {
            // an ellipse spans the segment lengthwise and its thickness across, so the
            // thickness is its width, not an outline ring (Kakyoin's hair locks and eye)
            stick->img_w_scale = line.length() > 0 ? float(thickness / line.length()) : 1.0f;
            stick->pen.setStyle(Qt::NoPen);
            (*approximations)++;
        }
        if (node.half_arc) {
            // half arc (My-Pokeball's white half): centred on P1 with the segment as its radius,
            // the half toward P2; upside down (Stylized-Tripod's dome) centred on P2, the half
            // toward P1. An ellipse's thickness stays its full width.
            // POLYGON frame: unit = segment length, +y toward P2 (see PolygonTransform())
            const double across = (node.type == 5 && line.length() > 0)
                    ? double(stick->img_w_scale) / 2.0 : 1.0;
            stick->stick_type = StickData::POLYGON;
            stick->img_w_scale = 1;
            for (int k = 0; k <= 32; k++) {
                const double phi = M_PI * (k / 32.0 - 0.5);
                stick->polygon_points.append(QPointF(across * qSin(phi),
                                                     node.upside_down ? 1.0 - qCos(phi) : qCos(phi)));
            }
        }
        return;
    case 3: // triangle -> trapezoid with a zero-width tip
    case 6: // trapezoid
        stick->stick_type = (node.type == 6 && (node.trap_round_start || node.trap_round_end))
                ? StickData::TAPER : StickData::TRAPEZOID;
        // the widths are the whole shape: a pen would stroke the outline and add the thickness
        // around it (M1-Abrams' barrel, widths 21/20, came out 69 units wide instead of 31.5)
        stick->pen.setStyle(Qt::NoPen);
        if (stick->stick_type == StickData::TAPER) {
            // each end rounds on its own (Stylized-Tripod's legs: round top, flat foot)
            stick->hard_bottom = !node.trap_round_start;
            stick->hard_top = !node.trap_round_end;
        }
        stick->img_angle = float(-qAtan2(line.dx(), line.dy()) * 180.0 / M_PI);
        if (node.type == 3 && node.right_triangle != 0 && line.length() > 0) {
            // right triangle: the tip sits on the edge of the right_triangle_direction side, not on
            // the segment (M1-Abrams' turret corners left white wedges as isosceles); -1 = the
            // screen-left of P1 -> P2. POLYGON frame: unit = segment length, +y toward P2, +x to
            // the screen-left (see PolygonTransform())
            const double half = thickness / line.length() / 2;
            const double base = node.upside_down ? 1.0 : 0.0;
            stick->stick_type = StickData::POLYGON;
            stick->img_w_scale = 1;
            stick->polygon_points = {QPointF(-half, base), QPointF(half, base),
                                     QPointF(-node.right_triangle * half, 1.0 - base)};
        } else if (node.type == 3) { // upside down: the base at P2, the tip at P1
            stick->img_w_scale = node.upside_down ? 0.0f : float(thickness);
            stick->img_h_scale = node.upside_down ? float(thickness) : 0.0f;
        } else if (node.trap_explicit) {
            stick->img_w_scale = node.trap_start;
            stick->img_h_scale = node.trap_end;
        } else {
            stick->img_w_scale = float(thickness);
            stick->img_h_scale = float(thickness) * node.trap_ratio;
        }
        stick->brush = paint;
        (*approximations)++;
        return;
    case 7: // polygon node: a regular N-gon; assumed inscribed in the circle whose
            // diameter is the segment (the circle-node convention), first vertex at P2
        if (node.poly_vertices >= 3) {
            stick->stick_type = StickData::POLYGON;
            stick->img_angle = float(-qAtan2(line.dx(), line.dy()) * 180.0 / M_PI);
            stick->brush = paint;
            stick->pen.setStyle(Qt::NoPen); // filled shape, no outline (as the trapezoids)
            // normalized local frame: +y along the stick, so the center sits at (0, 0.5)
            for (int k = 0; k < node.poly_vertices; k++) {
                double phi = 2.0 * M_PI * k / node.poly_vertices;
                stick->polygon_points.append(QPointF(0.5 * qSin(phi), 0.5 + 0.5 * qCos(phi)));
            }
            (*approximations)++; // orientation/size convention is a documented assumption
            return;
        }
        Q_FALLTHROUGH();
    default:
        stick->stick_type = StickData::LINE;
        stick->pen.setCapStyle(Qt::RoundCap);
        (*approximations)++;
        return;
    }
}

/**
 * @brief The interior points of a Stick Nodes curved segment's arc, from @p p1 toward @p p2.
 * @param p1 the segment's start (its parent joint).
 * @param p2 the segment's end.
 * @param sagitta the arc's sagitta in scene units: the node's curve value times the figure's scale,
 *        bulging to the left of the chord when positive, in Stick Nodes' own y-up coordinates.
 * @param side +1 while the coordinates are Stick Nodes' own, -1 once mirrored to y down.
 * @param interior how many points to return, evenly spaced along the arc.
 * @return the points, scene coordinates; empty for a zero sagitta or a zero-length chord.
 * @details Shared by CurveNodeStick() (the segment itself) and the polyfill outlines, whose
 * edges follow the curved segment joining two consecutive vertices (Altiwyres-Face's pupils).
 * ponytail: "sagitta = curve in figure units" is measured, not specified: Stylized-Tripod-WOTW-v2's
 * legs (curves 79/62/21 on 775-unit chords) bow 78/60/17 units in its thumbnail, and a clip's
 * 94 px segment of curve -27 bowed ~25 px. A sagitta over half the chord draws more than a half circle.
 */
QList<QPointF> ArcPoints(const QPointF &p1, const QPointF &p2, double sagitta, double side, int interior)
{
    const double length = QLineF(p1, p2).length();
    if (sagitta == 0 || length < 1e-6)
        return {};
    const QPointF along = (p2 - p1) / length;
    const QPointF normal = QPointF(-along.y(), along.x()) * side;
    const double radius = (length * length / 4.0 + sagitta * sagitta) / (2.0 * qAbs(sagitta));
    const double half_angle = 2.0 * qAtan(2.0 * qAbs(sagitta) / length);
    const QPointF to_apex = sagitta > 0 ? normal : -normal;
    const QPointF centre = (p1 + p2) / 2.0 + to_apex * (qAbs(sagitta) - radius);
    QList<QPointF> points;
    for (int i = 1; i <= interior; i++) {
        const double theta = -half_angle + 2.0 * half_angle * i / (interior + 1);
        points.append(centre + radius * (qSin(theta) * along + qCos(theta) * to_apex));
    }
    return points;
}

/**
 * @brief Bends a styled segment (LINE, TRAPEZOID, TAPER from ApplyNodeStyle()) into the arc of a
 *        Stick Nodes curved segment: a MULTILINE through points of that arc.
 * @param stick the styled stick, my_line = the segment's chord.
 * @param sagitta the arc's sagitta in scene units (see ArcPoints()).
 * @param side +1 while the coordinates are Stick Nodes' own, -1 once mirrored to y down.
 * @details The arc is sampled at 8 interior vertices (ArcPoints()), each smoothed (curvature 1);
 * widths run from the segment's start width to its end width, each end round or flat as the
 * segment's. Nothing changes for any other type (circles, polygons) or a zero curve.
 * ponytail: curve_circulization is not read.
 */
void CurveNodeStick(StickData *stick, double sagitta, double side)
{
    const QLineF chord = stick->my_line;
    const double length = chord.length();
    const bool shaped = stick->stick_type == StickData::TRAPEZOID || stick->stick_type == StickData::TAPER;
    if (sagitta == 0 || length < 1e-6 || (!shaped && stick->stick_type != StickData::LINE))
        return;
    const double start_width = shaped ? stick->img_w_scale : stick->pen.widthF();
    const double end_width = shaped ? stick->img_h_scale : stick->pen.widthF();
    const bool round = shaped ? stick->stick_type == StickData::TAPER
                              : stick->pen.capStyle() == Qt::RoundCap;
    const qint32 start_cap = (round && !(shaped && stick->hard_bottom)) ? StickData::CAP_ROUND : StickData::CAP_SHARP;
    const qint32 end_cap = (round && !(shaped && stick->hard_top)) ? StickData::CAP_ROUND : StickData::CAP_SHARP;
    const int interior = 8;
    const QList<QPointF> arc = ArcPoints(chord.p1(), chord.p2(), sagitta, side, interior);

    stick->stick_type = StickData::MULTILINE;
    stick->img_angle = float(-qAtan2(chord.dx(), chord.dy()) * 180.0 / M_PI);
    const QTransform inverse = stick->PolygonTransform().inverted();
    stick->polygon_points.clear();
    stick->vertex_parents.clear();
    stick->vertex_widths = {float(start_width)};
    stick->vertex_curvatures = {0.0f};
    stick->vertex_caps = {start_cap};
    for (int i = 1; i <= interior; i++) {
        const double t = double(i) / (interior + 1);
        stick->polygon_points.append(inverse.map(arc[i - 1]));
        stick->vertex_widths.append(float(start_width + (end_width - start_width) * t));
        stick->vertex_curvatures.append(1.0f);
        stick->vertex_caps.append(StickData::CAP_SHARP);
    }
    stick->vertex_widths.append(float(end_width));
    stick->vertex_curvatures.append(0.0f);
    stick->vertex_caps.append(end_cap);
    if (qMax(start_width, end_width) > 0) { // the band is filled with the pen's paint
        QPen pen = stick->pen;
        pen.setStyle(Qt::SolidLine);
        pen.setWidthF(qMax(start_width, end_width));
        stick->pen = pen;
    }
}

// ----------------------------------------------------------- .nodes writing ----

// the one dialect ExportNodes() emits: the newest layout the importer understands
const qint32 kNodesExportVersion = 403;
const qint32 kNodesExportBuild = 72;

void WriteColorAbgr(ByteWriter &writer, const QColor &color)
{
    writer.U8(quint8(color.alpha()));
    writer.U8(quint8(color.blue()));
    writer.U8(quint8(color.green()));
    writer.U8(quint8(color.red()));
}

/**
 * @brief One stick resolved to .nodes terms before serialization.
 */
struct NodeExport
{
    StickData *stick = nullptr;
    int type = 0;                 ///< .nodes node_type
    qint32 draw_index = 0;
    double global_angle_deg = 0;  ///< direction of the segment, degrees counter-clockwise, y up
    double local_angle_deg = 0;   ///< global minus the parent node's global
    float local_x = 0, local_y = 0;
    double length = 0;
    qint32 thickness = 0;
    float trap_start = 0, trap_end = 0, trap_ratio = 1.0f;
    bool trap_rounded_start = false, trap_rounded_end = false;
    QColor color;                 ///< main node color
    QColor outline_color;         ///< circle outline
    bool hollow = false;
    bool is_static = false;       ///< the stick is frozen (StickData::frozen)
    QList<int> children;          ///< indices into the NodeExport list
};

double NormalizeDegrees(double degrees)
{
    while (degrees > 180.0)
        degrees -= 360.0;
    while (degrees <= -180.0)
        degrees += 360.0;
    return degrees;
}

/**
 * @brief Places a node at @p offset (SAM scene units, y down) from its parent node.
 * @param node the node to place: local_x/local_y, length and global angle are set.
 * @param offset the node's position minus its parent node's position.
 * @details Stick Nodes is y up, so y and the angle are mirrored here, in the one place every
 * exported node goes through (ImportNodes() negates local_y back).
 */
void PlaceNode(NodeExport *node, const QPointF &offset)
{
    node->local_x = float(offset.x());
    node->local_y = float(-offset.y());
    node->length = QLineF(QPointF(0, 0), offset).length();
    node->global_angle_deg = (node->length > 0)
            ? NormalizeDegrees(qAtan2(-offset.y(), offset.x()) * 180.0 / M_PI) : 0.0;
}

/**
 * @brief Serializes one v403/b72 node record — every field of that build, in the
 *        exact stream order of §2.9, with neutral values for the features
 *        SAM has no data for (no stretch/curves/locks/gradients;
 *        multipliers written as their NEUTRAL value, not 0, so a reader that applies
 *        them anyway cannot zero the figure out).
 */
void WriteNodeRecord(ByteWriter &w, const NodeExport &node)
{
    w.U8(quint8(qint8(node.type)));
    w.I32(node.draw_index);
    w.U8(node.is_static ? 1 : 0);             // is_static
    w.U8(0);                                  // is_stretchy
    w.U8(0);                                  // is_floaty            (b>=48)
    w.U8(0);                                  // is_smart_stretch     (v>=248)
    w.U8(0);                                  // do_not_apply_smart_stretch (v>=252)
    w.U8(0);                                  // smart_stretch_reset_impulse (b>=50)
    w.U8(1);                                  // use_segment_color: color always explicit
    w.U8(node.stick && node.stick->stick_type == StickData::CIRCLE ? 1 : 0); // use_circle_outline (v>=256)
    w.U8(node.hollow ? 1 : 0);                // circle_is_hollow     (b>=21)
    w.U8(0); w.U8(0);                         // use_gradient, reverse_gradient (v>=176)
    w.I16(0);                                 // gradient_mode        (b>=20)
    w.U8(0);                                  // use_segment_scale
    w.F32(node.local_x);
    w.F32(node.local_y);
    w.F32(1.0f);                              // scale (unused: use_segment_scale = 0)
    w.F32(float(node.length));                // default_length
    w.F32(float(node.length));                // length
    w.I32(node.thickness);                    // default_thickness
    w.I32(node.thickness);                    // thickness
    w.I32(0);                                 // segment_curve_radius (v>=320)
    w.U8(0);                                  // curve_circulization  (b>=20)
    w.I16(0);                                 // curve polyfill precision (b>=21)
    w.U8(0);                                  // half_arc             (v>=256)
    w.I16(0);                                 // right_triangle_direction
    w.U8(0);                                  // triangle_upside_down (v>=300)
    w.F32(node.trap_start);                   // trapezoid start width (b>=64: f32)
    w.F32(node.trap_end);
    w.F32(node.trap_ratio);                   // trapezoid_top_thickness_ratio (v>=256)
    w.U8(node.trap_rounded_start ? 1 : 0);    // trapezoid_is_rounded_start (b>=36)
    w.U8(node.trap_rounded_end ? 1 : 0);
    w.I16(0);                                 // num_polygon_vertices (v>=256)
    w.F32(float(node.local_angle_deg));       // default_local_angle  (v>=248)
    w.F32(float(node.local_angle_deg));       // local_angle
    w.F32(float(node.global_angle_deg));      // default_angle        (v>=248)
    WriteColorAbgr(w, node.color);
    WriteColorAbgr(w, node.color);            // gradient_color: same, gradients off (v>=176)
    WriteColorAbgr(w, node.outline_color);    // circle_outline_color (v>=256)
    w.U8(0);                                  // is_angle_locked      (b>=39)
    w.U8(0);                                  // angle_lock_is_main_node (b>=51)
    w.F32(0.0f);                              // angle_lock_offset    (b>=57)
    w.F32(0.0f);                              // angle_lock_relative_start (b>=63)
    w.F32(0.0f);                              // angle_lock_stickfigure_start (b>=67)
    w.U8(1);                                  // angle_lock_relative_multiplier (b>=63): neutral 1
    w.U8(0);                                  // is_drag_locked       (b>=39)
    w.F32(0.0f);                              // drag_lock_angle      (b>=46)
    w.F32(1.0f);                              // smart_stretch_multiplier (b>=41): neutral 1
    w.I32(node.children.count());
    for (int i = 0; i < node.children.count(); i++)
        w.I32(0);                             // connector flags, one per child (b>38)
}

} // namespace

// =================================================================== imports ====

StickFigureData *StkFormat::ImportStk(const QString &path, const QPointF &target_center,
                                      QStringList *warnings, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QObject::tr("Cannot open %1.").arg(path);
        return nullptr;
    }
    QByteArray raw = file.readAll();
    file.close();
    if (raw.size() < 2) {
        *error = QObject::tr("File is empty or truncated.");
        return nullptr;
    }

    QList<StkSegment> segments;
    QList<StkPolyfill> polyfills; // stays empty for v2 (the format has no fills)
    if (quint8(raw.at(0)) == 0x7A) { // modern: 'z' marker + zlib payload
        QByteArray payload = DecompressZlib(raw.mid(1));
        if (payload.isEmpty()) {
            *error = QObject::tr("Not a supported STK file (corrupt compressed data).");
            return nullptr;
        }
        if (!ParseModernStk(payload, &segments, &polyfills, warnings, error))
            return nullptr;
    } else {
        if (!ParseV2Stk(raw, &segments, error))
            return nullptr;
    }
    return BuildFigure(segments, polyfills, QFileInfo(path).completeBaseName(), target_center, warnings);
}

/**
 * @details A .piv is a whole Pivot animation; a "figure" shared as .piv is usually several
 * Pivot figures joined together. Only the first frame is read, every figure instance posed
 * as there (its own angles, lengths, scale, colour). Instances joined to one another become
 * ONE record: a joined instance's root segments hang from the joint it is joined to (a stick
 * end, or the master's P1 as stepchildren), so the Pivot hierarchy survives as one tree.
 * Unjoined instances stay separate records, kept at their places relative to each other,
 * the group recentered as one. z follows Pivot's draw order across every instance; records
 * come back in the order of their first-drawn instance.
 */
QList<StickFigureData *> StkFormat::ImportPiv(const QString &path, const QPointF &target_center,
                                              QStringList *warnings, QString *error)
{
    QList<StickFigureData *> figures;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QObject::tr("Cannot open %1.").arg(path);
        return figures;
    }
    QByteArray raw = file.readAll();
    file.close();
    if (raw.isEmpty()) {
        *error = QObject::tr("File is empty or truncated.");
        return figures;
    }
    // Pivot 2/3 wrote the payload raw; later versions zlib-compress it (plan §2.10)
    QByteArray payload = quint8(raw.at(0)) <= 5 ? raw : DecompressZlib(raw);
    if (payload.isEmpty()) {
        *error = QObject::tr("Not a supported PIV file (corrupt compressed data).");
        return figures;
    }
    ByteCursor cur(payload, false);
    int version = cur.U8();
    if (version != 4 && version != 5) {
        *error = QObject::tr("Only Pivot 4 and Pivot 5 animations are supported (this file is version %1).").arg(version);
        return figures;
    }
    cur.Skip(8);                                    // canvas width, height
    SkipPivBackgrounds(cur, version, version == 4 ? cur.U8() : cur.U16());
    int slot_count = cur.U16();                          // slots 0 and 1 are built in, not stored
    if (cur.Failed() || slot_count < 2) {
        *error = QObject::tr("Corrupt or truncated PIV file (header).");
        return figures;
    }
    QList<PivFigureType> types;
    int sprite_segments = 0;
    for (int t = 2; t < slot_count; t++) {
        PivFigureType type;
        bool ok = version == 4 ? ReadPivFigureV4(cur, &type, &sprite_segments, error)
                               : ReadPivFigureV5(cur, &type, error);
        if (!ok)
            return figures;
        types.append(type);
    }

    // first frame: duration, background(s), then the instances (plan §2.10)
    qint32 frame_count = cur.I32();
    cur.Skip(2);
    if (version == 4) {
        cur.Skip(1);
    } else {
        bool mixed = cur.U8() != 0;
        cur.Skip(mixed ? 4 : 2);
    }
    int object_count = cur.U16();
    if (cur.Failed() || frame_count < 1 || object_count < 1) {
        *error = QObject::tr("The PIV file has no figure in its first frame.");
        return figures;
    }
    QList<PivInstance> objects;
    int bent = 0;
    for (int o = 0; o < object_count; o++) {
        cur.Skip(4);                                // unique id
        int slot = cur.U16();
        if (cur.Failed() || slot < 2 || slot >= slot_count) {
            *error = QObject::tr("Corrupt PIV file (figure %1 of the first frame).").arg(o + 1);
            return figures;
        }
        const PivFigureType &type = types[slot - 2];
        PivInstance object;
        object.type_index = slot - 2;
        QList<StkSegment> &segments = object.segments = type.segments;
        QList<StkPolyfill> &polyfills = object.polyfills = type.polyfills;
        int count = segments.count();
        float scale = cur.F32();
        quint32 color = quint32(cur.I32());
        int transparency = cur.U8();
        if (type.has_media)
            cur.Skip(1);                            // image flags
        for (StkSegment &seg : segments)
            seg.angle = cur.F64();
        float x = cur.F32(), y = cur.F32();
        bool has_lengths = version == 4 ? cur.U8() != 0 : cur.U16() != 0;
        if (has_lengths)
            for (StkSegment &seg : segments)
                seg.length = cur.F32();
        int bends = type.bends;
        if (version == 5 && cur.U16() != 0) {      // per-instance bends replace the definition's
            bends = 0;
            for (int i = 0; i < count; i++)
                if (cur.F64() != 0.0)
                    bends++;
        }
        bent += bends;
        if (cur.U8() != 0) {                        // joined to another figure's joint
            object.join_object = cur.U16();
            object.join_handle = version == 4 ? cur.U8() : cur.U16();
        }
        bool sane = qIsFinite(scale) && qIsFinite(x) && qIsFinite(y);
        for (StkSegment &seg : segments) {
            seg.length *= scale;
            seg.thickness *= scale;
            seg.color = PivInstanceColor(seg.color, color, version, transparency);
            sane = sane && SaneSegment(seg.length, seg.angle, seg.thickness);
        }
        for (StkPolyfill &poly : polyfills)
            poly.color = PivInstanceColor(poly.color, color, version, transparency);
        if (cur.Failed() || !sane) {
            *error = QObject::tr("Corrupt or truncated PIV file (figure %1 of the first frame).").arg(o + 1);
            return figures;
        }
        object.origin = QPointF(x, y);
        objects.append(object);
    }

    // draw order: entry k = object drawn k-th (plan §2.10); invalid or repeated entries are
    // skipped and the leftovers drawn last, in file order
    QList<int> order;
    QVector<bool> ranked(object_count, false);
    for (int k = 0; k < object_count; k++) {
        int index = cur.U16();
        if (!cur.Failed() && index < object_count && !ranked[index]) {
            order.append(index);
            ranked[index] = true;
        }
    }
    for (int o = 0; o < object_count; o++)
        if (!ranked[o])
            order.append(o);
    int z_base = 0;
    for (int o : order) {
        objects[o].z_base = z_base;
        z_base += objects[o].segments.count() + objects[o].polyfills.count();
    }

    // joins: the handle names a segment id of the target (0 = its origin). A bad target or
    // a loop drops the join, leaving that object the root of its own figure.
    int broken_joins = 0;
    QVector<int> join_joint(object_count, 0);       // target joint, in the target's own numbering
    for (int o = 0; o < object_count; o++) {
        PivInstance &object = objects[o];
        if (object.join_object < 0)
            continue;
        int target = object.join_object;
        const QHash<int, int> *ids = target < object_count ? &types[objects[target].type_index].joint_of_id
                                                           : nullptr;
        bool valid = ids && target != o && (object.join_handle == 0 || ids->contains(object.join_handle));
        // reaching itself again = a loop (a target not validated yet ends the walk: it is cut
        // when its own turn comes)
        for (int up = target, steps = 0; valid && up >= 0 && up < object_count;
             up = objects[up].join_object, steps++)
            valid = up != o && steps <= object_count;
        if (!valid) {
            object.join_object = -1;
            broken_joins++;
            continue;
        }
        join_joint[o] = object.join_handle == 0 ? 0 : ids->value(object.join_handle);
    }

    // one figure per join tree, assembled parents first so every parent_joint refers back;
    // trees come in the order of their first-drawn object
    QStringList build_warnings;
    QVector<bool> placed(object_count, false);
    for (int first : order) {
        int root = first;
        while (objects[root].join_object >= 0)
            root = objects[root].join_object;
        if (placed[root])
            continue;
        QList<StkSegment> segments;
        QList<StkPolyfill> polyfills;
        QVector<int> offset(object_count, 0);       // index of an object's first segment
        QVector<int> origin_joint(object_count, 0); // its joint 0, in the merged numbering
        QList<int> queue{root};
        placed[root] = true;
        for (int q = 0; q < queue.count(); q++) {
            int o = queue[q];
            const PivInstance &object = objects[o];
            offset[o] = segments.count();
            auto merged_joint = [&](int joint) { return joint == 0 ? origin_joint[o] : offset[o] + joint; };
            for (StkSegment seg : object.segments) {
                seg.parent_joint = merged_joint(seg.parent_joint);
                seg.draw_position += object.z_base;
                segments.append(seg);
            }
            for (StkPolyfill poly : object.polyfills) {
                for (int &joint : poly.joints)
                    joint = merged_joint(joint);
                poly.draw_position += object.z_base;
                polyfills.append(poly);
            }
            for (int child = 0; child < object_count; child++) {
                if (objects[child].join_object == o) {
                    origin_joint[child] = merged_joint(join_joint[child]);
                    placed[child] = true;
                    queue.append(child);
                }
            }
        }
        StickFigureData *figure = BuildFigure(segments, polyfills, types[objects[root].type_index].name,
                                              QPointF(), &build_warnings);
        TranslateFigure(figure, objects[root].origin - figure->master_stick->my_line.p1()); // root origin at its (x, y)
        figures.append(figure);
    }

    QRectF bounds;
    for (StickFigureData *figure : figures)
        bounds = bounds.isNull() ? FigureBounds(figure) : bounds.united(FigureBounds(figure));
    for (StickFigureData *figure : figures)
        TranslateFigure(figure, target_center - bounds.center());

    build_warnings.removeDuplicates();
    warnings->append(build_warnings);
    if (frame_count > 1)
        warnings->append(QObject::tr("Only the first of the %1 frames was imported.").arg(frame_count));
    if (broken_joins > 0)
        warnings->append(QObject::tr("%1 join(s) between figures could not be resolved; those figures were imported as separate layers.").arg(broken_joins));
    if (bent > 0)
        warnings->append(QObject::tr("%1 bent segment(s) imported straight.").arg(bent));
    if (sprite_segments > 0)
        warnings->append(QObject::tr("%1 sprite segment(s) imported as plain sticks (sprites are not imported).").arg(sprite_segments));
    return figures;
}

StickFigureData *StkFormat::ImportNodes(const QString &path, const QPointF &target_center,
                                        QStringList *warnings, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QObject::tr("Cannot open %1.").arg(path);
        return nullptr;
    }
    QByteArray raw = file.readAll();
    file.close();
    if (raw.size() < 12) {
        *error = QObject::tr("File is empty or truncated.");
        return nullptr;
    }

    // container detection (plan §2.9): plausible big-endian version => raw BE file;
    // otherwise the whole file is a zlib stream read little-endian
    qint32 version = qFromBigEndian<qint32>(reinterpret_cast<const uchar *>(raw.constData()));
    QByteArray payload = raw;
    bool big_endian = true;
    if (version < 160 || version > kNodesNewestVersion) {
        payload = DecompressZlib(raw);
        big_endian = false;
        if (payload.size() < 12) {
            *error = QObject::tr("Not a supported .nodes file.");
            return nullptr;
        }
    }

    ByteCursor cur(payload, big_endian);
    version = cur.I32();
    qint32 build = 0;
    if (version >= 403)
        build = cur.I32();
    if (version < 160 || version > kNodesNewestVersion || build > kNodesNewestBuild) {
        *error = QObject::tr("This .nodes file was made with a newer Stick Nodes version (v%1 build %2) than supported.")
                 .arg(version).arg(build);
        return nullptr;
    }
    float figure_scale = cur.F32();
    QColor figure_color = ReadColorAbgr(cur);
    if (cur.Failed() || !qIsFinite(figure_scale) || figure_scale <= 0 || figure_scale > 1000) {
        *error = QObject::tr("Corrupt .nodes file (header).");
        return nullptr;
    }

    // iterative depth-first walk (explicit stack: a corrupt child_count must not be
    // able to overflow the C++ stack)
    struct PendingChildren {
        int parent_slot;          // index into positions/sticks; 0 = root
        qint32 remaining;
        QList<bool> connector_flags;
        int consumed = 0;
    };
    const int node_budget = 65535;
    StickFigureData *figure = new StickFigureData();
    figure->name = QFileInfo(path).completeBaseName();
    QVector<QPointF> positions;   // slot 0 = root joint
    QVector<StickData *> sticks;  // parallel to positions; nullptr for the root
    QVector<int> parent_slots;    // parallel to positions; -1 for the root
    QVector<double> curves;       // parallel to positions: each node's scaled curve (polyfill edges follow it)
    QHash<qint32, int> slot_of_draw_index; // the polyfill trailer references nodes by draw index
    int stretchy_count = 0;
    int locked_count = 0, connector_count = 0, approximations = 0;

    NodeFields root = ReadNode(cur, version, build, false);
    if (cur.Failed() || root.child_count < 0 || root.child_count > node_budget) {
        *error = QObject::tr("Corrupt .nodes file (root node).");
        delete figure;
        return nullptr;
    }
    positions.append(QPointF(0, 0));
    sticks.append(nullptr);
    parent_slots.append(-1);
    curves.append(0);
    slot_of_draw_index.insert(root.draw_index, 0);
    QList<PendingChildren> stack;
    stack.append({0, root.child_count, root.connector_flags});

    while (!stack.isEmpty()) {
        PendingChildren &top = stack.last();
        if (top.remaining == 0) {
            stack.removeLast();
            continue;
        }
        bool is_connector = top.connector_flags.value(top.consumed, false);
        int parent_slot = top.parent_slot;
        top.remaining--;
        top.consumed++;
        if (is_connector)
            connector_count++;

        NodeFields node = ReadNode(cur, version, build, is_connector);
        if (cur.Failed() || node.child_count < 0 || positions.count() + node.child_count > node_budget
                || !qIsFinite(node.local_x) || !qIsFinite(node.local_y)
                || qAbs(node.local_x) > 1e6 || qAbs(node.local_y) > 1e6) {
            *error = QObject::tr("Corrupt or truncated .nodes file (node %1).").arg(positions.count());
            delete figure;
            return nullptr;
        }

        // Stick Nodes is y up: local_y is negated into SAM's y down
        const float scale = figure_scale * node.segment_scale;
        QPointF pos = positions[parent_slot] + QPointF(node.local_x * scale, -node.local_y * scale);
        StickData *stick = new StickData();
        stick->my_line = QLineF(positions[parent_slot], pos);
        QColor effective = node.use_color ? node.color : figure_color;
        node.trap_start *= scale; // explicit widths scale like the thickness (as .nodemc does)
        node.trap_end *= scale;
        ApplyNodeStyle(stick, node, effective, double(node.thickness) * scale, &approximations);
        CurveNodeStick(stick, node.curve * scale, -1.0); // -1: the line is already mirrored to y down
        stick->z = node.draw_index / 100.0;
        stick->frozen = node.is_static;
        StickData *parent_stick = sticks[parent_slot];
        if (!parent_stick && figure->master_stick == nullptr) {
            stick->parent = nullptr; // the root's first child is the master
            figure->master_stick = stick;
        } else if (!parent_stick) {
            stick->parent = figure->master_stick; // other root children: origin-attached
            stick->stepchild = true;
        } else {
            stick->parent = parent_stick;
            stick->stepchild = parent_stick->stepchild;
        }
        AppendToAncestors(stick);
        figure->stick_list.append(stick);
        positions.append(pos);
        sticks.append(stick);
        parent_slots.append(parent_slot);
        curves.append(node.curve * scale);
        slot_of_draw_index.insert(node.draw_index, positions.count() - 1);
        if (node.is_stretchy) stretchy_count++;
        if (node.angle_locked) locked_count++;

        stack.append({int(positions.count()) - 1, node.child_count, node.connector_flags});
    }

    if (figure->stick_list.isEmpty()) {
        *error = QObject::tr("The .nodes file contains no segments.");
        delete figure;
        return nullptr;
    }
    figure->current_stick = figure->master_stick;

    // trailing sections: polyfills (v>=230) → POLYGON sticks; connector endpoints have
    // no local equivalent. Still parsed TOLERANTLY (plan §2.9: whether compressed files
    // carry these sections is only partially verified): any inconsistency stops the
    // section with a warning and keeps the figure imported so far.
    if (version >= 230 && !cur.AtEnd()) {
        qint32 poly_count = cur.I32();
        int poly_imported = 0, poly_skipped = 0;
        if (!cur.Failed() && poly_count >= 0 && poly_count <= 100000) {
            for (qint32 p = 0; p < poly_count && !cur.Failed(); p++) {
                qint32 anchor_draw = cur.I32();
                QColor color = ReadColorAbgr(cur);
                bool use_polyfill_color = cur.U8() != 0;
                qint32 vert_count = cur.I32();
                if (vert_count < 0 || vert_count > node_budget)
                    break; // inconsistent record: stop the section, keep the figure
                QList<int> vert_slots;
                bool resolved = true;
                for (qint32 v = 0; v < vert_count && !cur.Failed(); v++) {
                    int slot = slot_of_draw_index.value(cur.I32(), -1);
                    if (slot < 0)
                        resolved = false; // reference to a node we never saw
                    else
                        vert_slots.append(slot);
                }
                int anchor_slot = slot_of_draw_index.value(anchor_draw, -1);
                if (cur.Failed() || !resolved || anchor_slot < 0 || vert_slots.isEmpty()) {
                    poly_skipped++;
                    continue;
                }
                // the anchor is the outline's first vertex (Electric-Guitar-Explorer: the body's
                // lower tip is only the anchor; without it the lower wing stays empty)
                vert_slots.prepend(anchor_slot);
                // an edge between a node and its own child follows that child's curve
                // (Altiwyres-Face: a pupil is two vertices joined by one curved segment)
                // (each segment shapes one edge: a two-vertex outline closes along its chord)
                QVector<QPointF> verts;
                QSet<int> arcs_used;
                for (int k = 0; k < vert_slots.count(); k++) {
                    const int a = vert_slots[k], b = vert_slots[(k + 1) % vert_slots.count()];
                    verts.append(positions[a]);
                    if (parent_slots[b] == a && !arcs_used.contains(b)) {
                        arcs_used.insert(b);
                        verts.append(ArcPoints(positions[a], positions[b], curves[b], -1.0, 8));
                    } else if (parent_slots[a] == b && !arcs_used.contains(a)) {
                        arcs_used.insert(a);
                        QList<QPointF> arc = ArcPoints(positions[b], positions[a], curves[a], -1.0, 8);
                        std::reverse(arc.begin(), arc.end());
                        verts.append(arc);
                    }
                }
                // draw z: just behind the anchor node, so the fill sits under its lines
                StickData *anchor_stick = sticks[anchor_slot];
                double z = (anchor_stick ? anchor_stick->z : 0.0) - 0.005;
                StickData *stick = MakePolygonStick(verts, positions[anchor_slot],
                                                    use_polyfill_color ? color : figure_color, z);
                if (anchor_slot == 0) {
                    stick->parent = figure->master_stick;
                    stick->stepchild = true;
                } else {
                    stick->parent = anchor_stick;
                    stick->stepchild = anchor_stick->stepchild;
                }
                AppendToAncestors(stick);
                figure->stick_list.append(stick);
                poly_imported++;
            }
            if (poly_imported > 0)
                warnings->append(QObject::tr("%1 polygon fill(s) imported as polygon sticks (each attached to one joint; it moves rigidly with it instead of deforming).")
                                 .arg(poly_imported));
            if (poly_skipped > 0)
                warnings->append(QObject::tr("%1 polygon fill(s) skipped (unresolvable node references).").arg(poly_skipped));
        }
    }
    // connector table (b>38): i32 count + count x (i32, i32); no local equivalent, consumed
    // only when it fills the rest exactly, so anything else still gets the warning
    if (version >= 403 && build > 38 && cur.Remaining() >= 4) {
        qint64 rest = cur.Remaining() - 4;
        qint32 connector_pairs = cur.I32();
        if (connector_pairs >= 0 && qint64(connector_pairs) * 8 == rest)
            cur.Skip(rest);
    }
    if (!cur.AtEnd() && !cur.Failed())
        warnings->append(QObject::tr("Trailing data (connectors or newer sections) ignored."));

    if (stretchy_count > 0)
        warnings->append(QObject::tr("%1 stretchy segment(s) imported as rigid sticks.").arg(stretchy_count));
    if (locked_count > 0)
        warnings->append(QObject::tr("%1 angle/drag lock(s) ignored.").arg(locked_count));
    if (connector_count > 0)
        warnings->append(QObject::tr("%1 connector(s) imported as normal sticks.").arg(connector_count));
    if (approximations > 0)
        warnings->append(QObject::tr("%1 shape segment(s) (triangles/trapezoids/ellipses/polygons) approximated.").arg(approximations));

    RecenterFigure(figure, target_center);
    return figure;
}

// ============================================================ .nodemc import ====

namespace {

/**
 * @brief Inflates a gzip stream (the .nodemc container) through the zlib Qt ships.
 * @return the payload, or empty on a corrupt/truncated stream or past 512 MiB.
 */
QByteArray Gunzip(const QByteArray &gzip_stream)
{
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) // +16: gzip header and trailer
        return QByteArray();
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(gzip_stream.constData()));
    zs.avail_in = uInt(gzip_stream.size());
    QByteArray out;
    QByteArray chunk(65536, Qt::Uninitialized);
    int ret = Z_OK;
    while (ret == Z_OK) {
        zs.next_out = reinterpret_cast<Bytef *>(chunk.data());
        zs.avail_out = uInt(chunk.size());
        ret = inflate(&zs, Z_NO_FLUSH);
        out.append(chunk.constData(), chunk.size() - int(zs.avail_out));
        if (out.size() > 512 * 1024 * 1024)
            ret = Z_MEM_ERROR;
    }
    inflateEnd(&zs);
    return ret == Z_STREAM_END ? out : QByteArray();
}

/// @brief A length-prefixed (i32) UTF-8 string; fails the cursor on a bad length.
QString ReadMcString(ByteCursor &cur)
{
    qint32 length = cur.I32();
    if (length < 0 || length > cur.Remaining()) {
        cur.Fail();
        return QString();
    }
    return QString::fromUtf8(cur.Bytes(length));
}

/// @brief One library node of a clip figure; the list is in depth-first pre-order, root first.
struct McNode
{
    NodeFields fields;
    int parent = -1;          ///< index into McFigure::nodes; -1 for the root
    bool connector = false;   ///< its pose record is 20 bytes longer
};

/// @brief A polygon fill of a clip figure, its vertices named by node draw index.
struct McPolyfill
{
    qint32 anchor_draw = 0;
    QColor color;
    bool own_color = false;
    QList<qint32> vertex_draws;
};

/// @brief One figure of the clip's library: what every figure object of the clip instantiates.
struct McFigure
{
    QString name;
    QList<McNode> nodes;
    QHash<qint32, int> node_of_draw;  ///< joins and polyfills name nodes by draw index
    QList<McPolyfill> polyfills;
    QList<QPair<qint32, qint32>> connector_pairs; ///< (connector node, node it is glued to), draw indices
};

/// @brief One sprite of the clip's library.
struct McSprite
{
    QString name;
    QImage image;
};

/// @brief A node's state in one frame (its 83-byte pose record).
struct McPose
{
    double angle = 0;         ///< degrees, relative to the parent node's absolute angle
    double length = 0;
    double thickness = 0;
    QColor color;
    QColor gradient;          ///< the gradient's second colour (used only when the node has one)
    QColor outline;
    double curve = 0;         ///< arc sagitta in figure units, before the clip's scale (ArcPoints())
    double scale = 1;         ///< segment scale, already in length/thickness/curve (NodeFields::segment_scale)
};

/// @brief One object of a frame: a posed library figure or a placed sprite.
struct McObject
{
    bool sprite = false;
    int index = 0;            ///< into the library figures or the sprites
    qint32 id = 0;            ///< what joins name it by
    double scale = 1;         ///< figure scale
    QColor color;             ///< figure colour, for nodes without their own
    QPointF position;         ///< figure root / sprite centre, clip coordinates
    double angle = 0;         ///< sprite rotation, degrees counter-clockwise (y up)
    double sx = 1, sy = 1;    ///< sprite scale
    QList<McPose> poses;      ///< figure: one per library node
    QVector<QPointF> points;  ///< figure: every node's position (forward kinematics of the poses)
    QVector<double> angles;   ///< figure: every node's absolute angle, degrees (y up)
};

/// @brief "Object @c child hangs on node @c node_draw of the object whose id is @c parent_id".
struct McJoin
{
    qint32 child = 0;         ///< index into the frame's objects
    qint32 parent_id = 0;
    qint32 node_draw = 0;
};

struct McFrame
{
    QList<McObject> objects;
    QList<McJoin> joins;
};

/// @brief Where a stick hanging from an object's root goes: nullptr = on the layer's master
///        (the first stick of the layer becomes the master).
struct McAnchor
{
    StickData *parent = nullptr;
    bool stepchild = false;
};

/**
 * @brief Reads one library figure: a .nodes body (header, node tree, polyfills) followed by
 *        its connector table.
 */
bool ReadMcFigure(ByteCursor &cur, McFigure *figure)
{
    qint32 ver = cur.I32();
    qint32 build = ver >= 403 ? cur.I32() : 0;
    if (cur.Failed() || ver < 160 || ver > kNodesNewestVersion || build > kNodesNewestBuild)
        return false;
    cur.F32();                // figure scale: every pose carries its own
    ReadColorAbgr(cur);       // figure colour: every object carries its own
    struct Pending {
        int parent;
        qint32 remaining;
        QList<bool> connector_flags;
        int consumed = 0;
    };
    McNode root;
    root.fields = ReadNode(cur, ver, build, false);
    if (cur.Failed() || root.fields.child_count < 0 || root.fields.child_count > 65535)
        return false;
    figure->nodes.append(root);
    QList<Pending> stack{{0, root.fields.child_count, root.fields.connector_flags}};
    while (!stack.isEmpty()) {
        Pending &top = stack.last();
        if (top.remaining == 0) {
            stack.removeLast();
            continue;
        }
        McNode node;
        node.parent = top.parent;
        node.connector = top.connector_flags.value(top.consumed, false);
        top.remaining--;
        top.consumed++;
        node.fields = ReadNode(cur, ver, build, node.connector);
        if (cur.Failed() || node.fields.child_count < 0
                || figure->nodes.count() + node.fields.child_count > 65535)
            return false;
        figure->nodes.append(node);
        stack.append({int(figure->nodes.count()) - 1, node.fields.child_count, node.fields.connector_flags});
    }
    for (int i = 0; i < figure->nodes.count(); i++)
        if (!figure->node_of_draw.contains(figure->nodes[i].fields.draw_index))
            figure->node_of_draw.insert(figure->nodes[i].fields.draw_index, i);
    if (ver >= 230) {
        qint32 count = cur.I32();
        if (count < 0 || count > 100000)
            return false;
        for (qint32 p = 0; p < count && !cur.Failed(); p++) {
            McPolyfill poly;
            poly.anchor_draw = cur.I32();
            poly.color = ReadColorAbgr(cur);
            poly.own_color = cur.U8() != 0;
            qint32 vertices = cur.I32();
            if (vertices < 0 || vertices > 65535)
                return false;
            for (qint32 v = 0; v < vertices && !cur.Failed(); v++)
                poly.vertex_draws.append(cur.I32());
            figure->polyfills.append(poly);
        }
    }
    qint32 connectors = cur.I32();
    if (connectors < 0 || connectors > 65535)
        return false;
    for (qint32 c = 0; c < connectors && !cur.Failed(); c++) {
        qint32 node = cur.I32();
        figure->connector_pairs.append({node, cur.I32()});
    }
    return !cur.Failed();
}

/// @brief True when @p node is @p branch or hangs (at any depth) below it.
bool InBranch(const McFigure &lib, int node, int branch)
{
    for (int n = node; n >= 0; n = lib.nodes[n].parent)
        if (n == branch)
            return true;
    return false;
}

/**
 * @brief Moves every connector node onto the node it is glued to, its branch with it.
 * @param lib the library figure (pre-order nodes, connector table).
 * @param points the object's node positions from forward kinematics; adjusted in place.
 * @details Stick Nodes keeps a connector glued to its partner when it draws; the pose records
 * hold the unglued forward-kinematics position (in the Glock 19 clip the sight rail sits 127.5
 * units under the slide). Pairs are applied in table order, pass after pass, until none moves.
 * ponytail: "the connector moves, its partner stays" is inferred from one clip, and the connector
 * prefix (percent, method, reversed) is not read; a pair whose partner hangs below the connector
 * is skipped, and 8 passes cap a table that never settles. Re-check on more clips if one lands wrong.
 */
void ResolveConnectors(const McFigure &lib, QVector<QPointF> *points)
{
    for (int pass = 0; pass < 8; pass++) {
        bool moved = false;
        for (const QPair<qint32, qint32> &pair : lib.connector_pairs) {
            const int connector = lib.node_of_draw.value(pair.first, -1);
            const int partner = lib.node_of_draw.value(pair.second, -1);
            if (connector <= 0 || partner < 0 || InBranch(lib, partner, connector))
                continue;
            const QPointF delta = points->at(partner) - points->at(connector);
            if (qAbs(delta.x()) + qAbs(delta.y()) < 1e-6)
                continue;
            // pre-order: the connector's branch is the run of nodes right after it
            (*points)[connector] += delta;
            for (int j = connector + 1; j < points->count() && InBranch(lib, j, connector); j++)
                (*points)[j] += delta;
            moved = true;
        }
        if (!moved)
            break;
    }
}

/// @brief True for a coordinate/length a sane clip can hold.
bool SaneMc(double value)
{
    return qIsFinite(value) && qAbs(value) <= 1e6;
}

/**
 * @brief Sets an IMAGE stick to show @p image centred on @p centre, @p width x @p height
 *        scene pixels, turned @p angle degrees clockwise (the sprite's own up is the image's up).
 * @details An IMAGE is drawn centred on P1, upright when the line points down, its longer side
 * as long as the line times img_w/h_scale (StickGraphicsItem::CalcImgSize()): the line is
 * pointed at angle + 90 and the scales absorb the sprite's own (possibly unequal) x/y scale.
 */
void ShapeSpriteStick(StickData *stick, const QImage &image, const QString &name,
                      const QPointF &centre, double angle, double width, double height)
{
    double length = qMax(1e-3, qMax(width, height));
    double direction = qDegreesToRadians(angle + 90.0);
    stick->my_line = QLineF(centre, centre + QPointF(length * qCos(direction), length * qSin(direction)));
    stick->img_angle = float(-qAtan2(stick->my_line.dx(), stick->my_line.dy()) * 180.0 / M_PI);
    double iw = qMax(1, image.width()), ih = qMax(1, image.height());
    if (iw > ih) {
        stick->img_w_scale = float(width / length);
        stick->img_h_scale = float(height * iw / (ih * length));
    } else {
        stick->img_w_scale = float(width * ih / (iw * length));
        stick->img_h_scale = float(height / length);
    }
    stick->SetSingleImage(image, name);
}

/// @brief Hangs @p stick on @p anchor (see McAnchor) and adds it to @p figure.
void AttachMcStick(StickFigureData *figure, StickData *stick, const McAnchor &anchor)
{
    if (figure->master_stick == nullptr) {
        stick->parent = nullptr;
        figure->master_stick = stick;
    } else if (anchor.parent == nullptr) {
        stick->parent = figure->master_stick; // at the master's P1: the stepchild rule
        stick->stepchild = true;
    } else {
        stick->parent = anchor.parent;
        stick->stepchild = anchor.stepchild;
    }
    AppendToAncestors(stick);
    figure->stick_list.append(stick);
}

/// @brief Everything one frame's build needs besides the frame.
struct McBuild
{
    const QList<McFigure> *library = nullptr;
    const QList<McSprite> *sprites = nullptr;
    const QHash<qint32, QList<int>> *sprite_images = nullptr; ///< object id -> every sprite it shows
    QPointF from;                  ///< clip point that lands on @c to
    QPointF to;
    double factor = 1;             ///< uniform fit scale
    int broken_joins = 0;
    int polyfills = 0;

    /// Stick Nodes is y up: mirrored about @c from to SAM's y down, scaled, moved onto @c to
    QPointF Map(const QPointF &p) const { return to + QPointF(p.x() - from.x(), from.y() - p.y()) * factor; }
};

/**
 * @brief Builds one frame's layers: each group of joined objects becomes one figure, in the
 *        order of the group's first object; the frame's consistency key goes to @p key.
 */
QList<StickFigureData *> BuildMcFrame(const McFrame &frame, McBuild &build, QString *key)
{
    const QList<McFigure> &library = *build.library;
    const QList<McObject> &objects = frame.objects;
    const int n = objects.count();
    QHash<qint32, int> index_of_id;
    for (int o = 0; o < n; o++)
        if (!index_of_id.contains(objects[o].id))
            index_of_id.insert(objects[o].id, o);

    // joins: a bad target, a second join of the same child or a loop drops the join, leaving
    // that object the root of its own layer
    QVector<int> parent_of(n, -1);
    QVector<qint32> join_node(n, 0);
    for (const McJoin &join : frame.joins) {
        if (join.child < 0 || join.child >= n || parent_of[join.child] >= 0) {
            build.broken_joins++;
            continue;
        }
        int parent = index_of_id.value(join.parent_id, -1);
        if (parent < 0 || parent == join.child
                || (!objects[parent].sprite && !library[objects[parent].index].node_of_draw.contains(join.node_draw))) {
            build.broken_joins++;
            continue;
        }
        parent_of[join.child] = parent;
        join_node[join.child] = join.node_draw;
    }
    for (int o = 0; o < n; o++) {
        int steps = 0;
        for (int up = parent_of[o]; up >= 0; up = parent_of[up]) {
            if (up == o || ++steps > n) {
                parent_of[o] = -1;
                build.broken_joins++;
                break;
            }
        }
    }
    QVector<QList<int>> children(n);
    QList<int> roots;
    for (int o = 0; o < n; o++) {
        if (parent_of[o] >= 0)
            children[parent_of[o]].append(o);
        int root = o;
        while (parent_of[root] >= 0)
            root = parent_of[root];
        if (!roots.contains(root))
            roots.append(root);
    }
    // z follows the file's object order (first = bottom, as the clip thumbnails show), then each
    // figure's own draw order
    QVector<int> z_base(n, 0);
    for (int o = 0, base = 0; o < n; o++) {
        z_base[o] = base;
        base += objects[o].sprite ? 1 : library[objects[o].index].nodes.count();
    }

    QList<StickFigureData *> layers;
    QStringList layer_keys;
    QVector<McAnchor> anchors(n);
    QVector<QVector<StickData *>> node_sticks(n);
    for (int root : roots) {
        StickFigureData *figure = new StickFigureData();
        figure->name = objects[root].sprite ? build.sprites->value(objects[root].index).name
                                            : library[objects[root].index].name;
        QStringList members;
        QList<int> queue{root};
        for (int q = 0; q < queue.count(); q++) {
            const int o = queue[q];
            const McObject &object = objects[o];
            members << QStringLiteral("%1:%2:%3:%4:%5").arg(object.sprite ? 2 : 0)
                       .arg(object.sprite ? -1 : object.index).arg(object.id)
                       .arg(parent_of[o] >= 0 ? objects[parent_of[o]].id : -1).arg(join_node[o]);
            if (object.sprite) {
                const QList<int> images = build.sprite_images->value(object.id);
                const McSprite &shown = build.sprites->at(object.index);
                const double width = shown.image.width() * qAbs(object.sx) * build.factor;
                const double height = shown.image.height() * qAbs(object.sy) * build.factor;
                StickData *stick = new StickData();
                stick->stick_type = StickData::IMAGE;
                stick->z = z_base[o] / 100.0;
                ShapeSpriteStick(stick, shown.image, shown.name, build.Map(object.position),
                                 -object.angle, width, height);
                AttachMcStick(figure, stick, anchors[o]);
                // one stick variation per sprite this object shows anywhere in the clip, the
                // frame's own one live; captured once the stick hangs in the tree (the
                // variation line is relative to the parent's)
                if (images.count() > 1) {
                    for (int image_index : images) {
                        const McSprite &other = build.sprites->at(image_index);
                        stick->variations.names << other.name;
                        if (image_index == object.index) {
                            stick->variations.snapshots << nullptr;
                            continue;
                        }
                        ShapeSpriteStick(stick, other.image, other.name, build.Map(object.position), -object.angle,
                                         other.image.width() * qAbs(object.sx) * build.factor,
                                         other.image.height() * qAbs(object.sy) * build.factor);
                        stick->variations.snapshots << CaptureWithoutVariations(*stick);
                    }
                    stick->variations.active = images.indexOf(object.index);
                    ShapeSpriteStick(stick, shown.image, shown.name, build.Map(object.position),
                                     -object.angle, width, height);
                }
                for (int child : children[o])
                    anchors[child] = anchors[o]; // a sprite has one joint: its centre, its own anchor
            } else {
                const McFigure &lib = library[object.index];
                QVector<StickData *> &sticks = node_sticks[o];
                sticks.fill(nullptr, lib.nodes.count());
                QList<int> by_draw;
                for (int i = 0; i < lib.nodes.count(); i++)
                    by_draw.append(i);
                std::stable_sort(by_draw.begin(), by_draw.end(), [&lib](int a, int b) {
                    return lib.nodes[a].fields.draw_index < lib.nodes[b].fields.draw_index;
                });
                QVector<int> rank(lib.nodes.count(), 0);
                for (int r = 0; r < by_draw.count(); r++)
                    rank[by_draw[r]] = r;
                const double scale = object.scale * build.factor;
                for (int i = 1; i < lib.nodes.count(); i++) {
                    const McNode &node = lib.nodes[i];
                    const McPose &pose = object.poses[i];
                    StickData *stick = new StickData();
                    stick->my_line = QLineF(build.Map(object.points[node.parent]), build.Map(object.points[i]));
                    if (stick->my_line.length() == 0) { // a dot: keep its direction, for its gradient
                        const double turn = qDegreesToRadians(object.angles[i]);
                        stick->my_line.setP2(stick->my_line.p1() + QPointF(qCos(turn), -qSin(turn)) * 1e-6);
                    }
                    NodeFields style = node.fields;
                    style.outline_color = pose.outline;
                    style.gradient_color = pose.gradient;
                    style.trap_start *= float(scale * pose.scale);
                    style.trap_end *= float(scale * pose.scale);
                    int approximations = 0; // counted once per library figure, not per frame
                    ApplyNodeStyle(stick, style, node.fields.use_color ? pose.color : object.color,
                                   pose.thickness * scale, &approximations);
                    CurveNodeStick(stick, pose.curve * scale, -1.0); // -1: the line is already mirrored to y down
                    stick->z = (z_base[o] + rank[i]) / 100.0;
                    stick->frozen = node.fields.is_static;
                    McAnchor anchor = anchors[o];
                    if (node.parent > 0)
                        anchor = {sticks[node.parent], sticks[node.parent]->stepchild};
                    AttachMcStick(figure, stick, anchor);
                    sticks[i] = stick;
                }
                for (const McPolyfill &poly : lib.polyfills) {
                    int anchor_node = lib.node_of_draw.value(poly.anchor_draw, -1);
                    QList<int> outline = {anchor_node}; // the anchor is the first vertex, as in ImportNodes()
                    for (qint32 draw : poly.vertex_draws)
                        outline.append(lib.node_of_draw.value(draw, -1));
                    if (outline.contains(-1) || outline.count() < 2)
                        continue;
                    // an edge between a node and its own child follows that child's curve
                    // (each segment shapes one edge: a two-vertex outline closes along its chord)
                    QVector<QPointF> verts;
                    QSet<int> arcs_used;
                    for (int k = 0; k < outline.count(); k++) {
                        const int a = outline[k], b = outline[(k + 1) % outline.count()];
                        const QPointF pa = build.Map(object.points[a]), pb = build.Map(object.points[b]);
                        verts.append(pa);
                        if (lib.nodes[b].parent == a && !arcs_used.contains(b)) {
                            arcs_used.insert(b);
                            verts.append(ArcPoints(pa, pb, object.poses[b].curve * scale, -1.0, 8));
                        } else if (lib.nodes[a].parent == b && !arcs_used.contains(a)) {
                            arcs_used.insert(a);
                            QList<QPointF> arc = ArcPoints(pb, pa, object.poses[a].curve * scale, -1.0, 8);
                            std::reverse(arc.begin(), arc.end());
                            verts.append(arc);
                        }
                    }
                    StickData *anchor_stick = sticks[anchor_node];
                    double z = (anchor_stick ? anchor_stick->z : z_base[o] / 100.0) - 0.005;
                    StickData *stick = MakePolygonStick(verts, build.Map(object.points[anchor_node]),
                                                        poly.own_color ? poly.color : object.color, z);
                    AttachMcStick(figure, stick, anchor_stick ? McAnchor{anchor_stick, anchor_stick->stepchild}
                                                              : anchors[o]);
                    build.polyfills++;
                }
                for (int child : children[o]) {
                    int node = lib.node_of_draw.value(join_node[child], 0);
                    anchors[child] = node > 0 ? McAnchor{sticks[node], sticks[node]->stepchild} : anchors[o];
                }
            }
            queue.append(children[o]);
        }
        if (figure->stick_list.isEmpty()) {
            delete figure; // a lone root node: nothing to draw
            continue;
        }
        figure->current_stick = figure->master_stick;
        layers.append(figure);
        layer_keys << members.join(QLatin1Char(','));
    }
    *key = layer_keys.join(QLatin1Char('|'));
    return layers;
}

} // namespace

StkFormat::NodemcClip::~NodemcClip()
{
    for (QList<StickFigureData *> &frame : frames)
        qDeleteAll(frame);
}

/**
 * @details Layout reverse-engineered from 4.1.7..4.3.4 sample clips (FOREIGN_FORMATS_MANIFEST.md
 * §1.4); the whole payload must parse to its exact last byte or the file is refused, which is
 * what keeps an unknown variant from being half-read. Everything is parsed and validated first;
 * the figures are built only after, so a refused file changes nothing.
 */
bool StkFormat::ImportNodemc(const QString &path, const QRectF &canvas, NodemcClip *clip,
                             QStringList *warnings, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QObject::tr("Cannot open %1.").arg(path);
        return false;
    }
    QByteArray raw = file.readAll();
    file.close();
    static const char kMagic[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    if (raw.size() < 9 + 18 || std::memcmp(raw.constData(), kMagic, 9) != 0) {
        *error = QObject::tr("Not a Stick Nodes movie clip (.nodemc) file.");
        return false;
    }
    QByteArray payload = Gunzip(raw.mid(9));
    if (payload.isEmpty()) {
        *error = QObject::tr("Not a supported .nodemc file (corrupt compressed data).");
        return false;
    }
    raw.clear();

    ByteCursor cur(payload, true);
    qint32 version = cur.I32();
    qint32 build = cur.I32();
    if (cur.Failed() || version < 400 || version > kNodesNewestVersion || build > kNodesNewestBuild) {
        *error = version > kNodesNewestVersion || build > kNodesNewestBuild
                ? QObject::tr("This .nodemc file was made with a newer Stick Nodes version (v%1 build %2) than supported.")
                  .arg(version).arg(build)
                : QObject::tr("Unsupported .nodemc version (v%1 build %2).").arg(version).arg(build);
        return false;
    }
    ReadMcString(cur);                              // clip title
    qint32 frame_count = cur.I32();
    qint32 figure_count = cur.I32();
    qint32 sprite_count = cur.I32();
    cur.I32();                                      // unknown, 0 in every sample
    qint32 image_count = cur.I32();
    qint32 image_w = cur.I32(), image_h = cur.I32();
    if (cur.Failed() || frame_count < 1 || frame_count > 100000 || figure_count < 0 || figure_count > 100000
            || sprite_count < 0 || sprite_count > 100000 || image_count < 0 || image_count > 1000
            || image_w < 0 || image_w > 16384 || image_h < 0 || image_h > 16384) {
        *error = QObject::tr("Corrupt .nodemc file (header).");
        return false;
    }
    cur.Skip(qint64(image_w) * image_h * 4 * image_count); // embedded images, not imported
    cur.Skip(14);                                   // i32, i32, i32, i16: clip settings, unused

    QList<McFigure> library;
    for (qint32 i = 0; i < figure_count; i++) {
        McFigure figure;
        figure.name = ReadMcString(cur);
        if (cur.Failed() || !ReadMcFigure(cur, &figure)) {
            *error = QObject::tr("Corrupt or unsupported .nodemc file (library figure %1).").arg(i + 1);
            return false;
        }
        library.append(figure);
    }
    QList<McSprite> sprites;
    for (qint32 i = 0; i < sprite_count; i++) {
        McSprite sprite;
        const bool group = cur.U8() == 1;
        sprite.name = ReadMcString(cur);
        if (group) {
            // a sprite group (Harmonicans-Pack-Number-1-Movieclip): id, member count, member
            // ids; no pixels. It keeps its slot so frame objects still index the right sprite
            cur.I32();
            qint32 members = cur.I32();
            if (cur.Failed() || members < 0 || qint64(members) * 4 > cur.Remaining()) {
                *error = QObject::tr("Corrupt .nodemc file (sprite %1).").arg(i + 1);
                return false;
            }
            cur.Skip(qint64(members) * 4);
            sprites.append(sprite);
            continue;
        }
        cur.Skip(4 + 2 + 16 + 1);                  // id, two flags, anchor and scale, flag
        qint32 w = cur.I32(), h = cur.I32(), length = cur.I32();
        if (cur.Failed() || w < 1 || w > 8192 || h < 1 || h > 8192 || qint64(length) != qint64(w) * h * 4
                || length > cur.Remaining()) {
            *error = QObject::tr("Corrupt .nodemc file (sprite %1).").arg(i + 1);
            return false;
        }
        QByteArray pixels = cur.Bytes(length);
        sprite.image = QImage(reinterpret_cast<const uchar *>(pixels.constData()), w, h, w * 4,
                              QImage::Format_RGBA8888).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        sprites.append(sprite);
    }

    // frames: a 20-byte header ending in the object count, the objects, the joins
    const bool distortion = version >= 430;        // 4.3.0 added sprite skew/distortion (8 floats)
    // sprite object body: 124 bytes up to v423, one trailing byte more from v427 (Kratos clip,
    // 4.2.7 b108), then the 8 distortion floats; ponytail: v424..426 unseen, assumed 125
    const int sprite_body = distortion ? 157 : version > 423 ? 125 : 124;
    QList<McFrame> frames;
    QHash<qint32, QList<int>> sprite_images;
    int mirrored = 0, distorted = 0;
    QSet<int> used_figures;
    for (qint32 f = 0; f < frame_count; f++) {
        McFrame frame;
        cur.Skip(16);
        qint32 object_count = cur.I32();
        if (cur.Failed() || object_count < 0 || object_count > 100000) {
            *error = QObject::tr("Corrupt or truncated .nodemc file (frame %1).").arg(f + 1);
            return false;
        }
        for (qint32 o = 0; o < object_count; o++) {
            McObject object;
            qint32 type = cur.I32();
            object.index = cur.I32();
            object.id = cur.I32();
            bool sane = !cur.Failed();
            if (sane && type == 0 && object.index >= 0 && object.index < library.count()) {
                const McFigure &lib = library[object.index];
                QByteArray head = cur.Bytes(96);
                ByteCursor h(head, true);
                object.scale = h.F32();
                h.Skip(79);
                object.position.setX(h.F32());
                object.position.setY(h.F32());
                object.color = ReadColorAbgr(h);
                sane = !h.Failed() && SaneMc(object.scale) && object.scale > 0
                        && SaneMc(object.position.x()) && SaneMc(object.position.y());
                for (int i = 0; i < lib.nodes.count() && sane; i++) {
                    QByteArray record = cur.Bytes(83);
                    if (lib.nodes[i].connector)
                        cur.Skip(20);              // connector state, appended to the record
                    ByteCursor r(record, true);
                    McPose pose;
                    r.Skip(33);
                    const bool use_scale = r.U8() != 0; // the node's segment scale, per frame
                    const float scale = r.F32();
                    if (use_scale && qIsFinite(scale) && scale > 0 && scale <= 1000)
                        pose.scale = scale;
                    pose.length = r.F32();
                    pose.thickness = r.I32();
                    pose.angle = r.F32();
                    r.Skip(8);                     // default local and default absolute angle
                    pose.color = ReadColorAbgr(r);
                    pose.gradient = ReadColorAbgr(r);
                    pose.outline = ReadColorAbgr(r);
                    r.Skip(7);                     // u8, colour, 2 bytes: unknown
                    pose.curve = r.I32();          // per frame: may differ from the library's
                    sane = !r.Failed() && SaneMc(pose.length) && SaneMc(pose.angle)
                            && pose.thickness >= 0 && pose.thickness <= 1e6 && qAbs(pose.curve) <= 1000;
                    pose.length *= pose.scale;
                    pose.thickness *= pose.scale;
                    pose.curve *= pose.scale;
                    object.poses.append(pose);
                }
                cur.Skip(24);
                if (sane) {
                    // forward kinematics: each angle is relative to the parent's absolute one,
                    // the root's absolute itself (Stick Nodes' y-up coordinates, counter-clockwise)
                    object.points.resize(lib.nodes.count());
                    QVector<double> &absolute = object.angles;
                    absolute.fill(0.0, lib.nodes.count());
                    object.points[0] = object.position;
                    absolute[0] = object.poses[0].angle;
                    for (int i = 1; i < lib.nodes.count(); i++) {
                        int parent = lib.nodes[i].parent;
                        absolute[i] = absolute[parent] + object.poses[i].angle;
                        double reach = object.poses[i].length * object.scale;
                        object.points[i] = object.points[parent]
                                + QPointF(reach * qCos(qDegreesToRadians(absolute[i])),
                                          reach * qSin(qDegreesToRadians(absolute[i])));
                        sane = sane && SaneMc(object.points[i].x()) && SaneMc(object.points[i].y());
                    }
                    ResolveConnectors(lib, &object.points);
                    used_figures.insert(object.index);
                }
            } else if (sane && type == 2 && object.index >= 0 && object.index < sprites.count()) {
                object.sprite = true;
                QByteArray body = cur.Bytes(sprite_body);
                ByteCursor b(body, true);
                b.Skip(84);
                object.sx = b.F32();
                object.sy = b.F32();
                if (distortion) {
                    bool any = false;
                    for (int k = 0; k < 8; k++)
                        any = (b.F32() != 0.0f) || any;
                    distorted += any;
                }
                b.Skip(8);                         // anchor (0.5, 0.5 = the centre)
                object.position.setX(b.F32());
                object.position.setY(b.F32());
                object.angle = b.F32();
                sane = !b.Failed() && SaneMc(object.sx) && SaneMc(object.sy) && SaneMc(object.angle)
                        && SaneMc(object.position.x()) && SaneMc(object.position.y());
                if (object.sx < 0 || object.sy < 0)
                    mirrored++;
                if (sane) {
                    QList<int> &shown = sprite_images[object.id];
                    if (!shown.contains(object.index))
                        shown.append(object.index);
                }
            } else {
                sane = false;
            }
            if (!sane || cur.Failed()) {
                *error = QObject::tr("Corrupt or unsupported .nodemc file (frame %1, object %2).").arg(f + 1).arg(o + 1);
                return false;
            }
            frame.objects.append(object);
        }
        qint32 join_count = cur.I32();
        if (cur.Failed() || join_count < 0 || join_count > 100000) {
            *error = QObject::tr("Corrupt or truncated .nodemc file (frame %1).").arg(f + 1);
            return false;
        }
        for (qint32 j = 0; j < join_count; j++) {
            McJoin join;
            join.child = cur.I32();
            join.parent_id = cur.I32();
            join.node_draw = cur.I32();
            cur.F32();                             // angle offset: already in the poses
            frame.joins.append(join);
        }
        frames.append(frame);
    }
    if (cur.Failed() || !cur.AtEnd()) {
        *error = QObject::tr("Unsupported or corrupt .nodemc layout (the file does not end where expected).");
        return false;
    }
    for (QList<int> &shown : sprite_images)
        std::sort(shown.begin(), shown.end());
    McBuild context;
    context.library = &library;
    context.sprites = &sprites;
    context.sprite_images = &sprite_images;
    // the clip's frame is Stick Nodes' 1920x1080 stage, y up from its bottom-left corner (its
    // thumbnails are that stage at 1/3): the stage goes onto the canvas, scaled down only, so what
    // lies off the stage stays off the canvas (Kit Bodega parks spare parts below the stage, and a
    // thickness-0 helper of Kratos' body reaches 1418 units off it: fitting either shrank the clip)
    // ponytail: every sample's stage is 1920x1080; none stores another size that was found
    const QRectF stage(0, 0, 1920, 1080);
    context.from = stage.center();
    context.to = canvas.center();
    context.factor = qMin(1.0, qMin(canvas.width() / stage.width(), canvas.height() / stage.height()));
    QList<QList<StickFigureData *>> built;
    QStringList keys;
    int most_broken = 0;
    bool any_layer = false;
    for (const McFrame &frame : frames) {
        QString key;
        context.broken_joins = 0;
        built.append(BuildMcFrame(frame, context, &key));
        keys << key;
        most_broken = qMax(most_broken, context.broken_joins);
        any_layer = any_layer || !built.last().isEmpty();
    }
    if (!any_layer) {
        for (QList<StickFigureData *> &frame : built)
            qDeleteAll(frame);
        *error = QObject::tr("The movie clip contains no figures or sprites.");
        return false;
    }

    for (QList<StickFigureData *> &frame : clip->frames)
        qDeleteAll(frame);
    clip->frames = built;
    clip->consistent = keys.count(keys.first()) == keys.count() && !built.first().isEmpty();
    clip->layer_names.clear();
    if (clip->consistent)
        for (StickFigureData *figure : built.first())
            clip->layer_names << figure->name;

    // feature warnings, counted once per library figure used rather than once per frame
    int stretchy = 0, locks = 0, connectors = 0, approximations = 0;
    for (int index : used_figures) {
        for (const McNode &node : library[index].nodes) {
            if (node.parent < 0)
                continue;
            stretchy += node.fields.is_stretchy;
            locks += node.fields.angle_locked;
            connectors += node.connector;
            approximations += node.fields.type == 3 || node.fields.type == 5 || node.fields.type == 6
                    || node.fields.type == 7 || node.fields.type < 0 || node.fields.type > 7;
        }
    }
    if (image_count > 0)
        warnings->append(QObject::tr("%1 embedded image(s) of the clip not imported.").arg(image_count));
    if (context.polyfills > 0)
        warnings->append(QObject::tr("Polygon fills imported as polygon sticks (each attached to one joint; it moves rigidly with it instead of deforming)."));
    if (most_broken > 0)
        warnings->append(QObject::tr("%1 join(s) between objects could not be resolved; those objects were imported as separate layers.").arg(most_broken));
    if (mirrored > 0)
        warnings->append(QObject::tr("%1 mirrored sprite placement(s) imported unmirrored.").arg(mirrored));
    if (distorted > 0)
        warnings->append(QObject::tr("%1 skewed/distorted sprite placement(s) imported undistorted.").arg(distorted));
    if (stretchy > 0)
        warnings->append(QObject::tr("%1 stretchy segment(s) imported as rigid sticks.").arg(stretchy));
    if (locks > 0)
        warnings->append(QObject::tr("%1 angle/drag lock(s) ignored.").arg(locks));
    if (connectors > 0)
        warnings->append(QObject::tr("%1 connector(s) imported as normal sticks.").arg(connectors));
    if (approximations > 0)
        warnings->append(QObject::tr("%1 shape segment(s) (triangles/trapezoids/ellipses/polygons) approximated.").arg(approximations));
    return true;
}

/// @details Each snapshot is a CaptureVariation() of that clip frame's layer, so applying one
/// places the frame's pose on the layer's master, as any figure variation is.
QList<StickFigureData *> StkFormat::NodemcLayersAsVariations(const NodemcClip &clip, const QList<int> &layers)
{
    QList<StickFigureData *> figures;
    if (clip.frames.isEmpty())
        return figures;
    for (int layer : layers) {
        if (layer < 0 || layer >= clip.frames.first().count())
            continue;
        StickFigureData *live = clip.frames.first()[layer]->Clone();
        if (clip.frames.count() > 1) {
            for (int k = 0; k < clip.frames.count(); k++) {
                live->variations.names << QObject::tr("Frame %1").arg(k + 1);
                live->variations.snapshots << (k == 0 ? nullptr : CaptureVariation(*clip.frames[k].value(layer, clip.frames.first()[layer])));
            }
            live->variations.active = 0;
        }
        figures.append(live);
    }
    return figures;
}

// ==================================================================== export ====

bool StkFormat::ExportStk(const QString &path, const StickFigureData &figure,
                          StkVariant variant, QStringList *warnings, QString *error)
{
    if (figure.stick_list.isEmpty()) {
        *error = QObject::tr("The figure has no sticks.");
        return false;
    }
    if (figure.stick_list.count() > 65535
            || (variant == PIVOT2 && figure.stick_list.count() > 255)) {
        *error = (variant == PIVOT2)
                ? QObject::tr("The Pivot 2 format supports at most 255 sticks; use the Pivot 5 format instead.")
                : QObject::tr("Too many sticks for the STK format (max 65535).");
        return false;
    }

    QList<ExportSegment> segments;
    QList<ExportPolyfill> polyfills;
    // PIVOT2 has no fills: no polyfill list ⇒ ResolveExportSegments degrades + warns
    if (!ResolveExportSegments(figure, &segments,
                               variant == PIVOT5 ? &polyfills : nullptr, warnings, error))
        return false;
    // i carrier dei vertici si aggiungono DOPO la guardia sul conteggio degli stick
    if (segments.count() > 65535 || (variant == PIVOT2 && segments.count() > 255)) {
        *error = QObject::tr("Too many segments for the STK format once polygon vertices are counted.");
        return false;
    }

    QByteArray bytes;
    if (variant == PIVOT5) {
        bytes.append(char(0x7A));
        bytes.append(CompressZlib(WriteModernPayload(segments, polyfills)));
    } else {
        bytes = WriteV2Payload(segments, warnings);
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QObject::tr("Cannot write %1.").arg(path);
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        *error = QObject::tr("Write failed on %1.").arg(path);
        file.close();
        return false;
    }
    file.close();
    return true;
}

bool StkFormat::ExportNodes(const QString &path, const StickFigureData &figure,
                            QStringList *warnings, QString *error)
{
    const QList<StickData *> &sticks = figure.stick_list;
    if (sticks.isEmpty()) {
        *error = QObject::tr("The figure has no sticks.");
        return false;
    }
    if (sticks.count() > 65535) {
        *error = QObject::tr("Too many sticks for the .nodes exporter (max 65535).");
        return false;
    }
    StickData *master = figure.master_stick ? figure.master_stick : sticks.first();

    // draw_order_index: the figure-wide draw sequence, from z (list position breaks ties);
    // the root joint takes index 0, sticks get 1..n
    QList<int> by_z;
    for (int i = 0; i < sticks.count(); i++)
        by_z.append(i);
    std::sort(by_z.begin(), by_z.end(), [&sticks](int a, int b) {
        if (sticks[a]->z != sticks[b]->z)
            return sticks[a]->z < sticks[b]->z;
        return a < b;
    });
    QVector<qint32> draw_rank(sticks.count());
    for (int pos = 0; pos < by_z.count(); pos++)
        draw_rank[by_z[pos]] = pos + 1;

    // node 0 = the root joint (a pure origin, sitting at the master's P1)
    QList<NodeExport> nodes;
    NodeExport root;
    root.type = -1;
    root.color = QColor(0, 0, 0, 255);
    root.outline_color = root.color;
    nodes.append(root);
    QList<int> parent_node; // parent-node index of each emitted node, root included
    parent_node.append(0);

    // pre-pass: allocate node slots — one per stick, except a MULTILINE which becomes
    // a CHAIN of nodes (one per path edge); children attach to the chain's LAST node.
    // The allocation must exist up front because stick_list order doesn't guarantee
    // parent-before-child.
    QHash<StickData *, int> first_node_of, last_node_of;
    {
        int next_slot = 1;
        for (StickData *stick : sticks) {
            int expansion = (stick->stick_type == StickData::MULTILINE
                             && !stick->polygon_points.isEmpty())
                    ? stick->polygon_points.count() + 1 : 1;
            first_node_of.insert(stick, next_slot);
            last_node_of.insert(stick, next_slot + expansion - 1);
            next_slot += expansion;
        }
    }
    qint32 next_draw = sticks.count() + 1; // draw indices oltre il root (0) e gli stick (1..n)

    QPointF origin = master->my_line.p1();
    int images = 0, ellipses = 0, subpixel = 0, multilines = 0;
    int flattened_paints = 0; // come in ResolveExportSegments(): .nodes ha un solo colore per nodo
    bool orphan_warned = false, curvature_warned = false;

    for (int i = 0; i < sticks.count(); i++) {
        StickData *stick = sticks[i];
        NodeExport node;
        node.stick = stick;
        node.draw_index = draw_rank[i];
        node.is_static = stick->frozen;

        // parent node: the master and its origin-attached stepchildren hang off the
        // root joint; everyone else off their parent stick's (last) node
        int parent = 0;
        if (stick != master) {
            if (!stick->parent) {
                if (!orphan_warned) {
                    warnings->append(QObject::tr("A stick without a parent was attached to the figure origin."));
                    orphan_warned = true;
                }
            } else if (!(stick->stepchild && stick->parent == master)) {
                parent = last_node_of.value(stick->parent, 0);
            }
        }

        // geometry: node position = the stick's free end, expressed relative to the
        // parent node's position (both pose representations derive from this offset)
        QPointF parent_pos = (parent == 0) ? origin : stick->parent->my_line.p2();
        PlaceNode(&node, stick->my_line.p2() - parent_pos);

        if (!IsFlatPaint(stick->pen.brush()) || !IsFlatPaint(stick->brush))
            flattened_paints++;
        QColor pen_color = FlattenFill(stick->pen.brush());
        QColor brush_color = (stick->brush.style() != Qt::NoBrush) ? FlattenFill(stick->brush)
                                                                  : pen_color;
        double pen_width = (stick->pen.style() == Qt::NoPen) ? 0.0 : stick->pen.widthF();
        auto rounded_thickness = [&subpixel](double width) -> qint32 {
            if (width <= 0.0)
                return 0;
            qint32 rounded = qRound(width);
            if (rounded == 0) { // .nodes thickness is an int: keep hairlines visible
                subpixel++;
                rounded = 1;
            }
            return rounded;
        };
        node.color = pen_color;
        node.outline_color = pen_color;
        node.thickness = rounded_thickness(pen_width);
        node.trap_start = float(node.thickness);
        node.trap_end = float(node.thickness);

        // MULTILINE: la catena di nodi sostituisce il singolo nodo dello stick
        if (stick->stick_type == StickData::MULTILINE && !stick->polygon_points.isEmpty()) {
            multilines++;
            QList<QPointF> verts;
            verts << stick->DrawnLine().p1(); // gli estremi come disegnati, Stick Transform inclusa
            QTransform t = stick->PolygonTransform();
            for (const QPointF &pt : stick->polygon_points)
                verts << t.map(pt);
            verts << stick->DrawnLine().p2();
            for (float c : stick->vertex_curvatures) {
                if (c > 0.001f && !curvature_warned) {
                    warnings->append(QObject::tr("Curved multi-line corners were exported as sharp angles."));
                    curvature_warned = true;
                }
            }
            // un nodo per vertice (P1 escluso), in ordine di indice così P2 resta l'ultimo,
            // cioè last_node_of; il nodo pende da quello del suo vertice genitore (un rimando
            // in avanti va bene: l'albero si scrive dai children, non dall'ordine)
            QList<qint32> parents = stick->MultilineParents();
            const int base = nodes.count(); // nodo del vertice v = base + v - 1
            for (int v = 1; v < verts.count(); v++) {
                int up = parents[v];
                NodeExport link;
                link.type = 0;
                link.is_static = stick->frozen; // the chain is the stick: frozen as a whole
                link.draw_index = (v == 1) ? draw_rank[i] : next_draw++;
                QPointF from = (up == 0) ? parent_pos : verts[up];
                PlaceNode(&link, verts[v] - from);
                double width_a = stick->vertex_widths.value(up, pen_width);
                double width_b = stick->vertex_widths.value(v, pen_width);
                link.thickness = rounded_thickness((width_a + width_b) / 2.0);
                link.trap_start = float(link.thickness);
                link.trap_end = float(link.thickness);
                link.color = pen_color;
                link.outline_color = pen_color;
                nodes.append(link);
                parent_node.append(up == 0 ? parent : base + up - 1);
            }
            continue;
        }

        switch (stick->stick_type) {
        case StickData::LINE:
            node.type = (stick->pen.capStyle() == Qt::RoundCap) ? 0 : 1;
            break;
        case StickData::CIRCLE:
            node.type = (stick->brush.style() == Qt::NoBrush) ? 2 : 4;
            node.hollow = node.type == 2; // a Stick Nodes circle is filled unless hollow
            if (node.type == 4)
                node.color = brush_color; // fill color; the outline keeps the pen color
            if (!qFuzzyCompare(stick->img_w_scale, 1.0f))
                ellipses++;
            break;
        case StickData::RECT:
        case StickData::TRAPEZOID:
        case StickData::TAPER:
            node.type = 6;
            node.color = brush_color;
            node.trap_start = stick->img_w_scale;
            node.trap_end = (stick->stick_type == StickData::RECT) ? stick->img_w_scale
                                                                   : stick->img_h_scale;
            node.trap_ratio = (node.trap_start > 0) ? node.trap_end / node.trap_start : 1.0f;
            node.thickness = rounded_thickness(node.trap_start);
            if (stick->stick_type == StickData::TAPER) {
                node.trap_rounded_start = !stick->hard_bottom;
                node.trap_rounded_end = !stick->hard_top;
            }
            break;
        case StickData::POLYGON:
            // scheletro invisibile: il riempimento viaggia nella sezione polyfill in coda
            node.type = 0;
            node.thickness = 0;
            break;
        case StickData::MULTILINE: // senza vertici interni è un semplice segmento
            node.type = 0;
            node.thickness = rounded_thickness((stick->vertex_widths.value(0, pen_width)
                                                + stick->vertex_widths.value(1, pen_width)) / 2.0);
            break;
        case StickData::TEXT: // il formato non ha testo: esce come stick normale (spec)
            node.type = 0;
            break;
        case StickData::IMAGE:
        default:
            node.type = 0;
            images++;
            break;
        }
        nodes.append(node);
        parent_node.append(parent);
    }

    // POLYGON sticks → un nodo carrier invisibile per vertice (figli del nodo dello
    // scheletro) + un record polyfill nel trailer che li referenzia per draw index
    struct NodesPolyfill {
        qint32 anchor_draw = 0;
        QColor color;
        QList<qint32> attached;
    };
    QList<NodesPolyfill> polyfills;
    int polygons = 0;
    for (int i = 0; i < sticks.count(); i++) {
        StickData *stick = sticks[i];
        if (stick->stick_type != StickData::POLYGON || stick->polygon_points.isEmpty())
            continue;
        polygons++;
        NodesPolyfill poly;
        poly.color = FlattenFill((stick->brush.style() != Qt::NoBrush) ? stick->brush
                                                                      : stick->pen.brush());
        QTransform t = stick->PolygonTransform();
        QPointF base = stick->my_line.p2(); // position of the skeleton node
        for (int k = 0; k < stick->polygon_points.count(); k++) {
            const QPointF &pt = stick->polygon_points[k];
            NodeExport carrier;
            carrier.type = 0;
            if (k == 0) {
                // the anchor is the outline's first vertex: the first carrier, taking the
                // polygon's draw position over from its skeleton node
                carrier.draw_index = draw_rank[i];
                nodes[last_node_of.value(stick)].draw_index = next_draw++;
                poly.anchor_draw = carrier.draw_index;
            } else {
                carrier.draw_index = next_draw++;
                poly.attached.append(carrier.draw_index);
            }
            PlaceNode(&carrier, t.map(pt) - base);
            carrier.is_static = stick->frozen;
            carrier.thickness = 0; // invisible: it only exists to carry the vertex
            carrier.color = QColor(0, 0, 0, 0);
            carrier.outline_color = carrier.color;
            nodes.append(carrier);
            parent_node.append(last_node_of.value(stick));
        }
        polyfills.append(poly);
    }
    if (nodes.count() > 65535) {
        *error = QObject::tr("Too many nodes for the .nodes format once polygon/multi-line vertices are counted.");
        return false;
    }

    // local angles: each node's direction relative to its parent node's direction —
    // this chain is what Stick Nodes itself treats as the authoritative pose
    for (int i = 1; i < nodes.count(); i++)
        nodes[i].local_angle_deg = NormalizeDegrees(nodes[i].global_angle_deg
                                                    - nodes[parent_node[i]].global_angle_deg);

    // tree: children in stick_list order under their resolved parent node
    for (int i = 1; i < nodes.count(); i++)
        nodes[parent_node[i]].children.append(i);
    // a .nodes reader takes the root's FIRST child as the figure's main branch —
    // keep that role on the master even if it isn't first in stick_list
    int master_node = first_node_of.value(master);
    int master_pos = nodes[0].children.indexOf(master_node);
    if (master_pos > 0)
        nodes[0].children.move(master_pos, 0);

    ByteWriter writer;
    writer.I32(kNodesExportVersion);
    writer.I32(kNodesExportBuild);
    writer.F32(1.0f);                    // figure scale
    WriteColorAbgr(writer, QColor(0, 0, 0, 255));

    // depth-first pre-order, exactly the shape the reader recurses over; iterative so
    // a pathological parent chain cannot overflow the C++ stack
    int emitted = 0;
    WriteNodeRecord(writer, nodes[0]);
    emitted++;
    QList<QPair<int, int>> stack; // node index, next-child cursor
    stack.append(qMakePair(0, 0));
    while (!stack.isEmpty()) {
        QPair<int, int> &top = stack.last();
        if (top.second >= nodes[top.first].children.count()) {
            stack.removeLast();
            continue;
        }
        int child = nodes[top.first].children[top.second++];
        WriteNodeRecord(writer, nodes[child]);
        emitted++;
        stack.append(qMakePair(child, 0));
    }
    if (emitted != nodes.count()) { // a parent-pointer cycle would leave nodes unreachable
        *error = QObject::tr("The figure's stick tree is inconsistent; cannot export.");
        return false;
    }
    // polyfill trailer (v>=230): plan §2.9 record layout; anchor and vertices are
    // referenced by draw index
    writer.I32(polyfills.count());
    for (const NodesPolyfill &poly : polyfills) {
        writer.I32(poly.anchor_draw);
        WriteColorAbgr(writer, poly.color);
        writer.U8(1); // use_polyfill_color: il colore è sempre esplicito
        writer.I32(poly.attached.count());
        for (qint32 draw : poly.attached)
            writer.I32(draw);
    }
    writer.I32(0); // connector endpoints (b>=38)

    if (polygons > 0)
        warnings->append(QObject::tr("%1 polygon stick(s) exported as a polygon fill plus invisible vertex nodes.")
                         .arg(polygons));
    if (multilines > 0)
        warnings->append(QObject::tr("%1 multi-line stick(s) exported as chains of welded segments.")
                         .arg(multilines));
    if (images > 0)
        warnings->append(QObject::tr("%1 image stick(s) exported as plain segments.").arg(images));
    if (ellipses > 0)
        warnings->append(QObject::tr("Squashed circles (ellipses) were exported as plain circles."));
    if (subpixel > 0)
        warnings->append(QObject::tr("%1 sub-pixel line width(s) rounded up to 1 (.nodes thickness is integer).").arg(subpixel));
    if (flattened_paints > 0)
        warnings->append(QObject::tr("%1 stick(s): pattern/gradient/image fill or stroke exported as a flat color.")
                         .arg(flattened_paints));

    // the .nodes container is the bare zlib stream, no marker byte
    QByteArray bytes = CompressZlib(writer.out);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QObject::tr("Cannot write %1.").arg(path);
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        *error = QObject::tr("Write failed on %1.").arg(path);
        file.close();
        return false;
    }
    file.close();
    return true;
}
