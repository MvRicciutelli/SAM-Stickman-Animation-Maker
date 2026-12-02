#ifndef FRAMEDATA_H
#define FRAMEDATA_H
#include <QDataStream>
#include <QList>
#include <functional>
#include "stickfiguredata.h"

/**
 * @brief Pure-data half of a frame: the stickfigures plus frame-wide z-order, with no
 *        scene, list-widget or icon dependency.
 *
 * Since Phase 2b this is what the undo buffers, the frame copy buffer and the library
 * buffer hold — the "scratch Frame with an uninitialized scene" trap is gone because a
 * FrameData has no scene at all. Conversion to/from the live Frame goes through
 * ExtractFrameData()/PopulateLiveFrame() (declared in frame.h).
 */
class FrameData
{
public:
    /**
     * @brief Builds an empty frame record.
     */
    FrameData();

    /**
     * @brief Frees the owned stickfigures (total_sticks only references their sticks).
     */
    virtual ~FrameData();

    /**
     * @brief Allocates an independent deep copy (figures cloned, z-order remapped).
     * @return heap-allocated copy; caller takes ownership.
     */
    FrameData *Clone() const;

    QList<StickFigureData*> stick_figures;          ///< owned figures of this frame
    QList<StickData*> total_sticks;                 ///< frame-wide draw order; references sticks owned by stick_figures
    StickFigureData *current_stick_figure = nullptr; ///< remembered selection; points into stick_figures
    qint32 frame_number = 0;                         ///< position of the frame in the animation
    qint32 num_of_items = 0;                          ///< count of sticks meant to be on scene (legacy semantics)
    /**
     * @brief Optional user-visible frame name (set by double-clicking the frame list row,
     *        Widget::on_frameListWidget_itemDoubleClicked), mirror of Frame::name.
     *
     * Carried by Clone()/ExtractFrameData()/PopulateLiveFrame() so undo, copy and paste
     * keep it, but deliberately NOT written by this class's operator<</operator>>: it is
     * persisted at the end of the animation file instead (Animation::operator<<, format
     * version 2), which keeps every version-1 .sam/.samlib file loadable as-is.
     */
    QString name;
};

/**
 * @brief Serializes a frame record (same byte layout as the pre-refactor operator).
 * @param stream destination stream.
 * @param frame_data record to write.
 * @return the stream, for chaining.
 */
QDataStream &operator<<(QDataStream &stream, const FrameData &frame_data);

/**
 * @brief Deserializes a frame record, rebuilding total_sticks from each stick's order.
 * @param stream source stream.
 * @param frame_data record to fill (existing figures are freed defensively).
 * @return the stream, for chaining.
 */
QDataStream &operator>>(QDataStream &stream, FrameData &frame_data);

/**
 * @brief Runs @p edit on figure @p figure_index of @p frame, keeping the frame-wide lists right
 *        even if the edit replaces the figure's sticks (a stickfigure variation does): the
 *        figure's sticks leave total_sticks before the edit, its sticks after the edit take their
 *        place (where the first of the old ones was), and every stick's order is renumbered, which
 *        is what PopulateLiveFrame() places them by.
 * @return false when there is no such figure (nothing runs).
 */
bool EditFigureInFrame(FrameData &frame, int figure_index,
                       const std::function<void(StickFigureData &)> &edit);

/**
 * @brief Adds @p figure as the top layer of @p frame: its sticks go to the end of total_sticks
 *        (drawn above everything else) and every stick's order is renumbered.
 * @param frame the frame record.
 * @param figure taken over by @p frame.
 */
void AppendFigureToFrame(FrameData &frame, StickFigureData *figure);

#endif // FRAMEDATA_H
