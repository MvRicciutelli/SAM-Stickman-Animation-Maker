#ifndef STKFORMAT_H
#define STKFORMAT_H
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

class StickFigureData;

/**
 * @brief Import/export of foreign stickfigure formats: Pivot Animator .stk (modern
 *        compressed "Pivot 3/4/5" variant and legacy uncompressed "Pivot 2" variant)
 *        and Stick Nodes .nodes (plus the figures of .piv and .nodemc animations).
 *
 * Pure model layer: converts between files and StickFigureData, no scene or widget
 * dependency. The binary layouts, the mapping tables and every defensive rule
 * implemented here are specified in STK_IMPORT_EXPORT_PLAN.md — section references
 * in stkformat.cpp point into that document. Conversion is conservative: foreign
 * features with no local equivalent degrade to plain sticks (or are skipped) and are
 * reported through the warnings list; nothing is ever guessed past an unknown layout.
 */
namespace StkFormat {

/**
 * @brief Which .stk dialect ExportStk() writes.
 */
enum StkVariant {
    PIVOT5, ///< modern compressed format ('z' + zlib), full feature set
    PIVOT2  ///< legacy uncompressed format, the one Stick Nodes can import; max 255 sticks, no colors
};

/**
 * @brief Reads a Pivot .stk file (either variant, auto-detected) into a new figure record.
 * @param path file to read.
 * @param target_center scene point the imported figure's bounding-box center is moved to
 *        (STK coordinates are origin-relative, so the raw figure sits around (0,0)).
 * @param warnings receives one line per degraded/skipped foreign feature; never null.
 * @param error receives the failure reason when nullptr is returned; never null.
 * @return heap-allocated figure (caller owns), or nullptr on failure.
 */
StickFigureData *ImportStk(const QString &path, const QPointF &target_center,
                           QStringList *warnings, QString *error);

/**
 * @brief Reads the figures of a Pivot 4/5 animation (.piv): every figure instance of its
 *        first frame, posed as in that frame; instances joined in Pivot are merged into one
 *        figure keeping their hierarchy and draw order.
 * @param path file to read.
 * @param target_center scene point the bounding-box center of the whole group is moved to;
 *        the figures keep their places relative to each other.
 * @param warnings receives one line per degraded/skipped foreign feature; never null.
 * @param error receives the failure reason when an empty list is returned; never null.
 * @return heap-allocated figures (caller owns), bottom layer first; empty on failure.
 */
QList<StickFigureData *> ImportPiv(const QString &path, const QPointF &target_center,
                                   QStringList *warnings, QString *error);

/**
 * @brief Reads a Stick Nodes .nodes file (uncompressed big-endian or zlib little-endian,
 *        auto-detected; versions 160..434 build 121) into a new figure record.
 * @param path file to read.
 * @param target_center same recentering as ImportStk().
 * @param warnings receives one line per degraded/skipped foreign feature; never null.
 * @param error receives the failure reason when nullptr is returned; never null.
 * @return heap-allocated figure (caller owns), or nullptr on failure.
 */
StickFigureData *ImportNodes(const QString &path, const QPointF &target_center,
                             QStringList *warnings, QString *error);

/**
 * @brief The stickfigures of a Stick Nodes movie clip (.nodemc), one list of layers per clip
 *        frame. A layer is a group of joined objects (figures and sprites) merged into one
 *        figure, as ImportPiv() merges joined Pivot figures. Owns every record.
 */
struct NodemcClip
{
    QList<QList<StickFigureData *>> frames; ///< per clip frame, its layers, bottom first
    QStringList layer_names;                ///< one per layer when consistent, else empty
    bool consistent = false;                ///< every frame has the same layers: same objects, same joins

    NodemcClip() = default;
    ~NodemcClip();
    NodemcClip(const NodemcClip &) = delete;
    NodemcClip &operator=(const NodemcClip &) = delete;
};

/**
 * @brief Reads every frame of a Stick Nodes movie clip (.nodemc, versions up to 434 build 121).
 *        Figures are posed as in each frame; sprites become IMAGE sticks hung on the node they
 *        are joined to, each carrying one stick variation per sprite image its object shows in
 *        the clip. Stick Nodes' 1920x1080 stage is scaled down (never up) to fit @p canvas and
 *        centred on it, one factor for every frame; what lies off the stage stays off the canvas.
 * @param path file to read.
 * @param canvas scene rectangle the stage is fitted into.
 * @param clip receives the frames; untouched on failure.
 * @param warnings receives one line per degraded/skipped foreign feature; never null.
 * @param error receives the failure reason when false is returned; never null.
 * @return true when at least one frame holds a layer.
 */
bool ImportNodemc(const QString &path, const QRectF &canvas, NodemcClip *clip,
                  QStringList *warnings, QString *error);

/**
 * @brief Folds a consistent clip into one frame: layer @p layers[i] of the first clip frame,
 *        holding one figure variation per clip frame ("Frame 1", "Frame 2", ...), the first shown.
 * @param clip a clip whose @c consistent is true.
 * @param layers indices into each clip frame's layer list.
 * @return heap-allocated figures (caller owns), in the order of @p layers.
 */
QList<StickFigureData *> NodemcLayersAsVariations(const NodemcClip &clip, const QList<int> &layers);

/**
 * @brief Writes a figure record as a Pivot .stk file.
 * @param path destination file.
 * @param figure figure to convert (typically from ExtractStickFigureData()).
 * @param variant output dialect; PIVOT2 additionally drops colors and caps at 255 sticks.
 * @param warnings receives one line per local feature the format cannot represent; never null.
 * @param error receives the failure reason when false is returned; never null.
 * @return true on success.
 */
bool ExportStk(const QString &path, const StickFigureData &figure, StkVariant variant,
               QStringList *warnings, QString *error);

/**
 * @brief Writes a figure record as a Stick Nodes .nodes file.
 *
 * Always emits the newest supported dialect (version 403 build 72, whole-file zlib,
 * little-endian — what current Stick Nodes itself writes); older .nodes dialects are
 * deliberately not emitted. Both pose representations the format carries (the
 * local-angle chain, which the Stick Nodes code treats as authoritative, and the
 * cached local x/y offsets) are written consistently, so the figure decodes
 * identically whichever one a reader trusts.
 * @param path destination file.
 * @param figure figure to convert (typically from ExtractStickFigureData()).
 * @param warnings receives one line per local feature the format cannot represent; never null.
 * @param error receives the failure reason when false is returned; never null.
 * @return true on success.
 */
bool ExportNodes(const QString &path, const StickFigureData &figure,
                 QStringList *warnings, QString *error);

} // namespace StkFormat

#endif // STKFORMAT_H
