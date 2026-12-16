#ifndef STICKFIGUREDATA_H
#define STICKFIGUREDATA_H
#include <QDataStream>
#include <QList>
#include <QMetaType>
#include <QString>
#include "stickdata.h"
#include "layeroptions.h"

/**
 * @brief Pure-data half of a stickfigure: the stick tree plus name and selection memory,
 *        with no scene, list-widget or icon dependency.
 *
 * This is what scratch/buffer objects hold since Phase 2b: undo snapshots, the
 * copy-paste buffer and the library keep StickFigureData instead of live StickFigure
 * objects, so none of the global flag guards apply to them. Conversion to/from the live
 * StickFigure goes through ExtractStickFigureData()/PopulateLiveStickFigure()
 * (declared in StickFigure.h).
 */
class StickFigureData
{
public:
    /**
     * @brief Builds an empty figure record.
     */
    StickFigureData();

    /**
     * @brief Frees the owned sticks.
     */
    virtual ~StickFigureData();

    /**
     * @brief Allocates an independent deep copy (sticks and tree pointers remapped).
     * @return heap-allocated copy; caller takes ownership.
     */
    StickFigureData *Clone() const;

    static constexpr qint32 CURRENT_VERSION = 4; ///< newest figure record format this build reads (operator>> refuses newer); 2 = layer_options trailer, 3 = variations trailer, 4 = IK chains store their bend side (IK_START_REVERSED; an older figure takes it from the pose at load, no new bytes)
    qint32 version = CURRENT_VERSION;    ///< serialization format version of this record
    QString name;                       ///< user-visible layer name
    QList<StickData*> stick_list;        ///< owned sticks forming the figure
    StickData *master_stick = nullptr;   ///< tree root; points into stick_list
    StickData *current_stick = nullptr;  ///< remembered selection; points into stick_list
    LayerOptions layer_options;          ///< layer effects (format v2+), see layeroptions.h
    /**
     * @brief The layer's variations (the "Variations" tab): each is a whole stick tree, stored with
     *        its master's P1 at (0,0) and its z relative to its lowest stick (CaptureVariation()).
     *        The name and the layer options are the layer's, shared by every variation. Format v3.
     */
    VariationList<StickFigureData> variations;
};
Q_DECLARE_METATYPE(StickFigureData*)

/**
 * @brief A snapshot of @p live's stick tree for its variation list: a Clone() without name and
 *        layer options, moved so the master's P1 is (0,0), its z made relative to the lowest one.
 * @return the snapshot; the caller owns it.
 */
StickFigureData *CaptureVariation(const StickFigureData &live);

/**
 * @brief Replaces @p live's sticks with a copy of @p snapshot's, placed on @p live's master P1 and
 *        z base. The old sticks are freed: whoever holds pointers to them (FrameData::total_sticks)
 *        must drop them first (EditFigureInFrame()).
 */
void RestoreVariation(StickFigureData &live, const StickFigureData &snapshot);

/**
 * @brief Serializes a figure record (same byte layout as the pre-refactor operator).
 * @param stream destination stream.
 * @param figure_data record to write; per-stick parent_idx is recomputed here.
 * @return the stream, for chaining.
 */
QDataStream &operator<<(QDataStream &stream, const StickFigureData &figure_data);

/**
 * @brief Deserializes a figure record, rebuilding the stick tree from parent_idx.
 * @param stream source stream.
 * @param figure_data record to fill (existing sticks are freed defensively).
 * @return the stream, for chaining.
 */
QDataStream &operator>>(QDataStream &stream, StickFigureData &figure_data);

#endif // STICKFIGUREDATA_H
