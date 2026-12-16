#ifndef StickFigure_H
#define StickFigure_H
#include <QPointF>
#include <QLineF>
#include <QtMath>
#include <stick.h>
#include <stickfiguredata.h>
#include <QGraphicsScene>
#include <QListWidgetItem>

class StickFigure
{
public:
    ~StickFigure();
    StickFigure(QListWidgetItem* item);
    StickFigure();
    void  StartDrawing(QPointF* point, QPen pen, QBrush brush);
    void  PreviewDrawing(QPointF* point);
    void  EndDrawing(QPointF* point);
    void  ReturnLine();
    void  CancelDrawing();
    void DeleteStick(int idx);
    void SaveStickFigure(QString name);
    int draw_count = 0;
    int stick_num = 0;
    int version = StickFigureData::CURRENT_VERSION; ///< record format; Extract*Data() copies it, so new figures must start current

    /**
     * @brief Raised by MyView::mousePressEvent() at the start of a rotate gesture;
     *        RotateStickFigure() consumes it on the first mouse move to record the
     *        starting angle (so the first delta is 0). One gesture at a time exists
     *        app-wide, hence static — formerly the free global
     *        `start_stick_figure_rotation` (myview.cpp), now scoped to the class
     *        that reads it.
     */
    static bool start_stick_figure_rotation;
    /**
     * @brief Same handshake as start_stick_figure_rotation, for the scale gesture:
     *        raised on mouse press, consumed by Scale() to record the starting
     *        distance. Formerly the free global `start_stick_figure_scale`.
     */
    static bool start_stick_figure_scale;
    /**
     * @brief Index of the stick whose handle (P2, or the master's origin) is nearest `point`.
     * @param point the click, in scene units
     * @param frozen_penalty added to a frozen stick's P2 distance, so an unfrozen handle
     *        within that much of it wins (0 = plain nearest)
     * @return index into stick_list; sets selecting_origin
     */
    int SelectStick( QPointF * point, float frozen_penalty = 0);
    QList<StickData*>stick_list;
    void SetLineFromPoint(QPointF *point);
    QLineF line_buffer;
    StickData* current_stick = nullptr;
    StickData* master_stick = nullptr;
    qreal base_z = 0;
    void Highlight(bool setting);
    QListWidgetItem* linked_item = nullptr;
    QGraphicsScene * scene = nullptr;
    void UpdateZ(float value);
    QIcon*stick_figure_icon = nullptr;
    QPixmap * icon_img = nullptr;
    QPointF origin_pos_buffer;
    float scene_rotation_buffer = 0;
    /**
     * @brief Persistent offset of the rotation/scale pivot handle from the master's
     *        origin (master_stick->my_line.p1()). The handle scene position is always
     *        master.p1 + pivot_offset, so it follows the figure when the master is
     *        dragged; only a select-tool Ctrl-drag rewrites it. (0,0) = handle on the
     *        master origin (the default). See MyView pivot handling.
     */
    QPointF pivot_offset = QPointF(0, 0);
    QString name;
    LayerOptions layer_options;            ///< layer effects (opacity, shadows, glow, outline, colorize); per frame like everything else
    LayerGroupItem *layer_group = nullptr; ///< scene container while layer_options.IsActive(); owned here, managed only by SyncLayerGroup()
    /// The layer's variations (see StickFigureData::variations). Edited only on extracted data
    /// (MyView::EditVariations()), never on the live figure: carried by Extract/Populate.
    VariationList<StickFigureData> variations;

    /**
     * @brief Brings layer_group in line with layer_options: while they are active, every stick
     *        view of this figure that is on screen sits inside one LayerGroupItem carrying the
     *        effect; otherwise the views are top-level and the group is gone.
     *
     * Only compares pointers when nothing changed, so it is cheap to call often
     * (Frame::SyncLayerEffects()). A figure with no view on screen is left alone.
     */
    void SyncLayerGroup();

    /**
     * @brief Moves every view out of layer_group (they stay in its scene, top-level) and deletes
     *        the group. The only way a group leaves a scene: never QGraphicsScene::removeItem() it.
     */
    void DropLayerGroup();

    void UpdateIcon();
    bool selecting_origin = false;
    void Refresh(int mode = 0);

    void RotateStickFigure(QPointF *coord, QList<StickGraphicsItem*>sticks, bool complete_rotation);
    void Scale(QPointF *coord);
    void Traslate(qreal dx, qreal dy);

    QList<StickData*> Weld(StickData *master);
    StickData* Chop(StickData *origin);
    void SetMaster(StickData *to_master);
    void SetDirectChainAsMaster(StickData *to_master);
    void SetStepChildAsMaster(StickData *to_master);
    void InvertMaster(StickData *to_master);
    void StepDownMaster(StickData *to_master);
    void UpdateBoundingRects();
    void Elongate(QPointF new_end_point, StickData *my_stick);
    float MaxZ();
    float MinZ();
    float MeasureDistanceFromLine(QPointF p, QLineF l);
private:

    QPointF p0;
    QPointF p1;
    StickData* stick_buffer = nullptr; ///< in-progress stick's data; a view is attached separately by the caller (see StartDrawing())
    int SelectOrigin( QPointF * point);
    StickData* parent_buffer = nullptr;
    QGraphicsScene * my_scene = nullptr;


};
// to use QVariant in order to insert a stickfigure pointer into the widget list
Q_DECLARE_METATYPE(StickFigure*)

/**
 * @brief Streams a live figure by extracting its data first (.stck save path).
 * @param stream destination stream.
 * @param my_stick_figure live figure to write.
 * @return the stream, for chaining.
 */
QDataStream &operator<<(QDataStream& stream, const StickFigure& my_stick_figure);

/**
 * @brief Snapshots a live figure into a pure-data record (undo/copy/library source).
 * @param source_figure live figure to copy from.
 * @return new StickFigureData; caller takes ownership.
 */
StickFigureData *ExtractStickFigureData(const StickFigure &source_figure);

/**
 * @brief Rebuilds a live figure from a data record (paste/restore/load target).
 * @param target_figure live figure to fill; existing sticks are freed first.
 * @param source_data record to copy from (left untouched).
 * @param attach_to_scene true adds a view for each rebuilt stick to the figure's scene
 *        member (paste and .stck load); false leaves them detached (file load, where
 *        MoveToFrame() attaches the displayed frame afterwards).
 * @param update_icon true renders the layer icon at the end (skipped on file load,
 *        where only the displayed frame's icons matter — historical perf fix).
 */
void PopulateLiveStickFigure(StickFigure *target_figure, const StickFigureData &source_data,
                             bool attach_to_scene, bool update_icon);

/**
 * @brief Reads a native .stck file into a pure-data record, touching nothing live.
 * @param name path of the file.
 * @return the record (caller takes ownership), or nullptr when the file is refused —
 *         file_load_error then says why: it could not be opened, or it (or one of its sticks)
 *         was saved by a newer version than this build reads.
 *
 * Replaces StickFigure::LoadStickFigure(), which streamed into a layer the caller had already
 * added (and snapshotted undo for): a refused file left an empty layer and a pointless undo step
 * behind. Reading first lets the caller add the layer only once there is something to put in it,
 * exactly as the foreign-format imports already do.
 */
StickFigureData *LoadStickFigureData(const QString &name);

void MergeStickFigures(StickFigure* main_stick_figure, StickData* main_stick,StickFigure* to_join);
void SplitStickFigures(StickFigure* split, StickData* origin,StickFigure* branch);

/**
 * @brief Copies a stick and every stick hanging from it into a pure-data record: the branch
 *        the "Copy sticks" button buffers (MyView::CopyStickBranch()).
 * @param root the stick to copy; its descendants (StickData::children) come along, except, for
 *        a master, the stepchildren hanging from its P1 and their chains.
 * @return a new record, owned by the caller. Its master_stick is the copy of @p root, with no
 *         parent; the tree, the stepchild flags and the IK links inside the branch are kept.
 */
StickFigureData *ExtractStickBranch(const StickData *root);

/**
 * @brief Pastes a copy of a branch at a stick (MyView::PasteStickBranch()).
 * @param figure the live figure @p stick belongs to; it takes ownership of the new sticks.
 * @param stick the selected stick the branch is pasted at, or nullptr to paste into an EMPTY
 *        @p figure: the root becomes its master and the branch stays where it was copied.
 * @param branch a record from ExtractStickBranch(); left untouched, so it can be pasted again.
 * @param at_origin false: the branch hangs from @p stick, its root's P1 on the stick's P2.
 *        true: its root's P1 goes on the stick's P1 and it hangs from the stick's parent, beside
 *        the stick and on its side; on a master it hangs from the master, as a stepchild chain.
 * @return the new sticks, in record order (the branch root first), each with a live view.
 */
QList<StickData*> GraftStickBranch(StickFigure *figure, StickData *stick, const StickFigureData &branch,
                                   bool at_origin);

// ------------------------------------------------------------- IK (myview.cpp DRAW_IK) ----
// Pure-model half of the inverse-kinematics feature: chain bookkeeping and the FABRIK
// solve itself. MyView (myview.h/cpp) owns the tool state and hit-testing that decide
// *when* these run; nothing here touches a scene or a view beyond calling Refresh() on
// one already resolved via StickData::view, the same non-owning back-pointer every
// other interactive stick operation (Rotate/Manipulate/Scale) already uses.

/**
 * @brief True if `descendant` is `ancestor` itself or one of its descendants.
 * @param ancestor candidate ancestor.
 * @param descendant stick to test; walked upward via `parent`.
 * @return whether the walk from `descendant` reaches `ancestor`.
 */
bool IsStickDescendantOf(const StickData *ancestor, const StickData *descendant);

/**
 * @brief Finds the chain a stick belongs to.
 * @param stick any member of a chain (IK_START, IK_NODE or IK_TARGET_ON/OFF).
 * @return the chain's IK_START stick, or nullptr if `stick` has no IK role at all.
 */
StickData *IkChainStart(StickData *stick);

/**
 * @brief Whether `stick` is part of a chain whose target is currently toggled ON.
 * @param stick stick to test (any role, including IK_NONE).
 * @return true only for a chain member (any role) whose target's role is IK_TARGET_ON.
 */
bool StickIsInActiveIkChain(const StickData *stick);

/**
 * @brief Commits a validated chain: marks every stick between `chain_start` and
 *        `target` (inclusive) with its role and wires the start/target pointers.
 * @param chain_start the stick clicked first (already IK_START; see myview.cpp's
 *        DRAW_IK case for why the role is set at the first click, not here).
 * @param target the stick clicked second; becomes IK_TARGET_ON.
 *
 * Caller (myview.cpp) has already validated `target` via IsStickDescendantOf() plus
 * the stepchild-continuity walk FABRIK's joint-sharing assumption depends on — see
 * MyView::FindIkTargetCandidate().
 */
void CommitIkChain(StickData *chain_start, StickData *target);

/**
 * @brief Reverts every stick of the chain starting at `chain_start` to IK_NONE and
 *        clears the start/target pointers, without deleting any stick.
 * @param chain_start the chain's IK_START stick; no-op if null or not actually IK_START.
 */
void ClearIkChain(StickData *chain_start);

/**
 * @brief Flips a chain between active and IK_TARGET_OFF. An independent target (either
 *        role) is snapped back onto its chain first (see SetIkTargetIndependent()), so
 *        turning the chain off also ends its independence.
 * @param target the chain's target stick (any IsIkTarget() role); no-op otherwise.
 */
void ToggleIkChain(StickData *target);

/**
 * @brief Makes an active chain's target independent of the master's moves, or not.
 * @param target the chain's target stick. Turning it on needs IK_TARGET_ON; turning it off
 *        needs an independent role (IsIkIndependent()); anything else is a no-op.
 * @param independent true for IK_TARGET_INDEPENDENT, false for IK_TARGET_ON.
 *
 * Turning it off snaps the target and its subtree back onto the chain: a rigid
 * translation that puts the target's origin (P1) on its parent's free end (P2), where it
 * would be had it followed the master.
 */
void SetIkTargetIndependent(StickData *target, bool independent);

/**
 * @brief Chooses what a master move that takes an independent target out of its chain's
 *        reach does: detach the target (IK_TARGET_INDEPENDENT) or stop the move
 *        (IK_TARGET_INDEPENDENT_STOP, see RestoreIkPins()).
 * @param target the chain's independent target (IsIkIndependent()); no-op otherwise or when
 *        the mode is already the asked one.
 * @param stop true for IK_TARGET_INDEPENDENT_STOP, false for IK_TARGET_INDEPENDENT.
 *
 * Turning it on re-attaches a detached target: the chain is re-solved toward it, and a
 * target still out of reach is snapped onto the chain, so a stopping end never starts out
 * detached.
 */
void SetIkTargetStopsMoves(StickData *target, bool stop);

/**
 * @brief Sets the side a chain bends to ("Reverse bend"): IK_START_REVERSED or IK_START.
 * @param chain_start the chain's start (IsIkStart()) with its target; no-op otherwise or
 *        when the side is already the asked one.
 * @param reversed true for the negative side (IK_START_REVERSED), false for the positive one.
 *
 * An active chain turns over at once: it is re-solved where it is, and the solve mirrors it
 * to the new side.
 */
void SetIkBendReversed(StickData *chain_start, bool reversed);

/**
 * @brief Pose of one stick an independent IK target keeps in place while the master
 *        moves: what CaptureIkPins() saw before the move, put back by RestoreIkPins().
 */
struct IkPin {
    StickData *stick;  ///< the target itself or one of its descendants
    QLineF line;       ///< my_line before the move
    float img_angle;   ///< img_angle before the move (Rotate() changes it)
    double gap = 0;    ///< an independent target only: its distance from the chain before the move
};

/**
 * @brief Records every independent IK target (IsIkIndependent()) below `moved`, with its
 *        subtree, before `moved` is dragged (rotated, moved or Plastic-Moved): the free end
 *        of an independent target follows none of its ancestors.
 * @param moved the stick about to be dragged; it is never pinned itself.
 * @return the poses to hand to RestoreIkPins() after the move; empty if none.
 */
QList<IkPin> CaptureIkPins(const StickData *moved);

/**
 * @brief Puts the sticks CaptureIkPins() recorded back in place, then re-solves each
 *        chain, target included, so it reaches the pinned target's free end (P2): only that
 *        point (and the subtree hanging from it) stays put, the target stick turns with the
 *        chain. An unreachable end keeps that point, detached at its origin; the chain
 *        stretches toward it.
 * @param pins poses from CaptureIkPins().
 * @return true when an IK_TARGET_INDEPENDENT_STOP target ended up further from its chain
 *         than before the move: the caller undoes the move with RestoreIkPose().
 */
bool RestoreIkPins(const QList<IkPin> &pins);

/**
 * @brief Records the pose of `top` and its whole subtree, everything one drag step can move.
 * @param top the dragged stick, or the start of the chain a target drag solves.
 * @return the poses to hand to RestoreIkPose() if the step must be undone.
 */
QList<IkPin> CaptureIkPose(StickData *top);

/**
 * @brief Puts back the poses CaptureIkPose() (or CaptureIkPins()) recorded, nothing else.
 * @param pose the recorded poses.
 */
void RestoreIkPose(const QList<IkPin> &pose);

/**
 * @brief Garbage-collects every IK chain in a figure: keeps only sticks that belong to
 *        a fully structurally-valid chain (a distinct IK_START ancestor of an
 *        IK_TARGET_ON/OFF through an unbroken parent path, with start<->target pointers
 *        agreeing), and resets every other IK-roled stick back to IK_NONE.
 * @param figure figure to sanitize.
 *
 * The single validity/"delete the chain if conditions are insufficient" pass the spec's
 * split/merge rules end with. Tree-restructuring ops (Chop/Weld/MergeStickFigures/
 * SplitStickFigures) apply their specific role inheritance first, then call this to drop
 * anything the mutation left inconsistent (e.g. a start welded onto its own target, or a
 * chain the split cut in half). Pointer-safe: it only reads live sticks in stick_list.
 */
void SanitizeFigureIkChains(StickFigure *figure);

/**
 * @brief FABRIK solve: reshapes the chain anchored at `chain_start` so its target's
 *        free end reaches `desired_target_pos` (clamped to the chain's combined
 *        length when unreachable), up to 10 iterations or a 2-unit tolerance.
 * @param chain_start the chain's IK_START stick; no-op if it has no target.
 * @param desired_target_pos the position the user is dragging the target's free end to.
 *
 * The solved links always bend to the start role's side (IkBendSide(): IK_START positive,
 * IK_START_REVERSED negative): a straight chain is leaned that way before solving, and a
 * result on the other side is mirrored across the root->end line.
 *
 * Follows the specified technique literally: each forward-pass step swaps a segment's
 * P1/P2 so QLineF::setLength() (which only ever keeps P1 fixed) can rescale from the
 * FAR joint instead of the near one, then swaps back; the backward pass needs no swap
 * since P1 already plays the fixed role. Never calls Rotate()/Manipulate() on a chain
 * stick — those cascade to children with their own (incompatible) assumptions; a
 * solved stick's off-chain children are instead translated rigidly by its own
 * before/after delta, mirroring Manipulate()'s existing child-cascade rule.
 */
void SolveIkChain(StickData *chain_start, const QPointF &desired_target_pos);
/**
 * @brief Deep-copies a stick's persistent data (plain field copy since Phase 1a).
 * @param dest freshly-constructed record to fill.
 * @param src record to copy from; tree pointers are not copied.
 */
void CloneStick(StickData* dest, StickData*src);
#endif // StickFigure_H
