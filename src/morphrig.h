#ifndef MORPHRIG_H
#define MORPHRIG_H
#include <QImage>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QTransform>
#include <QVector>

/**
 * @brief One morph vertex of a FREEHAND stick's rig: a joint whose posing deforms the pixels.
 *
 * Every coordinate is in the stick's freehand GRID pixels (StickData::freehand_grid), the space every
 * layer already lives in, so the rig follows the stick (move, turn, scale, Stick Transform) for free.
 * Pure value type: a rig is a QList<MorphVertex>, copied by undo snapshots, clones, variations and the
 * clipboard with no ownership rules. Parents are INDICES into the same list, and a parent always comes
 * before its children (parent < own index), which keeps every walk over the tree one forward pass.
 */
struct MorphVertex
{
    QPointF rest;          ///< rest position (the rig's setup), grid pixels
    QPointF pos;           ///< posed position, grid pixels; == rest means "not posed"
    qint32 parent = -1;    ///< index of the parent vertex in the same list, -1 for a root
    double weight = 1.0;   ///< 0..1: how strongly the pixels around the vertex follow it
    double size = 40;      ///< influence radius, grid pixels

    /// @brief Field by field: the deform cache key compares whole rigs by value.
    bool operator==(const MorphVertex &other) const
    {
        return rest == other.rest && pos == other.pos && parent == other.parent
                && weight == other.weight && size == other.size;
    }
    bool operator!=(const MorphVertex &other) const { return !(*this == other); }
};

/**
 * @brief The smooth falloff shared by the vector magnet/smudge and the morph skin: 1 inside the
 *        @p core fraction of the radius, then (1 - t^2)^2 down to 0 at the radius.
 * @param u distance from the centre over the radius.
 * @param core 0..0.99, the full-weight part of the radius.
 * @return the weight, 0 at u >= 1.
 */
inline double CoreFalloff(double u, double core)
{
    if(u >= 1.0)
        return 0.0;
    const double t = u <= core ? 0.0 : (u - core) / (1.0 - core);
    return (1 - t*t) * (1 - t*t);
}

/**
 * @brief Bilinear sample of a premultiplied ARGB32 image (pixel centres at +0.5).
 * @param img the image, Format_ARGB32_Premultiplied.
 * @param x,y the point in the image's pixel coordinates.
 * @return the colour there, transparent outside the image.
 */
QRgb SampleBilinear(const QImage &img, double x, double y);

/**
 * @brief Vertex @p index and every vertex below it in its tree (the index twin of StickData::children).
 * @return the indices, ascending; empty for an index out of range.
 */
QList<int> MorphSubtree(const QList<MorphVertex> &rig, int index);

/// @brief True when some vertex is posed away from its rest position (the skin has work to do).
bool MorphPosed(const QList<MorphVertex> &rig);

/**
 * @brief Moves vertex @p index toward @p target with the stick chain rule (StickGraphicsItem::Rotate()).
 * @details Not free: the vertex turns about its parent keeping the bone's length, and its subtree
 * translates by the same amount (children keep their angles, as sticks do); a root translates its whole
 * subtree, like a master's origin. Free (Ctrl): only this vertex moves.
 * @param rest false = pose (pos); true = rest setup: rest moves, and pos by the same amounts.
 */
void MoveMorphVertex(QList<MorphVertex> &rig, int index, const QPointF &target, bool free, bool rest);

/// @brief Removes vertex @p index and its whole subtree; the remaining parents are renumbered.
void RemoveMorphSubtree(QList<MorphVertex> &rig, int index);

/**
 * @brief Where vertex @p index takes the rest space: T(x) = pos + R(theta)(x - rest), theta = the turn of
 *        the bone from its parent (0 for a root or a zero-length bone).
 */
QTransform MorphBoneTransform(const QList<MorphVertex> &rig, int index);

/**
 * @brief The Bones binding's transform of vertex @p index: the rest bone (parent -> index) onto the
 *        posed one, turned and stretched along its length, so both of its ends land exactly and bones
 *        meeting at a joint agree there. A root, or a zero-length rest bone, translates by its vertex's
 *        move. Equal to MorphBoneTransform() when the bone kept its length (every chain-rule pose).
 */
QTransform MorphSegmentTransform(const QList<MorphVertex> &rig, int index);

/// @brief How DeformImage() weighs the vertices: Settings > "Morph vertex weights", app-wide (config.json).
enum class MorphBinding
{
    Circles, ///< each vertex pulls the pixels inside its circle; the rest stay put (folds past ~0.65 x size)
    Bones    ///< every pixel follows its nearest bones: inverse distance to each bone, normalized
};

/// @brief Every vertex's rest and posed influence disc, plus each bone's capsule (the parent's end
///        with the child's size), joined (grid pixels); null for an empty rig.
QRectF MorphBounds(const QList<MorphVertex> &rig);

/// @brief Bones binding: where the pixels of @p grid can go, the box of @p grid through every vertex's
///        MorphSegmentTransform() (each skinned pixel is a blend of those). Grid pixels.
QRectF MorphBonesReach(const QList<MorphVertex> &rig, const QRectF &grid);

/// @brief Same tree: same vertex count and the same parent for each (inbetweens blend only those).
bool MorphRigsCompatible(const QList<MorphVertex> &a, const QList<MorphVertex> &b);

/// @brief Load-time repair of a rig read from a file: bad parents become roots, weight and size clamped.
void RepairMorphRig(QList<MorphVertex> &rig);

/**
 * @brief What DeformImage() keeps between two poses of one layer: everything that depends only on the
 *        pixels and on the rig's REST setup, not on the pose. Owned by the caller (the view's per-layer
 *        cache); DeformImage() rebuilds whatever no longer matches, so a stale one only costs memory.
 */
struct MorphSkin
{
    qint64 source_key = 0;                 ///< the source image's cacheKey()
    QImage premultiplied;                  ///< the source as Format_ARGB32_Premultiplied (shared when it was)
    QVector<bool> filled;                  ///< per mesh cell: it holds a pixel with some alpha
    QPoint origin;                         ///< where the source sat on the grid when the weights were made
    QVector<double> setup;                 ///< the weights' key: the binding, then per vertex rest x, y, weight, size, parent
    QVector<int> first;                    ///< per mesh node: its first entry in influences; one more at the end
    QVector<QPair<int, float>> influences; ///< (vertex, weight) of every node, node after node
};

/**
 * @brief The skin: @p image (placed at @p origin on the grid) deformed by the posed rig.
 * @details Linear blend skinning in rest space, x -> x + sum w_i (T_i(x) - x) / max(sum w, 1),
 * on a mesh of cells of MORPH_MESH_STEP pixels: a cell no posed vertex reaches is copied, a reached
 * one is redrawn as two textured triangles over the copied ones, and a transparent one is skipped.
 * Circles: w_i = weight_i * CoreFalloff(|x - rest_i| / size_i, 0) and T_i = MorphBoneTransform().
 * Bones: w_i = weight_i / (1e-4 + (d_i / size_i)^4), d_i = distance to the rest bone (parent -> i;
 * the point for a root), normalized to sum 1, and T_i = MorphSegmentTransform().
 * @param out_origin receives where the result's top-left sits on the grid.
 * @param skin the pose-independent part to reuse between calls (nullptr: built for this call only).
 * @param binding how the vertices weigh the pixels.
 * @param too_large if not nullptr, set to true when the result would exceed MORPH_MAX_SIDE (and
 *        @p image is returned undeformed), false otherwise. Tells that fallback apart from "nothing moves".
 * @return the deformed image, or @p image itself (and @p origin) when nothing painted moves or the
 *         result would exceed MORPH_MAX_SIDE pixels a side.
 */
QImage DeformImage(const QImage &image, const QPoint &origin, const QList<MorphVertex> &rig,
                   QPoint *out_origin, MorphSkin *skin = nullptr, MorphBinding binding = MorphBinding::Circles,
                   bool *too_large = nullptr);

constexpr int MORPH_MESH_STEP = 8;    ///< skin mesh cell, grid pixels
constexpr int MORPH_MAX_SIDE = 8192;  ///< a deformed layer larger than this is drawn undeformed

#endif // MORPHRIG_H
