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
 * Terms used in this file:
 * - grid pixels: the stick's freehand grid (StickData::freehand_grid), the space every layer already
 *   lives in. Every coordinate here is in it, so the rig follows the stick (move, turn, scale, Stick
 *   Transform) for free.
 * - rest: where the vertex sits in the unbent drawing (the rig's setup). pos: where the pose puts it.
 *   A vertex is posed when pos != rest.
 * - bone: the segment from a vertex's parent to the vertex. A root has no bone.
 *
 * Pure value type: a rig is a QList<MorphVertex>, copied by undo snapshots, clones, variations and the
 * clipboard with no ownership rules. Parents are INDICES into the same list, and a parent always comes
 * before its children (parent < own index), which keeps every walk over the tree one forward pass.
 */
struct MorphVertex
{
    QPointF rest;          ///< rest position (the rig's setup), grid pixels
    QPointF pos;           ///< posed position, grid pixels; == rest means "not posed"
    qint32 parent = -1;    ///< index of the parent vertex in the same list, -1 for a root
    double weight = 1.0;   ///< 0..1: how strongly the pixels around the vertex follow it (a strength, not a share)
    double size = 40;      ///< influence radius, grid pixels

    /// @brief Field by field. The skin cache compares whole rigs by value through this, so a field added
    ///        to MorphVertex must be added here too, or a posed layer keeps a stale image.
    bool operator==(const MorphVertex &other) const
    {
        return rest == other.rest && pos == other.pos && parent == other.parent
                && weight == other.weight && size == other.size;
    }
    bool operator!=(const MorphVertex &other) const { return !(*this == other); }
};

/**
 * @brief Smooth weight that is 1 near the centre and fades to 0 at the radius.
 * @details Inside the @p core fraction of the radius the weight is 1. Past it, t = how far u has gone
 * from the core to the rim (0..1), and the weight is (1 - t^2)^2. Shared by both magnets, the vector
 * smudge and the Circles morph skin.
 * @param u distance from the centre divided by the radius.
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
 * @brief Colour of a premultiplied ARGB32 image at a fractional point: the 4 nearest pixels blended.
 * @param img the image, Format_ARGB32_Premultiplied.
 * @param x,y the point in the image's pixel coordinates (pixel centres at +0.5).
 * @return the colour there; pixels outside the image count as transparent.
 */
QRgb SampleBilinear(const QImage &img, double x, double y);

/**
 * @brief Vertex @p index plus every vertex below it in its tree (the index twin of StickData::children).
 * @return the indices, ascending; empty for an index out of range.
 */
QList<int> MorphSubtree(const QList<MorphVertex> &rig, int index);

/// @brief True when some vertex is posed away from its rest position (the skin has work to do).
bool MorphPosed(const QList<MorphVertex> &rig);

/**
 * @brief Drags vertex @p index toward @p target, with the same chain rule as a stick (StickGraphicsItem::Rotate()).
 * @details Chained (not @p free): the vertex turns about its parent at fixed bone length and its subtree
 * moves with it (children keep their angles); a root, or a zero-length bone, translates its whole subtree,
 * like a master's origin. Free (Ctrl): only this vertex moves, straight to @p target.
 * @param free true = move this vertex alone.
 * @param rest false = pose (moves pos); true = rest setup (moves rest, and pos by the same amounts).
 */
void MoveMorphVertex(QList<MorphVertex> &rig, int index, const QPointF &target, bool free, bool rest);

/// @brief Removes vertex @p index and its whole subtree; the remaining parents are renumbered.
///        The only way to remove vertices: it keeps parent < own index.
void RemoveMorphSubtree(QList<MorphVertex> &rig, int index);

/**
 * @brief Circles binding's transform of vertex @p index: a rigid move that turns the rest drawing by the
 *        bone's turn and carries rest onto pos.
 * @details T(x) = pos + R(theta)(x - rest), theta = how far the bone (parent -> vertex) turned from its
 * rest direction; 0 for a root or a zero-length bone. Also places a new child on a posed frame (Add tool).
 */
QTransform MorphBoneTransform(const QList<MorphVertex> &rig, int index);

/**
 * @brief Bones binding's transform of vertex @p index: the rest bone (parent -> index) onto the posed
 *        one, turned and stretched along its length, so both of its ends land exactly and bones
 *        meeting at a joint agree there.
 * @details A root, or a zero-length rest bone, translates by its vertex's move (pos - rest). Equal to
 * MorphBoneTransform() when the bone kept its length (every chain-rule pose).
 */
QTransform MorphSegmentTransform(const QList<MorphVertex> &rig, int index);

/// @brief How DeformImage() weighs the vertices for each pixel. Chosen per FREEHAND stick
///        (StickData::morph_binding), changed only through MyView::SetMorphBinding().
enum class MorphBinding
{
    Circles, ///< each vertex pulls the pixels inside its circle; the rest stay put (folds past ~0.65 x size)
    Bones    ///< every pixel follows its nearest bones: inverse distance to each bone, normalized
};

/// @brief Box (grid pixels) that holds every vertex's influence disc at rest and posed, plus each bone's
///        capsule (the parent's end with the child's size); null for an empty rig.
QRectF MorphBounds(const QList<MorphVertex> &rig);

/// @brief Bones binding: where the pixels of @p grid can go. Each skinned pixel is a blend of the
///        vertices' MorphSegmentTransform(), so the box of @p grid and its image through each of them. Grid pixels.
QRectF MorphBonesReach(const QList<MorphVertex> &rig, const QRectF &grid);

/// @brief Same tree: same vertex count and the same parent for each (inbetweens blend only those).
bool MorphRigsCompatible(const QList<MorphVertex> &a, const QList<MorphVertex> &b);

/// @brief Load-time repair of a rig read from a file: a parent that is not -1 and not below its own
///        index makes the vertex a root; weight clamped to 0..1 and size to >= 0 (NaN becomes 0).
void RepairMorphRig(QList<MorphVertex> &rig);

/**
 * @brief What DeformImage() keeps between two poses of one layer: everything that depends only on the
 *        pixels and on the rig's REST setup, not on the pose.
 * @details Owned by the caller (the view's per-layer cache); DeformImage() rebuilds whatever no longer
 * matches, so a stale one only costs memory. Mesh node = a corner of the skin mesh (cells of
 * MORPH_MESH_STEP pixels over the image); its influences are the (vertex, weight) pairs that pull it.
 */
struct MorphSkin
{
    qint64 source_key = 0;                 ///< the source image's cacheKey()
    QImage premultiplied;                  ///< the source as Format_ARGB32_Premultiplied (shared when it was)
    QVector<bool> filled;                  ///< per mesh cell: it holds a pixel with some alpha
    QPoint origin;                         ///< where the source sat on the grid when the weights were made
    QVector<double> setup;                 ///< the weights' key: the binding first, then per vertex rest x, y, weight, size,
                                           ///< parent. Every input of the weights must be in it (with origin).
    QVector<int> first;                    ///< per mesh node n: its pairs are influences[first[n] .. first[n+1]); one extra entry at the end
    QVector<QPair<int, float>> influences; ///< (vertex, weight) of every node, node after node; only the vertices that pull it
};

/**
 * @brief The skin: @p image (placed at @p origin on the grid) deformed by the posed rig.
 * @details Linear blend skinning in rest space: each point x of the rest drawing goes to
 * x + sum w_i (T_i(x) - x) / max(sum w, 1), with w_i = how strongly vertex i pulls x and T_i = where
 * vertex i takes the rest space. Applied on a coarse mesh; the pixels in between follow affinely.
 * - Circles: w_i = weight_i * CoreFalloff(|x - rest_i| / size_i, 0), T_i = MorphBoneTransform().
 *   Below a total of 1 nothing is normalized, so pixels at the rim of an influence stretch, by design.
 * - Bones: w_i = weight_i / (1e-4 + (d_i / size_i)^4), d_i = distance to the rest bone (parent -> i;
 *   the point for a root), normalized to sum 1, and T_i = MorphSegmentTransform().
 * Forward map: pixels leave transparent holes where they came from.
 * @param image the layer pixels.
 * @param origin where @p image's top-left sits on the grid.
 * @param rig the rig, grid pixels.
 * @param out_origin receives where the result's top-left sits on the grid. Must not be nullptr.
 * @param skin the pose-independent part to reuse between calls (nullptr: built for this call only).
 * @param binding how the vertices weigh the pixels.
 * @param too_large if not nullptr, set to true when the result would exceed MORPH_MAX_SIDE (and
 *        @p image is returned undeformed), false otherwise. Tells that fallback apart from "nothing moves".
 * @return the deformed image (Format_ARGB32_Premultiplied); or @p image itself, with @p out_origin =
 *         @p origin, when it is null, nothing painted moves, or the result would be empty or exceed
 *         MORPH_MAX_SIDE pixels a side.
 */
QImage DeformImage(const QImage &image, const QPoint &origin, const QList<MorphVertex> &rig,
                   QPoint *out_origin, MorphSkin *skin = nullptr, MorphBinding binding = MorphBinding::Circles,
                   bool *too_large = nullptr);

constexpr int MORPH_MESH_STEP = 8;    ///< side of a skin mesh cell, grid pixels: only the cell corners are skinned
constexpr int MORPH_MAX_SIDE = 8192;  ///< a deformed layer larger than this is drawn undeformed

#endif // MORPHRIG_H
