#include "morphrig.h"
#include <QLineF>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <cstring>

/// @details Moved here from myview.cpp (the freehand magnet's warp) so the morph skin samples the
/// same way. Pixel centres sit at +0.5, so an identity map copies the image exactly.
QRgb SampleBilinear(const QImage &img, double x, double y)
{
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    double sum[4] = {0, 0, 0, 0};
    for(int j = 0; j < 2; j++){
        const int py = y0 + j;
        if(py < 0 || py >= img.height())
            continue;
        const QRgb *row = reinterpret_cast<const QRgb*>(img.constScanLine(py));
        for(int i = 0; i < 2; i++){
            const int px = x0 + i;
            if(px < 0 || px >= img.width())
                continue;
            const double w = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            sum[0] += qRed(row[px]) * w;
            sum[1] += qGreen(row[px]) * w;
            sum[2] += qBlue(row[px]) * w;
            sum[3] += qAlpha(row[px]) * w;
        }
    }
    return qRgba(qRound(sum[0]), qRound(sum[1]), qRound(sum[2]), qRound(sum[3]));
}

/// @details parent < own index, so one forward pass marks the whole subtree.
QList<int> MorphSubtree(const QList<MorphVertex> &rig, int index)
{
    QList<int> subtree;
    if(index < 0 || index >= rig.size())
        return subtree;
    QVector<bool> inside(rig.size(), false);
    inside[index] = true;
    subtree << index;
    for(int i = index + 1; i < rig.size(); i++){
        const int parent = rig[i].parent;
        if(parent >= 0 && parent < i && inside[parent]){
            inside[i] = true;
            subtree << i;
        }
    }
    return subtree;
}

bool MorphPosed(const QList<MorphVertex> &rig)
{
    for(const MorphVertex &v : rig)
        if(v.pos != v.rest)
            return true;
    return false;
}

/// @details The stick chain rule: StickGraphicsItem::Rotate() points the stick at the cursor with
/// QLineF::setAngle() (length kept) and translates every descendant by the free end's displacement.
/// A zero-length bone has no direction to turn, so it translates like a root.
void MoveMorphVertex(QList<MorphVertex> &rig, int index, const QPointF &target, bool free, bool rest)
{
    if(index < 0 || index >= rig.size())
        return;
    const MorphVertex &v = rig[index];
    const QPointF current = rest ? v.rest : v.pos;
    QPointF to = target;
    if(!free && v.parent >= 0){
        const QPointF pivot = rest ? rig[v.parent].rest : rig[v.parent].pos;
        QLineF bone(pivot, current);
        if(bone.length() > 0 && target != pivot){
            bone.setAngle(QLineF(pivot, target).angle());
            to = bone.p2();
        }
    }
    const QPointF delta = to - current;
    const QList<int> moved = free ? QList<int>{index} : MorphSubtree(rig, index);
    for(int i : moved){
        if(rest)
            rig[i].rest += delta;
        rig[i].pos += delta;
    }
}

/// @details The subtree is closed downward, so a kept vertex never has a removed parent.
void RemoveMorphSubtree(QList<MorphVertex> &rig, int index)
{
    const QList<int> gone = MorphSubtree(rig, index);
    if(gone.isEmpty())
        return;
    QVector<int> renumber(rig.size(), -1);
    for(int i : gone)
        renumber[i] = -2;
    QList<MorphVertex> kept;
    for(int i = 0; i < rig.size(); i++){
        if(renumber[i] == -2)
            continue;
        renumber[i] = kept.size();
        MorphVertex v = rig[i];
        v.parent = v.parent >= 0 ? renumber[v.parent] : -1;
        kept << v;
    }
    rig = kept;
}

/// @details theta in y-down coordinates (atan2(y, x)), which is the sense QTransform::rotateRadians() turns.
QTransform MorphBoneTransform(const QList<MorphVertex> &rig, int index)
{
    const MorphVertex &v = rig[index];
    double theta = 0;
    if(v.parent >= 0 && v.parent < index){
        const MorphVertex &p = rig[v.parent];
        const QPointF posed = v.pos - p.pos, setup = v.rest - p.rest;
        if(!posed.isNull() && !setup.isNull())
            theta = std::atan2(posed.y(), posed.x()) - std::atan2(setup.y(), setup.x());
    }
    return QTransform::fromTranslate(-v.rest.x(), -v.rest.y()) * QTransform().rotateRadians(theta)
            * QTransform::fromTranslate(v.pos.x(), v.pos.y());
}

QRectF MorphBounds(const QList<MorphVertex> &rig)
{
    QRectF bounds;
    for(const MorphVertex &v : rig){
        const QPointF r(v.size, v.size);
        bounds |= QRectF(v.rest - r, v.rest + r);
        bounds |= QRectF(v.pos - r, v.pos + r);
    }
    return bounds;
}

bool MorphRigsCompatible(const QList<MorphVertex> &a, const QList<MorphVertex> &b)
{
    if(a.size() != b.size())
        return false;
    for(int i = 0; i < a.size(); i++)
        if(a[i].parent != b[i].parent)
            return false;
    return true;
}

void RepairMorphRig(QList<MorphVertex> &rig)
{
    for(int i = 0; i < rig.size(); i++){
        MorphVertex &v = rig[i];
        if(v.parent < -1 || v.parent >= i)
            v.parent = -1;
        if(!(v.weight >= 0)) // NaN too
            v.weight = 0;
        v.weight = qMin(v.weight, 1.0);
        if(!(v.size >= 0))
            v.size = 0;
    }
}

namespace {
/// The skin mesh over an image: cells of MORPH_MESH_STEP pixels (the last row and column clipped to
/// the image), nodes on their corners.
struct Mesh
{
    int w, h, cols, rows;
    explicit Mesh(const QSize &size)
        : w(size.width()), h(size.height()),
          cols((size.width() + MORPH_MESH_STEP - 1) / MORPH_MESH_STEP),
          rows((size.height() + MORPH_MESH_STEP - 1) / MORPH_MESH_STEP) {}
    int Nodes() const { return (cols + 1) * (rows + 1); }
    /// node (c, r) in image pixels
    QPointF Node(int c, int r) const { return QPointF(qMin(c * MORPH_MESH_STEP, w), qMin(r * MORPH_MESH_STEP, h)); }
};

/// Brings @p skin in line with the source pixels and the rig's rest setup: the premultiplied source and
/// its filled cells when the pixels changed, every node's influences when the setup (or the source's
/// place) changed. A pose alone changes neither, which is what makes a drag cheap.
void PrepareSkin(MorphSkin &skin, const QImage &image, const QPoint &origin, const QList<MorphVertex> &rig,
                 const Mesh &mesh)
{
    bool new_source = false;
    if(skin.source_key != image.cacheKey() || skin.premultiplied.size() != image.size()){
        new_source = true;
        skin.source_key = image.cacheKey();
        skin.premultiplied = image.format() == QImage::Format_ARGB32_Premultiplied
                ? image : image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        skin.filled.fill(false, mesh.cols * mesh.rows);
        for(int y = 0; y < mesh.h; y++){
            const QRgb *row = reinterpret_cast<const QRgb*>(skin.premultiplied.constScanLine(y));
            bool *cells = skin.filled.data() + (y / MORPH_MESH_STEP) * mesh.cols;
            for(int x = 0; x < mesh.w; x++)
                if(qAlpha(row[x]) != 0){
                    cells[x / MORPH_MESH_STEP] = true;
                    x = (x / MORPH_MESH_STEP + 1) * MORPH_MESH_STEP - 1; // the rest of this cell's row can't matter
                }
        }
    }
    QVector<double> setup;
    setup.reserve(rig.size() * 4);
    for(const MorphVertex &v : rig)
        setup << v.rest.x() << v.rest.y() << v.weight << v.size;
    if(!new_source && skin.origin == origin && skin.setup == setup && skin.first.size() == mesh.Nodes() + 1)
        return;
    skin.origin = origin;
    skin.setup = setup;
    skin.first.resize(mesh.Nodes() + 1);
    skin.influences.clear();
    for(int r = 0, n = 0; r <= mesh.rows; r++){
        for(int c = 0; c <= mesh.cols; c++, n++){
            skin.first[n] = skin.influences.size();
            const QPointF x = mesh.Node(c, r) + QPointF(origin);
            for(int i = 0; i < rig.size(); i++){
                const MorphVertex &v = rig[i];
                const double dx = x.x() - v.rest.x(), dy = x.y() - v.rest.y();
                if(v.weight <= 0 || std::abs(dx) >= v.size || std::abs(dy) >= v.size)
                    continue;
                const double w = v.weight * CoreFalloff(std::hypot(dx, dy) / v.size, 0);
                if(w > 0)
                    skin.influences << qMakePair(i, float(w));
            }
        }
    }
    skin.first[mesh.Nodes()] = skin.influences.size();
}

/// Fills one destination triangle of @p out (whose top-left is grid point @p out_origin) from the source
/// triangle of @p src (image pixels), affinely, row by row over the span the triangle covers at each
/// pixel centre's height. Fully transparent samples are not written, so a moved cell never punches a
/// hole in what is already there. Where the triangle squeezes the source (one output pixel spans more
/// than about 1.5 source pixels along a side) each pixel averages a grid of samples spread over the
/// source it covers, about one per source pixel and at most MAX_SAMPLES per side: one bilinear sample
/// there would pick a single stroke out of several and draw the squeezed band as jagged noise.
void RasterTriangle(QImage &out, const QPoint &out_origin, const QImage &src, const QPointF d[3], const QPointF s[3])
{
    constexpr int MAX_SAMPLES = 8; // ponytail: a fixed cap, so a band squeezed more than 8x still aliases a little
    const double ux = d[1].x() - d[0].x(), uy = d[1].y() - d[0].y();
    const double vx = d[2].x() - d[0].x(), vy = d[2].y() - d[0].y();
    const double det = ux * vy - vx * uy;
    if(std::abs(det) < 1e-9)
        return;
    // barycentric l1 = i11 t + i12 dy, l2 = i21 t + i22 dy, t and dy measured from d0
    const double i11 = vy / det, i12 = -vx / det, i21 = -uy / det, i22 = ux / det;
    // source = s0 + l1 (s1 - s0) + l2 (s2 - s0)
    const double sux = s[1].x() - s[0].x(), suy = s[1].y() - s[0].y();
    const double svx = s[2].x() - s[0].x(), svy = s[2].y() - s[0].y();
    const double a11 = sux * i11 + svx * i21, a12 = sux * i12 + svx * i22;
    const double a21 = suy * i11 + svy * i21, a22 = suy * i12 + svy * i22;
    // source pixels one output step crosses along x and y: the sample grid of a squeezed triangle
    const int nx = qBound(1, qRound(std::hypot(a11, a21)), MAX_SAMPLES);
    const int ny = qBound(1, qRound(std::hypot(a12, a22)), MAX_SAMPLES);
    const double y_min = qMin(d[0].y(), qMin(d[1].y(), d[2].y())), y_max = qMax(d[0].y(), qMax(d[1].y(), d[2].y()));
    const int row_first = qMax(0, int(std::ceil(y_min - 0.5 - out_origin.y())));
    const int row_last = qMin(out.height() - 1, int(std::floor(y_max - 0.5 - out_origin.y())));
    const double eps = 1e-7; // edges included: a pixel centre on a shared edge is written twice, same value
    for(int py = row_first; py <= row_last; py++){
        const double dy = py + 0.5 + out_origin.y() - d[0].y();
        // l1 >= 0, l2 >= 0, l0 = 1 - l1 - l2 >= 0, each linear in t
        const double coef[3][2] = { { i11, i12 * dy }, { i21, i22 * dy }, { -(i11 + i21), 1 - (i12 + i22) * dy } };
        double lo = -1e300, hi = 1e300;
        bool empty = false;
        for(const auto &f : coef){
            if(f[0] > 1e-12)
                lo = qMax(lo, (-eps - f[1]) / f[0]);
            else if(f[0] < -1e-12)
                hi = qMin(hi, (-eps - f[1]) / f[0]);
            else if(f[1] < -eps)
                empty = true;
        }
        if(empty || lo > hi)
            continue;
        const int px_first = qMax(0, int(std::ceil(lo + d[0].x() - 0.5 - out_origin.x())));
        const int px_last = qMin(out.width() - 1, int(std::floor(hi + d[0].x() - 0.5 - out_origin.x())));
        QRgb *row = reinterpret_cast<QRgb*>(out.scanLine(py));
        for(int px = px_first; px <= px_last; px++){
            const double t = px + 0.5 + out_origin.x() - d[0].x();
            QRgb c;
            if(nx == 1 && ny == 1)
                c = SampleBilinear(src, s[0].x() + a11 * t + a12 * dy, s[0].y() + a21 * t + a22 * dy);
            else{
                int sum[4] = {0, 0, 0, 0}; // premultiplied, so a plain mean is the right blend
                for(int j = 0; j < ny; j++){
                    const double sy = dy + (j + 0.5) / ny - 0.5;
                    for(int i = 0; i < nx; i++){
                        const double st = t + (i + 0.5) / nx - 0.5;
                        const QRgb sample = SampleBilinear(src, s[0].x() + a11 * st + a12 * sy,
                                                           s[0].y() + a21 * st + a22 * sy);
                        sum[0] += qRed(sample);
                        sum[1] += qGreen(sample);
                        sum[2] += qBlue(sample);
                        sum[3] += qAlpha(sample);
                    }
                }
                const int n = nx * ny;
                c = qRgba((sum[0] + n / 2) / n, (sum[1] + n / 2) / n, (sum[2] + n / 2) / n, (sum[3] + n / 2) / n);
            }
            if(qAlpha(c) != 0)
                row[px] = c;
        }
    }
}
} // namespace

/// @details Forward skinning on a coarse mesh: each node moves by the blend of its posed vertices, so
/// pixels leave holes where they came from and land where the rig took them (an inverse warp would
/// leave them behind). The cost follows what moves: transparent cells are skipped, cells no posed
/// vertex reaches are copied row by row, and only the rest is rasterized, on top of the copies (a
/// limb swung over the body is drawn over it). The node weights depend on the rest setup only and
/// live in @p skin across a drag.
QImage DeformImage(const QImage &image, const QPoint &origin, const QList<MorphVertex> &rig,
                   QPoint *out_origin, MorphSkin *skin)
{
    *out_origin = origin;
    if(image.isNull() || !MorphPosed(rig))
        return image;
    MorphSkin local;
    MorphSkin &k = skin != nullptr ? *skin : local;
    const Mesh mesh(image.size());
    PrepareSkin(k, image, origin, rig, mesh);

    // the pose: each vertex's rest -> posed map, and whether it moves anything at all
    QVector<QTransform> bones(rig.size());
    QVector<bool> moves(rig.size());
    for(int i = 0; i < rig.size(); i++){
        bones[i] = MorphBoneTransform(rig, i);
        moves[i] = !bones[i].isIdentity();
    }
    QVector<QPointF> moved(mesh.Nodes());
    QVector<bool> still(mesh.Nodes());
    for(int r = 0, n = 0; r <= mesh.rows; r++){
        for(int c = 0; c <= mesh.cols; c++, n++){
            const QPointF x = mesh.Node(c, r) + QPointF(origin);
            double total = 0, mx = 0, my = 0;
            bool any = false;
            for(int e = k.first[n]; e < k.first[n + 1]; e++){
                const int i = k.influences[e].first;
                const double w = k.influences[e].second;
                total += w;
                if(!moves[i])
                    continue;
                any = true;
                const QPointF to = bones[i].map(x);
                mx += w * (to.x() - x.x());
                my += w * (to.y() - x.y());
            }
            still[n] = !any;
            moved[n] = any ? QPointF(x.x() + mx / qMax(total, 1.0), x.y() + my / qMax(total, 1.0)) : x;
        }
    }

    // the painted cells: still ones keep their place, the others span their moved corners
    double left = 1e300, top = 1e300, right = -1e300, bottom = -1e300;
    auto reach = [&](const QPointF &p){
        left = qMin(left, p.x()); right = qMax(right, p.x());
        top = qMin(top, p.y()); bottom = qMax(bottom, p.y());
    };
    bool changed = false;
    for(int r = 0; r < mesh.rows; r++){
        for(int c = 0; c < mesh.cols; c++){
            if(!k.filled[r * mesh.cols + c])
                continue;
            const int a = r * (mesh.cols + 1) + c, b = a + 1, d = a + mesh.cols + 1, e = d + 1;
            changed = changed || !(still[a] && still[b] && still[d] && still[e]);
            for(int n : {a, b, d, e})
                reach(moved[n]);
        }
    }
    if(!changed)
        return image; // nothing painted moves: the source as it is, no copy
    const QRect out_rect(QPoint(int(std::floor(left)), int(std::floor(top))),
                         QPoint(int(std::ceil(right)) - 1, int(std::ceil(bottom)) - 1));
    if(out_rect.isEmpty() || out_rect.width() > MORPH_MAX_SIDE || out_rect.height() > MORPH_MAX_SIDE)
        return image;
    const QImage &src = k.premultiplied;
    QImage out(out_rect.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const QPoint shift = origin - out_rect.topLeft(); // source pixel -> out pixel for a still cell
    // still cells are copied now; moved triangles are drawn after: the turned-over ones first, then
    // the rest least moved first. Where the mesh folds (a vertex moved more than about 0.65 x its
    // size squeezes the pixels ahead of it until the cells turn over) the fold's back face then lies
    // under the front and the most moved part on top, as one piece, instead of the layers taking
    // turns cell by cell in mesh order (a jagged fringe that could hide the vertex's own pixels).
    QVector<QPair<double, int>> moved_triangles; // (order key, cell * 2 + triangle)
    auto turned = [](const QPointF &a, const QPointF &b, const QPointF &c){ // y-down: source cells are > 0
        return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()) <= 0;
    };
    for(int r = 0; r < mesh.rows; r++){
        for(int c = 0; c < mesh.cols; c++){
            if(!k.filled[r * mesh.cols + c])
                continue;
            const int a = r * (mesh.cols + 1) + c, b = a + 1, d = a + mesh.cols + 1, e = d + 1;
            if(still[a] && still[b] && still[d] && still[e]){
                const int x0 = c * MORPH_MESH_STEP, y0 = r * MORPH_MESH_STEP;
                const int cw = qMin(MORPH_MESH_STEP, mesh.w - x0), ch = qMin(MORPH_MESH_STEP, mesh.h - y0);
                for(int y = y0; y < y0 + ch; y++)
                    memcpy(reinterpret_cast<QRgb*>(out.scanLine(y + shift.y())) + x0 + shift.x(),
                           reinterpret_cast<const QRgb*>(src.constScanLine(y)) + x0, size_t(cw) * sizeof(QRgb));
                continue;
            }
            QPointF shift_sum;
            for(int n : {a, b, d, e})
                shift_sum += moved[n] - (mesh.Node(n % (mesh.cols + 1), n / (mesh.cols + 1)) + QPointF(origin));
            const double key = QPointF::dotProduct(shift_sum, shift_sum);
            const int cell = r * mesh.cols + c;
            moved_triangles << qMakePair(turned(moved[a], moved[b], moved[e]) ? -1.0 : key, cell * 2)
                            << qMakePair(turned(moved[a], moved[e], moved[d]) ? -1.0 : key, cell * 2 + 1);
        }
    }
    std::sort(moved_triangles.begin(), moved_triangles.end());
    for(const QPair<double, int> &triangle : moved_triangles){
        const int r = triangle.second / 2 / mesh.cols, c = triangle.second / 2 % mesh.cols;
        const int a = r * (mesh.cols + 1) + c, b = a + 1, d = a + mesh.cols + 1, e = d + 1;
        const QPointF sa = mesh.Node(c, r), se = mesh.Node(c + 1, r + 1);
        if(triangle.second % 2 == 0){
            const QPointF dst[3] = {moved[a], moved[b], moved[e]}, from[3] = {sa, mesh.Node(c + 1, r), se};
            RasterTriangle(out, out_rect.topLeft(), src, dst, from);
        }
        else{
            const QPointF dst[3] = {moved[a], moved[e], moved[d]}, from[3] = {sa, se, mesh.Node(c, r + 1)};
            RasterTriangle(out, out_rect.topLeft(), src, dst, from);
        }
    }
    *out_origin = out_rect.topLeft();
    return out;
}
