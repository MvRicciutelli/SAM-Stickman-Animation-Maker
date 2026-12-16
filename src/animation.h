#ifndef ANIMATION_H
#define ANIMATION_H
#include <frame.h>
#include <QGraphicsItem>
#include <QListWidgetItem>
class Animation
{
public:
    Animation();
    /**
     * @brief On-disk format version of the whole animation file, always the CURRENT one:
     *        operator>> resets it after reading, so re-saving an older file writes a
     *        complete current-version file rather than an old header with new content.
     *
     * 2 appends the per-frame names (Frame::name) after the frame blocks — a version-1
     * file simply has no such trailer and still loads.
     *
     * 3 inserts an ImageTable between the header and the frames, and the stick records index
     * into it instead of each inlining its own copy of its pixels. Unlike the v2 trailer this
     * one is NOT ignorable — it sits ahead of the data that needs it — so a v3 file does not
     * open in a build that predates it. v1 and v2 files still load here.
     */
    static constexpr qint32 CURRENT_VERSION = 3; ///< newest file format this build reads; LoadAnimation() refuses a newer header
    qint32 version = CURRENT_VERSION;
    QList<Frame*> frame_list;
    Frame *frame_buffer = nullptr;
    Frame * AddFrame(QListWidgetItem* item, int pos);
    Frame* current_frame = nullptr;
    /**
     * @brief Accessor for the currently displayed frame.
     * @return reference to `current_frame`, so both reads and assignments
     *         (`CurrentFrame() = someFrame`) work exactly like the raw member did.
     *
     * Replaces the `CURRENTFRAME` macro (Phase 5) — same expression, but as a real,
     * symbol-searchable, compiler-checked method instead of blind text substitution.
     */
    Frame*& CurrentFrame() { return current_frame; }
    void UpdateSelection(StickData* item);
    void UpdateSelection(StickFigure* item);
    /**
     * @brief Selects the stick whose handle is nearest `point`, across every figure.
     * @param point the click, in scene units
     * @param frozen_penalty see StickFigure::SelectStick(); 0 = plain nearest
     */
    void UpdateSelection(QPointF point, float frozen_penalty = 0);
    QGraphicsScene * scene = nullptr;
    Frame *DeleteFrame(Frame* frame);
    Frame *SetupFrame(int pos);
    /**
     * @brief Writes the animation to a .sam file. The canvas size written is the globals W/H,
     *        so only the ACTIVE animation (MyView::active_document) may be saved.
     * @param file_name destination path.
     * @return true when the whole file was written.
     */
    bool SaveAnimation(QString file_name);
    /**
     * @brief Replaces the open animation with the contents of a .sam file — or leaves it
     *        completely untouched when the file is refused.
     * @param name path of the file.
     * @return true when loaded. False means nothing at all was changed (frames, canvas size and
     *         scene included) and file_load_error says why: the file could not be opened, was
     *         saved by a newer version (the header's, or one of its stick/figure records — a
     *         newer build can add a record field without touching the header), or held no
     *         readable frame.
     *
     * The file is parsed into pure data FIRST and only applied once nothing was refused, which is
     * what makes the refusal safe: ClearAnimation() used to run before the first byte was read,
     * so a file that turned out unreadable had already destroyed the document.
     */
    bool LoadAnimation(QString name);
    void ClearAnimation();
    void UpdateSliders();

    /// The current shape layer of the selected VECTOR stick: the vector panel's row, the target of
    /// the Style column's live controls and of the Apply buttons. Selection state like
    /// current_frame, hence here; clamp it with CurrentVectorShape().
    int vector_shape_row = -1;
    /// @brief vector_shape_row if it is a valid shape index of @p stick (a VECTOR stick), else -1.
    int CurrentVectorShape(const StickData *stick) const;
    /**
     * @brief Selection bookkeeping of a change of current stick: clears the anchor selection and
     *        drawing preview of @p old_stick if it is a VECTOR stick, and points vector_shape_row
     *        at @p new_stick's top shape (-1 when it is not a VECTOR stick). No-op when they match.
     */
    void SwitchVectorStick(StickData *old_stick, StickData *new_stick);

    /**
     * @brief Re-evaluates the three Style-column check boxes that depend on what the selected
     *        stick is PAINTED WITH: "Texture follows stick" and the two "Show texture handle".
     *
     * Called by UpdateSliders() (the selection path) and by MyView::SetGraphics() — an Apply
     * button changes a stick's fill or stroke from a solid colour to a gradient/texture without
     * any selection change, and these boxes are meaningless for the first and meaningful for the
     * second. No-op when nothing is selected, or in the test binary, where the controls are null.
     */
    void UpdateStyleControls();
    void UpdateTab(int t);
    /// @brief The stick type whose panels are shown (tab_type), -1 = none.
    int TabType() const { return tab_type; }
    qint32 width = 0;
    qint32 height = 0;
private:
    /**
     * @brief True only while ClearAnimation() is tearing down every frame, so
     *        DeleteFrame() skips re-selecting a "next current frame" that is itself
     *        about to be deleted. Was a file-scope global before the flag sweep —
     *        only Animation's own methods ever touched it, so it lives here now.
     */
    bool clearing_animation = false;
    /**
     * @brief The type whose panels UpdateTab() last put up (-1 = none yet). UpdateSelection()
     *        compares the clicked stick against THIS, not against the current stick: picking a
     *        draw tool swaps the panels to that tool's type without changing the current stick.
     */
    int tab_type = -1;
};
Q_DECLARE_METATYPE(Animation*)
QDataStream &operator<<(QDataStream& stream, const Animation& my_animation);
// niente operator>> : il caricamento passa da Animation::LoadAnimation(), che legge prima in dati puri
#endif // ANIMATION_H
